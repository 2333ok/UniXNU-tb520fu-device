#include "sim.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef NDEBUG
#error "Simulation checks require assertions"
#endif

static jmp_buf boundary;
static const EFI_KERNEL_PROTOCOL *k;
static MutexIntf *m;
static LockIntf *l;
static WDogIntf *w;
static unsigned count;
static int fault_code;

_Noreturn void stop_case(enum fault reason)
{
    fault_code = 1 + reason;
    longjmp(boundary, 1);
}

static void run(const char *name, void (*test)(void), int expected)
{
    k = start_case();
    assert(valid_model(k, sizeof *k));
    m = k->Mutex;
    l = k->Lock;
    w = k->WDog;
    int result = 0;
    if (setjmp(boundary) == 0) test();
    else result = fault_code;
    if (result != expected) {
        fprintf(stderr, "%s got %d expected %d\n", name, result, expected);
        abort();
    }
    printf("%02u %-22s result=%d ticks=%llu\n", ++count, name, result,
           (unsigned long long)ticks());
}

static void abi(void)
{
    assert(k->GetLibVersion() == 0x10005);
    assert(!valid_model(NULL, sizeof *k));
    for (size_t n = 0; n < sizeof *k; ++n) assert(!valid_model(k, n));
    EFI_KERNEL_PROTOCOL copy = *k;
    copy.Version = 0x10004;
    assert(!valid_model(&copy, sizeof copy));
    copy.Version = 0x1000b;
    assert(!valid_model(&copy, sizeof copy));
#define MISSING(field) do { copy = *k; copy.field = NULL; \
    assert(!valid_model(&copy, sizeof copy)); } while (0)
    MISSING(Lock);
    MISSING(Mutex);
    MISSING(WDog);
    MISSING(GetLibVersion);
#undef MISSING
    WDogIntf dw = *w;
    LockIntf dl = *l;
    MutexIntf dm = *m;
    w->WdogFirceBite = NULL;
    assert(!valid_model(k, sizeof *k));
    w->WdogFirceBite = w->WdogForcePet;
    assert(!valid_model(k, sizeof *k));
    *w = dw;
    l->InitRecursiveLock = NULL;
    assert(!valid_model(k, sizeof *k));
    *l = dl;
    m->MutexAcquireTimeout = NULL;
    assert(!valid_model(k, sizeof *k));
    *m = dm;
}

static void mutex_rules(void)
{
    Mutex *a = m->MutexInit(17);
    assert(a && !m->MutexInit(17));
    assert(m->MutexAcquire(NULL) == -8);
    assert(!m->MutexAcquire(a) && m->IsMutexHeld(a));
    assert(m->MutexAcquire(a) == ERR_ALREADY_STARTED);
    actor(2);
    assert(!m->IsMutexHeld(a) && m->MutexRelease(a) == -3);
    assert(m->MutexAcquire(a) == -3 && !ticks());
    actor(0);
    assert(!m->MutexInit(0) && m->MutexAcquireTimeout(a, 10) == -3);
    actor(1);
    assert(!m->MutexRelease(a));
    m->MutexDestroy(a);
    Mutex *b = m->MutexInit(17);
    assert(b && b != a && !m->IsMutexHeld(a));
    assert(m->MutexAcquire(a) == -8 && m->MutexRelease(a) == -8);
    m->MutexDestroy(b);
}

static void deadline(void)
{
    Mutex *a = m->MutexInit(0), *b = m->MutexInit(0);
    assert(a && b && a != b && !m->MutexAcquire(a) && !m->MutexAcquire(b));
    release_after(a, 11);
    release_after(b, 9);
    actor(2);
    assert(m->MutexAcquireTimeout(a, 0) == -13 && !ticks());
    assert(m->MutexAcquireTimeout(a, 10) == -13 && ticks() == 10);
    assert(!m->MutexAcquireTimeout(b, 0));
    assert(!m->MutexAcquireTimeout(a, 1) && ticks() == 11);
    release_after(a, 3);
    actor(1);
    assert(!m->MutexAcquireTimeout(a, 9) && ticks() == 14);
    assert(m->MutexAcquireTimeout(b, UINT32_MAX - 1) == -13);
    assert(ticks() == UINT64_C(4294967308));
    release_after(a, 7);
    actor(2);
    assert(!m->MutexAcquire(a) && ticks() == UINT64_C(4294967315));
    assert(!m->MutexRelease(a) && !m->MutexRelease(b));
    m->MutexDestroy(a);
    m->MutexDestroy(b);
}

static void cancel_event(void)
{
    Mutex *a = m->MutexInit(0), *b = m->MutexInit(0);
    assert(!m->MutexAcquire(a) && !m->MutexAcquire(b));
    release_after(a, 0);
    assert(!m->IsMutexHeld(a));
    release_after(b, 3);
    assert(!m->MutexRelease(b));
    actor(2);
    assert(!m->MutexAcquire(b));
    actor(1);
    assert(m->MutexAcquireTimeout(b, 5) == ERR_TIMED_OUT && ticks() == 5);
    actor(2);
    assert(m->IsMutexHeld(b) && !m->MutexRelease(b));
    m->MutexDestroy(a);
    m->MutexDestroy(b);
}

static void names(void)
{
    LockHandle *a, *b, *bad;
    assert(l->InitLock(NULL, NULL) == EFI_INVALID_PARAMETER);
    assert(l->InitLock("", &bad) == EFI_INVALID_PARAMETER && !bad);
    assert(l->InitLock("123456789", &bad) == EFI_INVALID_PARAMETER && !bad);
    assert(!l->InitLock(NULL, &a) && !l->InitLock(NULL, &b) && a != b);
    l->AcquireLock(a);
    l->AcquireLock(b);
    l->ReleaseLock(b);
    l->ReleaseLock(a);
    l->DestroyLock(a);
    l->DestroyLock(b);
    assert(!l->InitRecursiveLock("SMEMLOCK", &a));
    assert(!l->InitRecursiveLock("SMEMLOCK", &b) && a != b);
    assert(l->InitLock("SMEMLOCK", &bad) == EFI_INVALID_PARAMETER && !bad);
    l->AcquireLock(a);
    l->AcquireLock(b);
    l->ReleaseLock(a);
    l->ReleaseLock(b);
    l->DestroyLock(a);
    actor(2);
    l->AcquireLock(b);
    l->ReleaseLock(b);
    l->DestroyLock(b);
    assert(!l->InitLock("SMEMLOCK", &a));
    l->DestroyLock(a);
}

static void capacity(void)
{
    LockHandle *h;
    for (unsigned i = 0; i < 32; ++i)
        assert(!l->InitLock(NULL, &h) && m->MutexInit(0));
    assert(l->InitLock(NULL, &h) == EFI_OUT_OF_RESOURCES && !h);
    assert(!m->MutexInit(0));
}

static void partial_release(void)
{
    LockHandle *a, *b;
    assert(!l->InitRecursiveLock("SMEMLOCK", &a));
    assert(!l->InitRecursiveLock("SMEMLOCK", &b));
    l->AcquireLock(a);
    l->AcquireLock(a);
    l->ReleaseLock(a);
    actor(2);
    l->AcquireLock(b);
}

static LockHandle *taken(void)
{
    LockHandle *h;
    assert(!l->InitLock(NULL, &h));
    l->AcquireLock(h);
    return h;
}

static void stale(void)
{
    LockHandle *h = taken();
    l->ReleaseLock(h);
    l->DestroyLock(h);
    l->AcquireLock(h);
}
static void wrong(void) { LockHandle *h = taken(); actor(2); l->ReleaseLock(h); }
static void context(void) { LockHandle *h = taken(); actor(0); l->AcquireLock(h); }
static void twice(void) { LockHandle *h = taken(); l->ReleaseLock(h); l->ReleaseLock(h); }
static void busy_mutex(void)
{
    Mutex *a = m->MutexInit(0);
    assert(!m->MutexAcquire(a));
    m->MutexDestroy(a);
}
static void busy_lock(void) { l->DestroyLock(taken()); }
static void reenter(void) { l->AcquireLock(taken()); }
static void bite(void) { w->WdogFirceBite(); abort(); }
static void enable(void) { w->WdogEnable(); }
static void disable(void) { w->WdogDisable(); }
static void timeout(void) { w->WdogSetBiteTimeout(100); }
static void pet(void) { w->WdogForcePet(); }
static void period(void) { w->WdogSetPetTimerPeriod(10); }

#define PASS(fn) run(#fn, fn, 0)
#define FAIL(fn, error) run(#fn, fn, 1 + error)
int main(void)
{
    PASS(abi);
    PASS(mutex_rules);
    PASS(deadline);
    PASS(cancel_event);
    PASS(names);
    PASS(capacity);
    FAIL(partial_release, BUSY);
    FAIL(stale, INVALID_HANDLE);
    FAIL(wrong, WRONG_OWNER);
    FAIL(context, BAD_CONTEXT);
    FAIL(twice, WRONG_OWNER);
    FAIL(busy_mutex, BUSY);
    FAIL(busy_lock, BUSY);
    FAIL(reenter, BUSY);
    FAIL(bite, BITE);
    FAIL(enable, UNMODELED);
    FAIL(disable, UNMODELED);
    FAIL(timeout, UNMODELED);
    FAIL(pet, UNMODELED);
    FAIL(period, UNMODELED);
    PASS(names); // fresh fixture after fatal callbacks
    printf("%u cases passed including expected faults\n", count);
    return 0;
}
