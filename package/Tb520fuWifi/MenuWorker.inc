// SPDX-License-Identifier: BSD-2-Clause-Patent
// All transition and teardown operations run on the existing MHI worker.
bool nativeMenu, announced, leaving;
air::Profile attempt;

void menuStart(uint64_t now)
{
    auto &s=station;
    attempt.length=s.targetLength;
    __builtin_memcpy(attempt.ssid,s.target,32);
    __builtin_memcpy(attempt.pmk,s.keys.pmk,32);
    announced=leaving=false;
    s.keys.reason=0;
    s.keys.rsc=0;
    s.keys.index=0;
    s.start(now);
}

void menuTick(uint64_t now)
{
    using namespace lapissta;
    auto &s=station;
    air::Profile p{};
    auto cmd=air::next(s.active,announced,p,now);
    if (cmd==air::Scan) {
        unsigned ready=1;
        __atomic_compare_exchange_n(&scanState,&ready,2,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
    }
    if (cmd==air::Join) {
        unsigned ready=1;
        if (__atomic_compare_exchange_n(&scanState,&ready,4,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) {
            s.targetLength=p.length;
            __builtin_memcpy(s.target,p.ssid,32);
            __builtin_memcpy(s.preferred,p.bssid,6);
            __builtin_memcpy(s.keys.pmk,p.pmk,32);
            menuStart(now);
        } else air::finish(false,p.bssid,4);
        eraseBytes(&p,sizeof p);
    }
    if (!s.active) return;
    if (cmd==air::Leave && !leaving) {
        leaving=true;
        s.stopPort(4);
        staStop(s.sta,now);
    }
    if (!announced && !leaving && s.link==2) {
        announced=true;
        air::remember(attempt);
        eraseBytes(&attempt,sizeof attempt);
        air::finish(true,s.sta.bssid,0);
    }
    if (s.keys.phase==Wpa::Failed && s.sta.step!=kStaTeardown && !staFinished(s.sta))
        staStop(s.sta,now);
    if (!staFinished(s.sta)) return;
    if (s.link) s.stopPort(4);
    if (!announced && !leaving) air::finish(false,s.sta.bssid,s.keys.reason);
    air::down(!leaving,s.sta.disconnectReason);
    eraseBytes(&attempt,sizeof attempt);
    s.keys.clear();
    dpTxStop(s.dp);
    s.active=0;
    announced=leaving=false;
    __builtin_memset(s.preferred,0,6);
    __atomic_store_n(&scanState,1,__ATOMIC_RELEASE);
}
