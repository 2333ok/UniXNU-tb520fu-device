// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in Station. Only the resident worker advances this state machine.
    Wpa keys;
    unsigned link, delivered, skipped;
    uint64_t activate;

    void keyComplete(const uint8_t *p,unsigned n)
    {
        if (keys.phase!=Wpa::PairWait && keys.phase!=Wpa::GroupWait) return;
        KeyComplete done{};
        bool group=keys.phase==Wpa::GroupWait;
        if (!assocParseKeyComplete(done,p,n) || done.vdevId || done.index!=(group?keys.index:0) ||
            !done.hasStatus || done.status || (done.flags & kWmiKeyGroup)!=unsigned(group) || __builtin_memcmp(done.peer,sta.bssid,6)) {
            keys.fail(10+group);
            return;
        }
        keys.phase=group?Wpa::Authorize:Wpa::Group;
    }
    void stopPort(unsigned code)
    {
        if (link) tb520fu_wifi_net(0);
        link=0;
        keys.fail(code);
    }
    void port(LapisWifi::Radio &r,uint64_t now)
    {
        if (keys.phase==Wpa::Failed || keys.phase==Wpa::Idle) return;
        if (sta.error || sta.disconnect || sta.step==kStaTeardown || staFinished(sta)) return stopPort(4);
        if (keys.phase!=Wpa::Online && now>keys.deadline) return stopPort(5);
        if (sta.step!=kStaAssociated || !dp.txReady) return;
        if (keys.phase==Wpa::Online) {
            if (link==1 && now>=activate && tb520fu_wifi_net(1)) link=2;
            const auto sent=dp.st.txFrames;
            for (unsigned i=0;link==2 && i<32;++i) {
                unsigned len=0;
                auto data=tb520fu_wifi_front(&len);
                if (!data) break;
                if (len<14 || __builtin_memcmp(data+6,mac,6) || Wpa::be(data+12)==0x888e) ++skipped;
                else if (!dpStageTx(dp,data,len)) break;
                tb520fu_wifi_pop();
            }
            if (sent!=dp.st.txFrames) dpFlushTx(dp,io);
            return;
        }
        if (keys.phase==Wpa::M2 || keys.phase==Wpa::M4) {
            auto n=keys.reply(mac,sta.bssid);
            if (dpStageTx(dp,keys.packet,n)) {
                keys.completions=dp.st.txCompletions;
                dpFlushTx(dp,io);
                keys.phase=keys.phase==Wpa::M2?Wpa::M3:Wpa::Pair;
            }
            return;
        }
        if (keys.phase==Wpa::Pair && dp.st.txCompletions==keys.completions) return;
        WmiWriter w{};
        uint8_t buf[192]={};
        if (keys.phase==Wpa::Pair || keys.phase==Wpa::Group) {
            KeyInstall k{};
            k.group=keys.phase==Wpa::Group;
            k.keyBytes=16;
            k.key=k.group?keys.gtk:keys.ptk+32;
            k.index=k.group?keys.index:0;
            k.rsc=k.group?keys.rsc:0;
            __builtin_memcpy(k.peer,sta.bssid,6);
            auto n=assocBuildInstallKey(w,buf,sizeof buf,k);
            if (push(r,r.endpoint,buf,n)) keys.phase=k.group?Wpa::GroupWait:Wpa::PairWait;
            eraseBytes(buf,sizeof buf);
        } else if (keys.phase==Wpa::Authorize) {
            auto n=assocBuildPeerSetParam(w,buf,sizeof buf,0,sta.bssid,kWmiPeerParamAuthorize,1);
            if (push(r,r.endpoint,buf,n)) {
                keys.clear();
                keys.phase=Wpa::Online;
                sta.authorized=true;
                tb520fu_wifi_net(0);
                link=1;
                activate=now+600;
            }
        }
    }
