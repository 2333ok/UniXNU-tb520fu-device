// SPDX-License-Identifier: BSD-2-Clause-Patent
// The TB520FU audio service: declarations shared by Tb520fuAudio.cpp (bring-up) and
// Tb520fuAudioService.cpp (the IOService + IOUserClient pair a CoreAudio HAL plugin opens).
//
// The service is deliberately not an IOAudioFamily driver: on macOS 27 the family is closed to
// new drivers and every one of its symbols would be an undefined link symbol for this archive.
// The pair below publishes the ABI in Tb520fuAudioAbi.h through an IORegistry property
// ("tb520fu-audio", magic + version) and a user client whose selectors are the ABI's.
#ifndef TB520FU_AUDIO_SERVICE_H
#define TB520FU_AUDIO_SERVICE_H

#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <stdint.h>

extern "C" {
#include "Tb520fuAcf.h"
#include "Tb520fuAudioAbi.h"
#include "Tb520fuAudioEngine.h"
#include "Tb520fuAudioReach.h"
#include "Tb520fuAw88461.h"
#include "Tb520fuGpr.h"
#include "Tb520fuMicHw.h"
#include "Tb710fuPowerLink.h"

// The ADSP transport (package/Tb520fuAdsp) provides the GLINK client this driver sends through.
Tb710fuPowerLink *tb710fu_power_link_acquire(const char *, uint32_t, uint32_t, const Tb710fuPowerLinkClient *,
                                             void *);
int tb710fu_power_link_send(Tb710fuPowerLink *, const void *, uint32_t);

extern volatile int32_t native_tb520fu_audio_stats[16];
extern char native_tb520fu_audio_text[TB520FU_AUDIO_TEXT_BYTES];
/* What the user-space side has actually asked of this service, one slot per observable. Without
 * these a silent HAL failure (a refused memory map, a StartIO that never arrived) looks exactly
 * like a DSP that never answers. See tb520fu_audio_report() for the slot order. */
extern volatile int32_t native_tb520fu_audio_client[20];
/* What the HAL plugin saw CoreAudio ask, copied from the shared header's reserved words. A refused
 * query with its selector is the one fact user space cannot report back by itself. */
extern volatile int32_t native_tb520fu_audio_hal[8];
/* Pid of the last process that opened the user client, rendered as text. "open=2" alone cannot
 * tell coreaudiod from a probe that merely looked the device up and left. */
extern char native_tb520fu_audio_owner[32];
}

static constexpr uint32_t kAmpCount = TB520FU_AMP_COUNT;
static constexpr char kChannel[] = "adsp_apps";        // sm8650.dtsi: gpr qcom,glink-channels
static constexpr uint32_t kTickMs = 4;
static constexpr uint32_t kRing = 8;
static constexpr uint32_t kMessage = TB520FU_GPR_MAX_PACKET;

struct Tb520fuAudioBootOptions {
    uint32_t stage;
    uint32_t rate;
    uint32_t speakerBits, speakerChannels;
    uint32_t captureBits, captureChannels, enableCapture, micCh2;
    uint32_t tdmInterface, tdmSd, tdmWs, tdmParam;
    uint32_t gprDst, gprSrc;
};

class Tb520fuAudioDevice;

class Tb520fuAudioUserClient : public IOUserClient {
    OSDeclareDefaultStructors(Tb520fuAudioUserClient)
public:
    Tb520fuAudioDevice *device = nullptr;
    uint32_t startedStreams = 0;
    task_t owner = nullptr;

    bool initWithTask(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn clientDied() override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                            IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
};

class Tb520fuAudioDevice : public IOService {
    OSDeclareDefaultStructors(Tb520fuAudioDevice)
public:
    Tb520fuAudioBootOptions options = {};
    Tb520fuAmp amp[kAmpCount] = {};
    Tb520fuAcf acf = {};
    uint8_t *acfBytes = nullptr;
    uint32_t acfLength = 0;
    Tb520fuAudioGraph graph = {};
    Tb520fuGraphConfig graphConfig = {};
    Tb710fuPowerLink *link = nullptr;
    IOSimpleLock *ringLock = nullptr;
    struct { uint32_t length; uint8_t data[kMessage]; } ring[kRing] = {};
    uint32_t ringHead = 0, ringCount = 0;
    volatile uint32_t linkUp = 0, linkEpoch = 0;
    uint32_t graphLinkEpoch = 0;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *tick = nullptr;
    IOLock *stateLock = nullptr;
    IOMemoryDescriptor *shared = nullptr;
    IOMemoryMap *sharedMap = nullptr;
    IOMemoryMap *playbackMap = nullptr;
    Tb520fuAudioSharedHeader *sharedHeader = nullptr;
    uint32_t sharedBytes = 0;
    uint64_t sharedPhysical = 0;
    uint64_t sharedDspAddress = 0;
    uint32_t stage = 0;
    uint32_t lastError = Tb520fuAudioNoError;
    int32_t volumeDb = -30;
    uint32_t muted = 1;
    uint32_t streamMask = 0;
    uint32_t completedAtStart = 0;
    void silenceAmps();
    uint32_t ampEnableAttempts = 0;
    uint64_t ampEnableAfterUs = 0;
    uint32_t speakerClockToken = 0;
    uint32_t micClockTokens[3] = {};
    uint32_t micClockSent = 0;
    uint32_t micClockReady = 0;
    uint32_t micHwInitDone = 0;
    uint32_t micHwOk = 0;
    uint32_t captureDrops = 0;
    bool ioAudioFamily = false;   // looked up by name at start; never a link symbol

    bool setup();
    bool bringUpAmps();
    void enablePlaybackAmps(uint64_t now);
    bool loadAcf();
    bool bringUpGraph();
    void requestSpeakerClock();
    void requestMicClocks();
    void initMicHardware();
    void pumpCaptureReads(uint64_t now);
    bool startGraph(bool allowStreaming);
    bool mapBuffer();
    void tickOnce();
    bool linkReady();
    uint64_t nowUs();
    int pushPacket(const uint8_t *packet, uint32_t bytes);
    void serviceRing();
    int status(Tb520fuAudioStatus *out);
    int setVolume(int32_t db);
    int setMute(uint32_t mute);
    int commitPlayback(uint32_t chunk);
    int fetchCapture(uint32_t chunk);
    int startStop(uint32_t mask, uint32_t on);
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
                           IOUserClient **handler) override;
    static void onTick(OSObject *owner, IOTimerEventSource *sender);
    static void linkState(void *context, int up);
    static void linkReceive(void *context, const uint8_t *data, uint32_t length);
    static int portSend(void *context, const uint8_t *packet, uint32_t bytes);
};

/* One line of bring-up text the user client can read back (kTb520fuAudioGetText). */
extern IOLock *gTextLock;
void tb520fu_audio_note(const char *format, ...);

/* Boot-argument options; exported so the service reports the requested stage. */
void tb520fu_audio_parse_options(Tb520fuAudioBootOptions *o);

#endif
