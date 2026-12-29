#include "power.h"

_Static_assert(offsetof(MpCpuIntf, RegisterPwrTransitionNotify) == 0x58 &&
               offsetof(MpCpuIntf, UnRegisterPwrTransitionNotify) == 0x60 &&
               DevicePwrOFF == 1 && DevicePwrON == 2, "Mu power slots");

static EFI_KERNEL_PROTOCOL kernel;
static struct device *current;
static PwrTxnNotifyFn callback;
static int supported;
static enum PwrTxnType dispatching;

static void record(enum PwrTxnType event, void *arg)
{
    struct device *d = arg;
    if (!dispatching || !d || d != current || !d->live || !d->registered)
        stop_case(INVALID_HANDLE);
    kernel.Lock->AcquireLock(d->lock);
    d->last = event;
    d->events++;
    kernel.Lock->ReleaseLock(d->lock);
}

static EFI_STATUS subscribe(PwrTxnNotifyFn fn, void *arg)
{
    if (!fn || fn != record || !current || arg != current) return EFI_INVALID_PARAMETER;
    if (!supported) return EFI_UNSUPPORTED;
    if (callback) return EFI_ALREADY_STARTED;
    callback = fn;
    current->registered = 1;
    return EFI_SUCCESS;
}

static EFI_STATUS unsubscribe(PwrTxnNotifyFn fn)
{
    if (!fn || fn != callback) return EFI_NOT_FOUND;
    if (dispatching) return EFI_NOT_READY;
    callback = NULL;
    current->registered = 0;
    return EFI_SUCCESS;
}

static MpCpuIntf mp;
const EFI_KERNEL_PROTOCOL *power_model(int accept)
{
    if (current) return NULL;
    kernel = *start_case();
    mp = (MpCpuIntf){.RegisterPwrTransitionNotify = subscribe,
                     .UnRegisterPwrTransitionNotify = unsubscribe};
    kernel.MpCpu = &mp;
    supported = accept;
    return &kernel;
}

EFI_STATUS attach(struct device *d, const EFI_KERNEL_PROTOCOL *k)
{
    if (!d || !k || k != &kernel || k->MpCpu != &mp ||
        mp.RegisterPwrTransitionNotify != subscribe ||
        mp.UnRegisterPwrTransitionNotify != unsubscribe) return EFI_INVALID_PARAMETER;
    if (current) return EFI_ALREADY_STARTED;
    EFI_KERNEL_PROTOCOL base = *k;
    base.MpCpu = NULL;
    if (!valid_model(&base, sizeof base)) return EFI_INVALID_PARAMETER;
    *d = (struct device){0};
    EFI_STATUS status = k->Lock->InitRecursiveLock("UFS_DRVR", &d->lock);
    if (status != EFI_SUCCESS) return status;
    current = d;
    d->live = 1;
    // A rejected notification leaves the local consumer open but unsubscribed.
    return mp.RegisterPwrTransitionNotify(record, d);
}

EFI_STATUS begin_event(enum PwrTxnType event)
{
    if (event != DevicePwrOFF && event != DevicePwrON) return EFI_INVALID_PARAMETER;
    if (!callback) return EFI_NOT_FOUND;
    if (dispatching) return EFI_NOT_READY;
    dispatching = event;
    return EFI_SUCCESS;
}

EFI_STATUS finish_event(void)
{
    if (!dispatching) return EFI_NOT_READY;
    callback(dispatching, current);
    dispatching = DevicePwrNone;
    return EFI_SUCCESS;
}

EFI_STATUS deliver(enum PwrTxnType event)
{
    EFI_STATUS status = begin_event(event);
    return status == EFI_SUCCESS ? finish_event() : status;
}

EFI_STATUS detach(struct device *d)
{
    if (!d || d != current) return EFI_NOT_FOUND;
    if (dispatching) return EFI_NOT_READY;
    if (d->registered) {
        if (mp.UnRegisterPwrTransitionNotify != unsubscribe) return EFI_INVALID_PARAMETER;
        EFI_STATUS status = mp.UnRegisterPwrTransitionNotify(record);
        if (status != EFI_SUCCESS) return status;
    }
    kernel.Lock->DestroyLock(d->lock);
    d->lock = NULL;
    d->live = 0;
    current = NULL;
    return EFI_SUCCESS;
}
