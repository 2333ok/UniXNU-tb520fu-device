#pragma once
#include "sim.h"

// One simulated UFS controller. Only virtual actors, no hardware callbacks.
struct device {
    LockHandle *lock;
    unsigned live, registered, events;
    enum PwrTxnType last;
};
const EFI_KERNEL_PROTOCOL *power_model(int accept);
EFI_STATUS attach(struct device *d, const EFI_KERNEL_PROTOCOL *k);
EFI_STATUS detach(struct device *d);
EFI_STATUS deliver(enum PwrTxnType event);
// Split delivery for testing teardown while a notification is in flight.
EFI_STATUS begin_event(enum PwrTxnType event);
EFI_STATUS finish_event(void);
