/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The staged bring-up machine for TB520FU audio: one GPR packet in flight at a time, each step
 * validated by the answer that must come back before the next is sent. It never talks to a
 * transport itself (the port's send is the caller's GLINK client), never waits (the caller's
 * thread drives pump/timeout with a deadline), and never touches hardware. That is what makes
 * stage 3 verifiable on a host against a simulated APM, and what lets the driver stop cleanly at
 * any answer it does not understand instead of continuing into a half-open graph.
 *
 * Sequence:
 *   SPF state -> open speaker -> open playback stream -> configure speaker -> configure playback
 *   stream -> configure playback shared memory
 *   (capture opt-in) open microphone -> open capture stream -> configure microphone -> configure capture
 *   stream
 *   (streaming) map the region before preparing any graph
 *   prepare speaker -> prepare playback stream -> start speaker -> start playback stream
 *   (capture opt-in) prepare microphone -> prepare capture stream -> start microphone -> start capture
 *   then Running. A failure stops at its step with the status in last_status, and the driver reports
 * the step number: the point of the stages is to know exactly where the board stopped. */
#ifndef TB520FU_AUDIO_ENGINE_H
#define TB520FU_AUDIO_ENGINE_H

#include <stdint.h>

#include "Tb520fuAudioAbi.h"
#include "Tb520fuAudioReach.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TB520FU_GRAPH_STEP_MS 250u          /* one packet's answer deadline */
/* How many stream commands may be outstanding at once. The shared-memory endpoint only starts
 * rendering once it holds a queue: the board's own client (caihong's OPD2404 PadAudio.cpp, kInFlight)
 * keeps four periods queued and refills on every completion, and Linux's ALSA front end pre-fills the
 * whole ring the same way. With one command in flight the sink had nothing to render, never consumed
 * the period, and never answered a WRITE_DATA. */
#define TB520FU_GRAPH_DATA_DEPTH 8u

typedef struct {
    int (*send)(void *context, const uint8_t *packet, uint32_t bytes);
    void *context;
} Tb520fuAudioPort;

typedef struct {
    Tb520fuFormat speaker;      /* 48000, 32 bits, 6 active channels in 8 TDM slots */
    Tb520fuFormat capture;      /* 48000, 16 bits, 2 channels */
    Tb520fuTdmConfig tdm;
    Tb520fuCaptureConfig mic;
    uint32_t gpr_src_domain, gpr_dst_domain;
    int open_capture;
    int map_buffer;
    uint64_t buffer_address;
    uint32_t buffer_bytes;
} Tb520fuGraphConfig;

enum {
    Tb520fuGraphSpfProbe = 0,
    Tb520fuGraphSpeakerOpen = 1,
    Tb520fuGraphPlaybackOpen = 2,
    Tb520fuGraphSpeakerCfg = 3,
    Tb520fuGraphPlaybackCfg = 4,
    Tb520fuGraphShmemCfg = 5,
    Tb520fuGraphSpeakerPrepare = 6,
    Tb520fuGraphPlaybackPrepare = 7,
    Tb520fuGraphSpeakerStart = 8,
    Tb520fuGraphPlaybackStart = 9,
    Tb520fuGraphMicOpen = 10,
    Tb520fuGraphCaptureOpen = 11,
    Tb520fuGraphMicCfg = 12,
    Tb520fuGraphCaptureCfg = 13,
    Tb520fuGraphMicPrepare = 14,
    Tb520fuGraphCapturePrepare = 15,
    Tb520fuGraphMicStart = 16,
    Tb520fuGraphCaptureStart = 17,
    Tb520fuGraphMap = 18,
    Tb520fuGraphRunning = 19,
    Tb520fuGraphFailed = 20,
};

typedef struct {
    Tb520fuGpr gpr;
    Tb520fuAudioPort port;
    Tb520fuGraphConfig config;
    uint32_t step;
    uint32_t waiting;         /* a command is in flight */
    uint32_t token;           /* the token of that command */
    uint64_t deadline_us;
    uint64_t buffer_address;
    uint32_t buffer_bytes;
    uint32_t handle;
    uint32_t state;           /* the Tb520fuAudio stage actually reached */
    uint32_t last_error;
    uint32_t last_status;
    uint32_t answers, timeouts, retries, failures, foreign;
    /* One entry per outstanding stream command. A slot is free when its token is 0. */
    struct {
        uint32_t token;
        uint64_t address;
        uint32_t bytes;
        int completion;         /* Tb520fuArWriteDone or Tb520fuArReadDone */
        uint64_t deadline_us;
    } data[TB520FU_GRAPH_DATA_DEPTH];
    uint32_t data_count;        /* commands in flight */
    uint64_t data_address;      /* the oldest outstanding command, for the failure report */
    uint32_t data_bytes;
    int data_completion;
    uint32_t write_done, write_started, read_done, read_started;
    uint32_t discard_reads;     /* pre-stop requests remain owned until READ_DONE */
    uint32_t discard_completed;
} Tb520fuAudioGraph;

/* Starts (or restarts) the sequence at the SPF probe. */
void tb520fu_graph_init(Tb520fuAudioGraph *graph, const Tb520fuAudioPort *port, const Tb520fuGraphConfig *config);

/* Sends the next packet when nothing is in flight. Returns 1 when Running, 0 pending, -1 failed. */
int tb520fu_graph_pump(Tb520fuAudioGraph *graph, uint64_t now_us);

/* Feeds one packet from the DSP. Returns 1 when the step it answered succeeded, 0 for an answer
 * that does not belong to the command in flight, -1 when it failed (see last_status). */
int tb520fu_graph_packet(Tb520fuAudioGraph *graph, const uint8_t *data, uint32_t bytes);

/* When a setup deadline expires, retry up to twice. Streaming deadlines fail immediately because the
 * DSP may still own the buffer. Return 1 when the graph has failed. */
int tb520fu_graph_timeout(Tb520fuAudioGraph *graph, uint64_t now_us);

/* Next slot submit_data() will reserve, or TB520FU_GRAPH_DATA_DEPTH if full. */
unsigned tb520fu_graph_free_slot(const Tb520fuAudioGraph *graph);

/* Under stateLock, select a free physical period independently from the command slot.
 * Playback owns the first half of the map, capture owns the second. */
int tb520fu_graph_period(const Tb520fuAudioGraph *graph, int capture, uint32_t *offset);
void tb520fu_graph_retire_reads(Tb520fuAudioGraph *graph);
int tb520fu_capture_publish(Tb520fuAudioSharedHeader *ring, const volatile uint8_t *dma,
                            uint32_t offset, uint32_t bytes, uint32_t channels, uint32_t bits);
int tb520fu_capture_consume(Tb520fuAudioSharedHeader *ring, uint32_t chunk);

/* Queue a chunk within the mapped region. Return 0 when sent, 1 when the queue is full, and -1 when
 * the request is invalid or the graph is unavailable. */
int tb520fu_graph_write(Tb520fuAudioGraph *graph, uint64_t buffer_offset, uint32_t bytes, uint64_t now_us);
int tb520fu_graph_read(Tb520fuAudioGraph *graph, uint64_t buffer_offset, uint32_t bytes, uint64_t now_us);

/* How many stream commands are outstanding right now. */
uint32_t tb520fu_graph_data_count(const Tb520fuAudioGraph *graph);

#ifdef __cplusplus
}
#endif
#endif
