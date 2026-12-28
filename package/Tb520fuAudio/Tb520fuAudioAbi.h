/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The contract between the TB520FU audio service in the kernel and the CoreAudio HAL plugin (or
 * any other user-space client) that talks to it.
 *
 * Shape of the path, and why it is not IOAudioFamily:
 *   coreaudiod loads a HAL driver plugin (.driver bundle) from /System/Library/Audio/Plug-Ins/HAL
 *   or /Library/Audio/Plug-Ins/HAL. That plugin does not need a kernel audio family: it finds our
 *   IOService in the IORegistry (provider class "Tb520fuAudioDevice", property "tb520fu-audio"
 *   naming this ABI's magic and version), then opens the user client this service publishes and
 *   speaks the commands below. On macOS 27 IOAudioFamily still exists as a kext, but it is closed
 *   to new drivers and every symbol of it would be an undefined link symbol for our archive, so
 *   this package deliberately carries none: Tb520fuAudioService.cpp is a plain IOService and
 *   IOUserClient pair. The service reports whether IOAudioFamily is present in the running
 *   kernel through OSMetaClass::getMetaClassWithName (a lookup, not a symbol), so a plugin can
 *   tell the two paths apart without guessing.
 *
 * The audio data does not cross the user client as copies per period: the service hands the
 * client a shared, physically contiguous region (clientMemoryForType), the client fills a chunk
 * and commits it with kTb520fuAudioCommitPlayback, and the service copies that chunk into the
 * DSP playback endpoint after applying gain. Capture remains disabled.
 * The HAL and kernel share this fixed-width little-endian ABI. */
#ifndef TB520FU_AUDIO_ABI_H
#define TB520FU_AUDIO_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TB520FU_AUDIO_ABI_MAGIC 0x54413130u     /* "TA10" */
#define TB520FU_AUDIO_ABI_VERSION 5u
#define TB520FU_AUDIO_PROPERTY "tb520fu-audio"
#define TB520FU_AUDIO_PROVIDER_CLASS "Tb520fuAudioDevice"
#define TB520FU_AUDIO_UC_CLASS "Tb520fuAudioUserClient"

/* One period is 480 frames: the AudioReach shared-memory endpoint only accepts period sizes that
 * are whole multiples of 480 frames (10 ms at 48 kHz), which is why Linux constrains the period
 * and buffer sizes to a 480-frame step (sound/soc/qcom/qdsp6/q6apm-dai.c). A 4096-byte chunk was
 * 1024 frames and the endpoint never consumed it, so no write ever completed. */
#define TB520FU_AUDIO_PERIOD_FRAMES 480u
/* The client side of the shared buffer is the stereo 16-bit format the HAL writes (the same
 * format CoreAudio hands it); the PCM converter expands it into the speaker's eight-slot TDM
 * frame. 480 frames x 2 channels x 2 bytes = 1920 bytes = 10 ms at 48 kHz. */
#define TB520FU_AUDIO_CLIENT_PCM_BITS 16u
#define TB520FU_AUDIO_CLIENT_PCM_CHANNELS 2u
#define TB520FU_AUDIO_CHUNK_BYTES \
    (TB520FU_AUDIO_PERIOD_FRAMES * TB520FU_AUDIO_CLIENT_PCM_CHANNELS * (TB520FU_AUDIO_CLIENT_PCM_BITS / 8u))
#define TB520FU_AUDIO_CHUNKS 4u
#define TB520FU_AUDIO_FRAMES_PER_CHUNK TB520FU_AUDIO_PERIOD_FRAMES
#define TB520FU_AUDIO_SHARED_BYTES (TB520FU_AUDIO_CHUNK_BYTES * TB520FU_AUDIO_CHUNKS)
#define TB520FU_AUDIO_TEXT_BYTES 256u

/* The stage the service is at; the boot argument audio=N selects the ceiling. */
enum {
    Tb520fuAudioOff = 0,          /* audio=0 (default): nothing is touched */
    Tb520fuAudioI2cProbe = 1,     /* audio=1: six AW88461 identified */
    Tb520fuAudioAmpInit = 2,      /* audio=2: the ACF profile replayed, control word written */
    Tb520fuAudioGraphOpen = 3,    /* audio=3: APM graphs open, configured, prepared, started */
    Tb520fuAudioStreaming = 4,    /* audio=4: buffer mapping done, writes and reads flowing */
};

enum {
    Tb520fuAudioNoError = 0,
    Tb520fuAudioErrorI2c = 1,
    Tb520fuAudioErrorAmp = 2,
    Tb520fuAudioErrorFirmware = 3,
    Tb520fuAudioErrorGpr = 4,
    Tb520fuAudioErrorGraph = 5,
    Tb520fuAudioErrorLink = 6,
    Tb520fuAudioErrorBuffer = 7,
    Tb520fuAudioErrorArgument = 8,
    Tb520fuAudioErrorTimeout = 9,
};

/* Status flags. */
enum {
    Tb520fuAudioFlagI2c = 1u << 0,
    Tb520fuAudioFlagAmpControl = 1u << 1,
    Tb520fuAudioFlagSpeakerGraph = 1u << 2,
    Tb520fuAudioFlagCaptureGraph = 1u << 3,
    Tb520fuAudioFlagMapped = 1u << 4,
    Tb520fuAudioFlagRunning = 1u << 5,
    Tb520fuAudioFlagMuted = 1u << 6,
    Tb520fuAudioFlagIOAudioFamily = 1u << 7,   /* the family's metaclass answered a lookup */
    Tb520fuAudioFlagAmpVolume = 1u << 8,       /* audio-amp-volume=1: the amp's own attenuation is in use */
};

/* The shared region's header; data chunks follow at shared + TB520FU_AUDIO_SHARED_HEADER. */
#define TB520FU_AUDIO_SHARED_HEADER 64u
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t bytes;          /* whole region, header included */
    uint32_t chunk_bytes;
    uint32_t chunks;
    volatile uint32_t produced;    /* chunks committed by the client (playback) */
    volatile uint32_t consumed;    /* chunks written to the DSP by the service */
    volatile uint32_t captured;    /* chunks filled by the service (capture) */
    volatile uint32_t fetched;     /* chunks taken by the client */
    uint32_t reserved[7];          /* keeps the header at TB520FU_AUDIO_SHARED_HEADER bytes */
} Tb520fuAudioSharedHeader;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t counter;          /* bumped when anything below changes */

    uint32_t state;            /* Tb520fuAudioOff .. Streaming */
    uint32_t requested_stage;  /* the boot argument's value */
    uint32_t flags;            /* Tb520fuAudioFlag... */
    uint32_t last_error;       /* Tb520fuAudioError... */

    uint32_t amps_present;
    uint32_t amps_loaded;
    uint32_t amps_muted;
    uint32_t amp_writes;
    uint32_t amp_write_errors;
    uint32_t amp_readback;
    uint32_t amp_readback_bad;
    uint32_t amp_identity[6];  /* the ACF profile identity word per speaker */

    uint32_t gpr_sent;
    uint32_t gpr_answers;
    uint32_t gpr_timeouts;
    uint32_t gpr_foreign;

    uint32_t speaker_rate;
    uint32_t speaker_bits;
    uint32_t speaker_channels;
    uint32_t capture_rate;
    uint32_t capture_bits;
    uint32_t capture_channels;

    uint32_t volume_db;        /* 0 .. -96 */
    uint32_t write_done;
    uint32_t write_busy;
    uint32_t read_done;
    uint32_t read_busy;

    uint32_t i2c_ok;
    uint32_t i2c_fail;
    uint32_t i2c_timeouts;

    uint32_t buffer_bytes;
    uint32_t buffer_physical_low;    /* the mapped region's physical address, for logs */
    uint32_t buffer_physical_high;
    uint32_t reserved[6];
} Tb520fuAudioStatus;

/* User client selectors. Scalar arguments travel in scalarInput[0..1]; the status struct is
 * copied out of structOutput. */
enum {
    kTb520fuAudioGetStatus = 0,
    kTb520fuAudioSetVolume = 1,        /* scalarInput[0]: dB, 0 .. -96 */
    kTb520fuAudioSetMute = 2,          /* scalarInput[0]: 1 mute, 0 unmute all speakers */
    kTb520fuAudioStart = 3,            /* scalarInput[0]: 1 playback, 2 capture, 3 both */
    kTb520fuAudioStop = 4,             /* scalarInput[0]: as Start */
    kTb520fuAudioCommitPlayback = 5,   /* scalarInput[0]: chunk index */
    kTb520fuAudioFetchCapture = 6,     /* scalarInput[0]: chunk index */
    kTb520fuAudioGetText = 7,          /* structOutput: TB520FU_AUDIO_TEXT_BYTES of log text */
    kTb520fuAudioCount = 8,
};

/* The gain a level in dB applies to one sample; the service uses the same arithmetic when it
 * copies a chunk into the DSP buffer. Pure function, exposed for the host test. */
int32_t tb520fu_audio_gain_ppm(int32_t db);

/* Applies the service gain to count interleaved 16-bit samples in place. */
void tb520fu_audio_apply_gain(volatile int16_t *samples, uint32_t count, int32_t db);
void tb520fu_audio_clear_dma(volatile uint32_t *words, uint32_t count);

#ifdef __cplusplus
}
#endif
#endif
