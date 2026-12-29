#pragma once
#include <stddef.h>
#include <stdint.h>
#include <Protocol/EFIKernelInterface.h>

// Host-only fixture. No protocol registration, scheduler or hardware backend.
enum fault { BITE, UNMODELED, INVALID_HANDLE, BUSY, WRONG_OWNER, BAD_CONTEXT, LIMIT };
_Noreturn void stop_case(enum fault reason);
const EFI_KERNEL_PROTOCOL *start_case(void);
int valid_model(const EFI_KERNEL_PROTOCOL *k, size_t bytes);
void actor(unsigned id);  // zero represents a non-thread context
uint64_t ticks(void);
void release_after(Mutex *m, TimeDuration delay);
