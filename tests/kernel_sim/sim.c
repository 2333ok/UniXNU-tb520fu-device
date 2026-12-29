#include "sim.h"
#include <limits.h>
#include <string.h>

#define SLOT(t, m, off) _Static_assert(offsetof(t, m) == off, #t "." #m)
_Static_assert(sizeof(EFI_KERNEL_PROTOCOL) == 0x60 && sizeof(UINT64) == 8 &&
               sizeof(EFI_STATUS) == 8 && sizeof(KStatus) == 4 && (KStatus)-1 < 0 &&
               sizeof(TimeDuration) == 4 && INFINITE_TIME == UINT32_MAX, "ABI");
SLOT(EFI_KERNEL_PROTOCOL, Version, 0);
SLOT(EFI_KERNEL_PROTOCOL, Mutex, 0x28);
SLOT(EFI_KERNEL_PROTOCOL, WDog, 0x48);
SLOT(EFI_KERNEL_PROTOCOL, GetLibVersion, 0x50);
SLOT(EFI_KERNEL_PROTOCOL, Lock, 0x58);
_Static_assert(sizeof(WDogIntf) == 48 && sizeof(MutexIntf) == 48 &&
               sizeof(LockIntf) == 40, "subtables");
SLOT(WDogIntf, WdogEnable, 0);
SLOT(WDogIntf, WdogDisable, 8);
SLOT(WDogIntf, WdogSetBiteTimeout, 16);
SLOT(WDogIntf, WdogForcePet, 24);
SLOT(WDogIntf, WdogFirceBite, 32); // spelling in Mu
SLOT(WDogIntf, WdogSetPetTimerPeriod, 40);
SLOT(MutexIntf, MutexInit, 0);
SLOT(MutexIntf, MutexDestroy, 8);
SLOT(MutexIntf, MutexAcquire, 16);
SLOT(MutexIntf, MutexAcquireTimeout, 24);
SLOT(MutexIntf, MutexRelease, 32);
SLOT(MutexIntf, IsMutexHeld, 40);
SLOT(LockIntf, InitLock, 0);
SLOT(LockIntf, InitRecursiveLock, 8);
SLOT(LockIntf, DestroyLock, 16);
SLOT(LockIntf, AcquireLock, 24);
SLOT(LockIntf, ReleaseLock, 32);

// No handle reuse within a case, even after destruction. Aliases share state.
enum { CAP = 32 };
struct mutex {
    _Bool live;
    UINT64 id;
    unsigned owner;
    uint64_t due;
    _Bool pending;
};
struct shared {
    char name[9];
    _Bool recursive;
    unsigned refs, owner, depth;
};
struct LockType { struct shared *state; };
static struct {
    unsigned current, nm, nl;
    uint64_t now;
    Mutex mutexes[CAP];
    LockHandle locks[CAP];
    struct shared states[CAP];
} sim;

void actor(unsigned id) { sim.current = id; }
uint64_t ticks(void) { return sim.now; }

static int live(Mutex *m)
{
    for (unsigned i = 0; i < sim.nm; ++i)
        if (m == &sim.mutexes[i]) return m->live;
    return 0;
}

static Mutex *create_mutex(UINT64 id)
{
    if (!sim.current || sim.nm == CAP) return NULL;
    // Nonzero IDs must be unique in this fixture.
    for (unsigned i = 0; id && i < sim.nm; ++i)
        if (sim.mutexes[i].live && sim.mutexes[i].id == id) return NULL;
    Mutex *m = &sim.mutexes[sim.nm++];
    m->live = 1;
    m->id = id;
    return m;
}

static void destroy_mutex(Mutex *m)
{
    if (!sim.current) stop_case(BAD_CONTEXT);
    if (!live(m)) stop_case(INVALID_HANDLE);
    if (m->owner) stop_case(BUSY);
    m->live = 0;
}

// A scripted owner release is the only event. Advancing time settles all due
// releases, including those on other mutexes. A release at the deadline wins.
void release_after(Mutex *m, TimeDuration delay)
{
    if (!live(m)) stop_case(INVALID_HANDLE);
    if (!sim.current || m->owner != sim.current) stop_case(WRONG_OWNER);
    if (m->pending || delay == INFINITE_TIME || UINT64_MAX - sim.now < delay)
        stop_case(LIMIT);
    if (!delay) {
        m->owner = 0;
        return;
    }
    m->due = sim.now + delay;
    m->pending = 1;
}

static void advance(uint64_t to)
{
    sim.now = to;
    for (unsigned i = 0; i < sim.nm; ++i) {
        Mutex *m = &sim.mutexes[i];
        if (m->pending && m->due <= to) {
            m->pending = 0;
            m->owner = 0;
        }
    }
}

static KStatus timed(Mutex *m, TimeDuration wait)
{
    if (!live(m)) return ERR_INVALID_ARGS;
    if (!sim.current) return ERR_NOT_READY;
    advance(sim.now);
    if (m->owner == sim.current) return ERR_ALREADY_STARTED;
    if (m->owner) {
        if (m->pending && (wait == INFINITE_TIME || m->due - sim.now <= wait))
            advance(m->due);
        else {
            if (wait == INFINITE_TIME) return ERR_NOT_READY;
            if (UINT64_MAX - sim.now < wait) stop_case(LIMIT);
            advance(sim.now + wait);
            return ERR_TIMED_OUT;
        }
    }
    m->owner = sim.current;
    return NO_ERROR;
}

static KStatus take(Mutex *m) { return timed(m, INFINITE_TIME); }
static _Bool held(Mutex *m)
{
    return sim.current && live(m) && m->owner == sim.current;
}
static KStatus give(Mutex *m)
{
    if (!live(m)) return ERR_INVALID_ARGS;
    if (!held(m)) return ERR_NOT_READY;
    m->owner = m->pending = 0;
    return NO_ERROR;
}

static EFI_STATUS make_lock(const CHAR8 *name, LockHandle **out, _Bool recursive)
{
    if (!out) return EFI_INVALID_PARAMETER;
    *out = NULL;
    if (!sim.current) return EFI_NOT_READY;
    size_t n = 0;
    if (name) {
        while (n <= 8 && name[n]) ++n;
        if (!n || n > 8) return EFI_INVALID_PARAMETER;
    }
    if (sim.nl == CAP) return EFI_OUT_OF_RESOURCES;
    struct shared *s = &sim.states[sim.nl];
    if (name) {
        for (unsigned i = 0; i < sim.nl; ++i) {
            struct shared *other = &sim.states[i];
            if (other->refs && !strcmp(other->name, name)) {
                if (other->recursive != recursive) return EFI_INVALID_PARAMETER;
                s = other;
                break;
            }
        }
        memcpy(s->name, name, n + 1);
    }
    s->recursive = recursive;
    ++s->refs;
    *out = &sim.locks[sim.nl++];
    (*out)->state = s;
    return EFI_SUCCESS;
}

static EFI_STATUS simple(const CHAR8 *name, LockHandle **out)
{
    return make_lock(name, out, 0);
}
static EFI_STATUS recursive(const CHAR8 *name, LockHandle **out)
{
    return make_lock(name, out, 1);
}
static struct shared *lookup(LockHandle *h)
{
    if (!sim.current) stop_case(BAD_CONTEXT);
    for (unsigned i = 0; i < sim.nl; ++i)
        if (h == &sim.locks[i] && h->state) return h->state;
    stop_case(INVALID_HANDLE);
}
static void destroy_lock(LockHandle *h)
{
    struct shared *s = lookup(h);
    if (s->depth) stop_case(BUSY);
    --s->refs;
    h->state = NULL;
}
static void acquire(LockHandle *h)
{
    struct shared *s = lookup(h);
    if (s->depth && (!s->recursive || s->owner != sim.current)) stop_case(BUSY);
    if (s->depth == UINT_MAX) stop_case(LIMIT);
    s->owner = sim.current;
    ++s->depth;
}
static void release(LockHandle *h)
{
    struct shared *s = lookup(h);
    if (s->owner != sim.current) stop_case(WRONG_OWNER);
    if (!--s->depth) s->owner = 0;
}

// Even fatal callbacks terminate just the current simulation, never the host.
static void bite(void) { stop_case(BITE); }
static void unsupported(void) { stop_case(UNMODELED); }
static EFI_STATUS enable(void) { stop_case(UNMODELED); }
static EFI_STATUS period(UINT32 ms) { (void)ms; stop_case(UNMODELED); }
static UINT32 version(void) { return EFI_KERNEL_PROTOCOL_VER_LOCK_API; }

static WDogIntf dog;
static MutexIntf mutexes;
static LockIntf locks;
static const WDogIntf initial_dog = {enable, unsupported, period, unsupported, bite, period};
static const MutexIntf initial_mutexes = {create_mutex, destroy_mutex, take, timed, give, held};
static const LockIntf initial_locks = {simple, recursive, destroy_lock, acquire, release};
static const EFI_KERNEL_PROTOCOL model = {
    .Version = EFI_KERNEL_PROTOCOL_VER_LOCK_API,
    .Mutex = &mutexes, .WDog = &dog, .GetLibVersion = version, .Lock = &locks,
};

const EFI_KERNEL_PROTOCOL *start_case(void)
{
    memset(&sim, 0, sizeof sim);
    dog = initial_dog;
    mutexes = initial_mutexes;
    locks = initial_locks;
    actor(1);
    return &model;
}

// Accept only local tables. Never probe arbitrary subtable addresses.
int valid_model(const EFI_KERNEL_PROTOCOL *k, size_t bytes)
{
    if (!k || bytes != sizeof model || k->Version != 0x10005 ||
        k->GetLibVersion != version || k->WDog != &dog ||
        k->Mutex != &mutexes || k->Lock != &locks ||
        k->Interrupt || k->Timer || k->Thread || k->Event || k->Sem ||
        k->Spinlock || k->MpCpu) return 0;
    return dog.WdogEnable == enable && dog.WdogDisable == unsupported &&
           dog.WdogSetBiteTimeout == period && dog.WdogForcePet == unsupported &&
           dog.WdogFirceBite == bite && dog.WdogSetPetTimerPeriod == period &&
           mutexes.MutexInit == create_mutex && mutexes.MutexDestroy == destroy_mutex &&
           mutexes.MutexAcquire == take && mutexes.MutexAcquireTimeout == timed &&
           mutexes.MutexRelease == give && mutexes.IsMutexHeld == held &&
           locks.InitLock == simple && locks.InitRecursiveLock == recursive &&
           locks.DestroyLock == destroy_lock && locks.AcquireLock == acquire &&
           locks.ReleaseLock == release;
}
