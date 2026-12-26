// SPDX-License-Identifier: BSD-2-Clause-Patent
// The TB520FU audio service's user-facing half: the IOService whose IORegistry properties name the
// ABI (Tb520fuAudioAbi.h) and the IOUserClient a CoreAudio HAL plugin opens to drive it.
//
// Why not IOAudioFamily: on macOS 27 the family still exists as a kext, but it is closed to new
// drivers and every symbol of it (IOAudioDevice, IOAudioEngine, IOAudioStream, ...) would become an
// undefined link symbol for libTb520fuAudio.a. Nothing here references the family; the only
// interaction is a name lookup at start (OSMetaClass::getMetaClassWithName on "IOAudioDevice")
// whose result is reported as a status flag, so a plugin can tell what the kernel has without
// guessing. The same pattern package/Tb520fuEthernet.cpp uses for IONetworkingFamily.
//
// Audio data crosses as a shared, physically contiguous region: clientMemoryForType(0) hands the
// client the staging region Tb520fuAudio.cpp mapped; the client fills one chunk, commits it with
// kTb520fuAudioCommitPlayback, and the service copies it into the DSP's shared-memory endpoint
// with the current gain applied. Capture is the mirror: the service asks the DSP for a chunk, the
// client takes it with kTb520fuAudioFetchCapture.
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/libkern.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "Tb520fuAudioService.h"

OSDefineMetaClassAndStructors(Tb520fuAudioDevice, IOService)
OSDefineMetaClassAndStructors(Tb520fuAudioUserClient, IOUserClient)

/* Maps the ABI's selector order (Tb520fuAudioAbi.h) onto native_tb520fu_audio_client slots. */
static const uint8_t kClientSlot[kTb520fuAudioCount] = {4u, 9u, 10u, 5u, 6u, 7u, 18u, 11u};

/* "open=2" cannot say who opened it. Record the last opener's pid so a probe that merely looked
 * the device up and left is distinguishable from coreaudiod (pid 255 on this board). The pid is
 * taken from the task rather than from <sys/proc.h>, whose bsd/sys/ucred.h the pinned local
 * clang rejects; the name is read back from the CDC shell's ps. */
static void noteOwner(task_t owningTask)
{
    const int pid = owningTask ? task_pid(owningTask) : 0;
    /* Kernel builds have no <stdio.h>; render the pid by hand. */
    char digits[12];
    unsigned value = pid < 0 ? 0u : (unsigned)pid;
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && count < sizeof digits);
    char *out = native_tb520fu_audio_owner;
    const char prefix[] = "pid ";
    for (unsigned i = 0; i < sizeof prefix - 1; ++i) *out++ = prefix[i];
    while (count) *out++ = digits[--count];
    *out = 0;
    printf("TB520FU audio: user client opened by pid %d\n", pid);
}

/* --------------------------------- the user client -------------------------------- */

bool Tb520fuAudioUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type,
                                          OSDictionary *properties)
{
    if (!IOUserClient::initWithTask(owningTask, securityID, type, properties)) return false;
    owner = owningTask;
    noteOwner(owningTask);
    __atomic_fetch_add(&native_tb520fu_audio_client[0], 1, __ATOMIC_RELAXED);
    return true;
}

bool Tb520fuAudioUserClient::start(IOService *provider)
{
    if (!IOUserClient::start(provider)) return false;
    device = OSDynamicCast(Tb520fuAudioDevice, provider);
    if (!device) return false;
    setProperty("IOUserClientDefaultLocking", kOSBooleanTrue);
    __atomic_fetch_add(&native_tb520fu_audio_client[17], 1, __ATOMIC_RELAXED);
    return true;
}

void Tb520fuAudioUserClient::stop(IOService *provider)
{
    Tb520fuAudioDevice *dev = device;
    const uint32_t streams = startedStreams;
    startedStreams = 0;
    device = nullptr;
    if (dev && streams) dev->startStop(streams, 0);
    IOUserClient::stop(provider);
}

IOReturn Tb520fuAudioUserClient::clientClose()
{
    Tb520fuAudioDevice *dev = device;
    const uint32_t streams = startedStreams;
    startedStreams = 0;
    device = nullptr;
    if (dev && streams) dev->startStop(streams, 0);
    __atomic_fetch_add(&native_tb520fu_audio_client[1], 1, __ATOMIC_RELAXED);
    terminate();
    return kIOReturnSuccess;
}

/* A client that dies without closing is not the same event as an orderly close; counting them
 * together made "open=2 close=4" look like two extra closes. */
IOReturn Tb520fuAudioUserClient::clientDied()
{
    Tb520fuAudioDevice *dev = device;
    const uint32_t streams = startedStreams;
    startedStreams = 0;
    device = nullptr;
    if (dev && streams) dev->startStop(streams, 0);
    __atomic_fetch_add(&native_tb520fu_audio_client[16], 1, __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}

IOReturn Tb520fuAudioUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory)
{
    if (type != 0 || !device || !device->shared || !memory) {
        __atomic_fetch_add(&native_tb520fu_audio_client[3], 1, __ATOMIC_RELAXED);
        return kIOReturnNoResources;
    }
    device->shared->retain();
    *memory = device->shared;
    *options = kIOMapWriteCombineCache;
    __atomic_fetch_add(&native_tb520fu_audio_client[2], 1, __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}

IOReturn Tb520fuAudioUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                                                IOExternalMethodDispatch *dispatch, OSObject *target, void *reference)
{
    (void)dispatch;
    (void)target;
    (void)reference;
    if (!device || !arguments) return kIOReturnNotReady;
    const uint32_t first = (arguments->scalarInputCount > 0) ? (uint32_t)arguments->scalarInput[0] : 0;
    /* The HAL reports nothing about its own failures, so count what it asks for here: this is
     * what tells a refused map, a missing StartIO and a silent client apart. */
    const unsigned slot = selector < kTb520fuAudioCount ? kClientSlot[selector] : 12u;
    __atomic_fetch_add(&native_tb520fu_audio_client[slot], 1, __ATOMIC_RELAXED);

    switch (selector) {
    case kTb520fuAudioGetStatus: {
        if (!arguments->structureOutput || arguments->structureOutputSize < sizeof(Tb520fuAudioStatus))
            return kIOReturnBadArgument;
        Tb520fuAudioStatus status = {};
        if (device->status(&status)) return kIOReturnNotReady;
        memcpy(arguments->structureOutput, &status, sizeof status);
        arguments->structureOutputSize = sizeof status;
        return kIOReturnSuccess;
    }
    case kTb520fuAudioSetVolume:
        return device->setVolume((int32_t)first) ? kIOReturnNotReady : kIOReturnSuccess;
    case kTb520fuAudioSetMute:
        return device->setMute(first ? 1u : 0u) ? kIOReturnNotReady : kIOReturnSuccess;
    case kTb520fuAudioStart: {
        const uint32_t mask = first ? (first & 3u) : 3u;
        startedStreams |= mask;
        return device->startStop(mask, 1) ? kIOReturnNotReady : kIOReturnSuccess;
    }
    case kTb520fuAudioStop: {
        const uint32_t mask = first ? (first & 3u) : 3u;
        startedStreams &= ~mask;
        return device->startStop(mask, 0) ? kIOReturnNotReady : kIOReturnSuccess;
    }
    case kTb520fuAudioCommitPlayback: {
        const int rc = device->commitPlayback(first);
        if (rc) __atomic_fetch_add(&native_tb520fu_audio_client[8], 1, __ATOMIC_RELAXED);
        return rc ? kIOReturnNotReady : kIOReturnSuccess;
    }
    case kTb520fuAudioFetchCapture: {
        const int rc = device->fetchCapture(first);
        if (rc) __atomic_fetch_add(&native_tb520fu_audio_client[19], 1, __ATOMIC_RELAXED);
        return rc ? kIOReturnNotReady : kIOReturnSuccess;
    }
    case kTb520fuAudioGetText: {
        if (!arguments->structureOutput || arguments->structureOutputSize < TB520FU_AUDIO_TEXT_BYTES)
            return kIOReturnBadArgument;
        if (gTextLock) IOLockLock(gTextLock);
        memcpy(arguments->structureOutput, native_tb520fu_audio_text, TB520FU_AUDIO_TEXT_BYTES);
        if (gTextLock) IOLockUnlock(gTextLock);
        arguments->structureOutputSize = TB520FU_AUDIO_TEXT_BYTES;
        return kIOReturnSuccess;
    }
    default:
        return kIOReturnUnsupported;
    }
}

/* --------------------------------- the service API -------------------------------- */

IOReturn Tb520fuAudioDevice::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                           OSDictionary *properties, IOUserClient **handler)
{
    if (type != 0 || !handler) return kIOReturnUnsupported;
    Tb520fuAudioUserClient *client = new Tb520fuAudioUserClient;
    if (!client) return kIOReturnNoMemory;
    if (!client->initWithTask(owningTask, securityID, type, properties) || !client->attach(this) ||
        !client->start(this)) {
        client->release();
        return kIOReturnNoResources;
    }
    *handler = client;
    return kIOReturnSuccess;
}

int Tb520fuAudioDevice::status(Tb520fuAudioStatus *out)
{
    if (!out) return -1;
    IOLockLock(stateLock);
    memset(out, 0, sizeof *out);
    out->magic = TB520FU_AUDIO_ABI_MAGIC;
    out->version = TB520FU_AUDIO_ABI_VERSION;
    out->size = sizeof *out;
    out->state = stage;
    out->requested_stage = options.stage;
    out->last_error = lastError;
    uint32_t flags = 0;
    if (stage >= Tb520fuAudioI2cProbe) flags |= Tb520fuAudioFlagI2c;
    if (stage >= Tb520fuAudioAmpInit) flags |= Tb520fuAudioFlagAmpControl;
    if (graph.step == Tb520fuGraphRunning && linkReady()) {
        flags |= Tb520fuAudioFlagSpeakerGraph | Tb520fuAudioFlagRunning;
        if (graph.config.open_capture) flags |= Tb520fuAudioFlagCaptureGraph;
        if (graph.handle) flags |= Tb520fuAudioFlagMapped;
    }
    if (muted) flags |= Tb520fuAudioFlagMuted;
    if (ioAudioFamily) flags |= Tb520fuAudioFlagIOAudioFamily;
    out->flags = flags;
    uint32_t present = 0, loaded = 0, writes = 0, errors = 0, readback = 0, bad = 0;
    for (uint32_t i = 0; i < kAmpCount; ++i) {
        if (amp[i].present) present++;
        if (amp[i].pairs && !amp[i].pair_errors) loaded++;
        writes += amp[i].writes;
        errors += amp[i].write_errors;
        readback += amp[i].readback;
        bad += amp[i].readback_bad;
        out->amp_identity[i] = amp[i].identity;
    }
    out->amps_present = present;
    out->amps_loaded = loaded;
    out->amps_muted = muted;
    out->amp_writes = writes;
    out->amp_write_errors = errors;
    out->amp_readback = readback;
    out->amp_readback_bad = bad;
    out->gpr_sent = graph.gpr.sent;
    out->gpr_answers = graph.answers;
    out->gpr_timeouts = graph.timeouts;
    out->gpr_foreign = graph.foreign;
    out->speaker_rate = options.rate;
    out->speaker_bits = options.speakerBits;
    out->speaker_channels = options.speakerChannels;
    out->capture_rate = options.rate;
    out->capture_bits = options.captureBits;
    out->capture_channels = options.captureChannels;
    out->volume_db = (uint32_t)(volumeDb < 0 ? -volumeDb : 0);
    out->write_done = graph.write_done;
    out->write_busy = graph.write_started > graph.write_done ? graph.write_started - graph.write_done : 0;
    out->read_done = graph.read_done;
    out->read_busy = graph.read_started > graph.read_done ? graph.read_started - graph.read_done : 0;
    out->i2c_ok = native_tb520fu_audio_stats[11];
    out->i2c_fail = native_tb520fu_audio_stats[12];
    out->buffer_bytes = sharedBytes;
    out->buffer_physical_low = (uint32_t)sharedPhysical;
    out->buffer_physical_high = (uint32_t)(sharedPhysical >> 32);
    out->counter++;
    IOLockUnlock(stateLock);
    return 0;
}

int Tb520fuAudioDevice::setVolume(int32_t db)
{
    if (db > -24) db = -24; // Initial loudspeaker safety limit.
    if (db < -96) db = -96;
    IOLockLock(stateLock);
    volumeDb = db;
    IOLockUnlock(stateLock);
    return 0;
}

int Tb520fuAudioDevice::setMute(uint32_t mute)
{
    IOLockLock(stateLock);
    muted = mute ? 1u : 0u;
    if (muted) silenceAmps();
    IOLockUnlock(stateLock);
    return 0;
}

int Tb520fuAudioDevice::startStop(uint32_t mask, uint32_t on)
{
    IOLockLock(stateLock);
    if (on && (mask & 1u) && !(streamMask & 1u)) {
        completedAtStart = graph.write_done;
        ampEnableAttempts = 0;
        ampEnableAfterUs = 0;
    }
    if ((mask & 2u) && ((streamMask & 2u) != (on ? 2u : 0u))) {
        tb520fu_graph_retire_reads(&graph);
        if (sharedHeader) {
            const uint32_t head = __atomic_load_n(&sharedHeader->captured, __ATOMIC_ACQUIRE);
            __atomic_store_n(&sharedHeader->fetched, head, __ATOMIC_RELEASE);
        }
        if (on && !micHwOk) micHwInitDone = 0;
    }
    streamMask = on ? (streamMask | mask) : (streamMask & ~mask);
    if (!on && (mask & 1u)) silenceAmps();
    if (on && tick) tick->setTimeoutMS(kTickMs);
    const int running = graph.step == Tb520fuGraphRunning && linkReady() ? 0 : -1;
    IOLockUnlock(stateLock);
    return running;
}

int Tb520fuAudioDevice::commitPlayback(uint32_t chunk)
{
    if (chunk >= TB520FU_AUDIO_CHUNKS || !sharedHeader || !playbackMap) return -1;
    IOLockLock(stateLock);
    if (!(streamMask & 1) || graph.step != Tb520fuGraphRunning || !graph.handle || !linkReady()) {
        IOLockUnlock(stateLock);
        return -1;
    }
    uint32_t playbackOffset = 0;
    if (tb520fu_graph_period(&graph, 0, &playbackOffset)) {
        IOLockUnlock(stateLock);
        return -1;
    }
    const uint32_t stagingOffset = TB520FU_AUDIO_SHARED_HEADER + chunk * TB520FU_AUDIO_CHUNK_BYTES;
    const auto *source = reinterpret_cast<const volatile int16_t *>(
        reinterpret_cast<const char *>(sharedHeader) + stagingOffset);
    const uintptr_t playbackVa = playbackMap->getVirtualAddress() + playbackOffset;
    auto *destination = reinterpret_cast<volatile int16_t *>(playbackVa);
    constexpr uint32_t samples = TB520FU_AUDIO_CHUNK_BYTES / sizeof(int16_t);
    if (muted) {
        tb520fu_audio_clear_dma(reinterpret_cast<volatile uint32_t *>(playbackVa),
                                TB520FU_AUDIO_CHUNK_BYTES / sizeof(uint32_t));
    } else {
        for (uint32_t i = 0; i < samples; ++i) destination[i] = source[i];
        tb520fu_audio_apply_gain(destination, samples, volumeDb);
    }

    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = 4u << ((ctr >> 16) & 15u);
    for (uintptr_t at = playbackVa & ~(line - 1u); at < playbackVa + TB520FU_AUDIO_CHUNK_BYTES; at += line)
        __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    const int rc = tb520fu_graph_write(&graph, playbackOffset, TB520FU_AUDIO_CHUNK_BYTES, nowUs());
    if (!rc) {
        sharedHeader->produced = sharedHeader->produced + 1u;
        sharedHeader->consumed = sharedHeader->consumed + 1u;
    }
    IOLockUnlock(stateLock);
    return rc;
}

int Tb520fuAudioDevice::fetchCapture(uint32_t chunk)
{
    if (chunk >= TB520FU_AUDIO_CHUNKS || !sharedHeader) return -1;
    IOLockLock(stateLock);
    if (graph.step != Tb520fuGraphRunning || !options.enableCapture || !linkReady()) {
        IOLockUnlock(stateLock);
        return -1;
    }
    const int rc = tb520fu_capture_consume(sharedHeader, chunk);
    IOLockUnlock(stateLock);
    return rc;
}

extern "C" int tb710fu_cdc_smmu_settled(void) __attribute__((weak_import));

static void startStreamingAudio(void *context, wait_result_t)
{
    auto *device = static_cast<Tb520fuAudioDevice *>(context);
    // CDC can defer its shared APPS SMMU takeover while storage starts.
    constexpr unsigned kPollMs = 100;
    constexpr unsigned kWaitMs = 10000;
    for (unsigned elapsed = 0; elapsed < kWaitMs && tb710fu_cdc_smmu_settled &&
         !tb710fu_cdc_smmu_settled(); elapsed += kPollMs) {
        IOSleep(kPollMs);
    }
    const bool ready = !tb710fu_cdc_smmu_settled || tb710fu_cdc_smmu_settled();
    if (!device->startGraph(ready))
        printf("TB520FU audio: ADSP graph setup failed\n");
    device->registerService();
    device->release();
}

/* Called by Macos27Services.cpp, like the other subsystems' entry points. */
extern "C" void tb520fu_audio_start(void)
{
    uint32_t stage = 0;
    if (!PE_parse_boot_argn("audio", &stage, sizeof stage) || !stage) {
        printf("TB520FU audio: not requested (add audio=1..4)\n");
        return;
    }
    gTextLock = IOLockAlloc();
    Tb520fuAudioDevice *device = OSTypeAlloc(Tb520fuAudioDevice);
    if (!device || !device->init()) {
        if (device) device->release();
        printf("TB520FU audio: service did not initialise\n");
        return;
    }
    IOService *platform = IOService::getPlatform();
    const bool attached = platform && device->attach(platform);
    if (!attached || !device->setup()) {
        if (attached) device->detach(platform);
        device->release();
        printf("TB520FU audio: stage %u did not come up; see native_tb520fu_audio_stats and the text buffer\n", stage);
        return;
    }
    if (device->options.stage == Tb520fuAudioStreaming) {
        // The ACF can come from the boot addon. Do amplifier setup above,
        // before launchd releases it, and leave the DSP DMA work to this thread.
        thread_t worker = THREAD_NULL;
        if (kernel_thread_start(startStreamingAudio, device, &worker) == KERN_SUCCESS) {
            thread_deallocate(worker);
            return; // The worker owns the allocation reference.
        }
        printf("TB520FU audio: could not start streaming worker\n");
        device->startGraph(false);
    }
    device->registerService();
    device->release();   // the platform's attachment keeps it
}
