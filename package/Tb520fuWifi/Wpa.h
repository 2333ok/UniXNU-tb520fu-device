// SPDX-License-Identifier: BSD-2-Clause-Patent
// WPA2-Personal/CCMP only. Packet layout and sequencing follow the station
// in UniXNU-tb710fu@4c507c1 nw_sta.c. Crypto stays in kernel corecrypto.
#pragma once
#include <stdint.h>
#include <stddef.h>
namespace lapissta {
inline void eraseBytes(void *p,size_t n)
{
    auto b=static_cast<volatile uint8_t *>(p);
    while (n--) *b++=0;
}

#if defined(__APPLE__)
extern "C" {
const void *wifiSha1() asm("_ccsha1_di");
void wifiHmac(const void *,size_t,const void *,size_t,const void *,uint8_t *) asm("_cc14_cchmac");
const void *wifiEcb() asm("_ccaes_ecb_decrypt_mode");
size_t wifiContextSize(const void *) asm("_ccecb_context_size");
int wifiInit(const void *,void *,size_t,const void *) asm("_ccecb_init");
int wifiUnwrap(const void *,void *,size_t,const void *,size_t *,void *) asm("_ccwrap_auth_decrypt");
void read_random(void *,unsigned);
}
inline void hmac(const uint8_t *key,unsigned size,const uint8_t *data,unsigned n,uint8_t *out)
{
    wifiHmac(wifiSha1(),size,key,n,data,out);
}
inline bool unwrap(const uint8_t *key,const uint8_t *src,unsigned n,uint8_t *out)
{
    alignas(16) uint8_t ctx[1024];
    auto mode=wifiEcb();
    size_t bytes=n-8;
    bool ok=wifiContextSize(mode)<=sizeof ctx && !wifiInit(mode,ctx,16,key) &&
            !wifiUnwrap(mode,ctx,n,src,&bytes,out) && bytes==n-8;
    eraseBytes(ctx,sizeof ctx);
    return ok;
}
#else
void hmac(const uint8_t *,unsigned,const uint8_t *,unsigned,uint8_t *);
bool unwrap(const uint8_t *,const uint8_t *,unsigned,uint8_t *);
void read_random(void *,unsigned);
#endif

struct Wpa {
    enum Phase { Idle, M1, M2, M3, M4, Pair, PairWait, Group, GroupWait, Authorize, Online, Failed };
    Phase phase;
    uint8_t pmk[32],ptk[48],gtk[16],snonce[32],anonce[32],counter[8];
    uint8_t packet[1024],plain[1024];
    unsigned index,reason,completions;
    uint64_t rsc,deadline;
    static unsigned be(const uint8_t *p) { return (unsigned(p[0])<<8)|p[1]; }
    void clear()
    {
        eraseBytes(pmk,sizeof pmk);
        eraseBytes(ptk,sizeof ptk);
        eraseBytes(gtk,sizeof gtk);
        eraseBytes(plain,sizeof plain);
        eraseBytes(packet,sizeof packet);
        eraseBytes(snonce,sizeof snonce);
    }
    void fail(unsigned code) { clear(); phase=Failed; reason=code; }
    static void sorted(uint8_t *p,const uint8_t *a,const uint8_t *b,unsigned n)
    {
        bool first=__builtin_memcmp(a,b,n)<0;
        __builtin_memcpy(p,first?a:b,n);
        __builtin_memcpy(p+n,first?b:a,n);
    }
    void derive(const uint8_t *local,const uint8_t *peer)
    {
        uint8_t input[100]={},digest[20];
        __builtin_memcpy(input,"Pairwise key expansion",23);
        sorted(input+23,local,peer,6);
        sorted(input+35,snonce,anonce,32);
        for (unsigned i=0;i<3;++i) {
            input[99]=i;
            hmac(pmk,32,input,sizeof input,digest);
            __builtin_memcpy(ptk+20*i,digest,i==2?8:20);
        }
        eraseBytes(digest,sizeof digest);
        eraseBytes(input,sizeof input);
    }
    bool parse(unsigned n,const uint8_t *rsn,unsigned rsnLen)
    {
        bool found=false,matched=false;
        for (unsigned i=0;i+2<=n;) {
            auto p=plain+i;
            unsigned len=p[1]+2;
            if (p[0]==221 && len==2) break;
            if (len>n-i) return false;
            if (p[0]==48) {
                if (matched || len!=rsnLen || __builtin_memcmp(p,rsn,len)) return false;
                matched=true;
            }
            if (p[0]==221 && len>=6 && !__builtin_memcmp(p+2,"\x00\x0f\xac\x01",4)) {
                if (found || len!=24) return false;
                index=p[6]&3;
                __builtin_memcpy(gtk,p+8,16);
                found=true;
            }
            i+=len;
        }
        return found && matched;
    }
    void receive(const uint8_t *frame,unsigned length,const uint8_t *local,const uint8_t *peer,
                 const uint8_t *rsn,unsigned rsnLen)
    {
        if ((phase!=M1 && phase!=M3) || length<113 || __builtin_memcmp(frame,local,6) ||
            __builtin_memcmp(frame+6,peer,6) || be(frame+12)!=0x888e) return;
        auto p=frame+14;
        unsigned n=be(p+2)+4,info=be(p+5),len=be(p+97);
        if (p[0]<1 || p[0]>2 || p[1]!=3 || p[4]!=2 || n!=99+len ||
            n>length-14 || n>sizeof packet || be(p+7)!=16) return;
        if (info==0x008a) {
            if (phase==M3 && (__builtin_memcmp(p+9,counter,8)<0 || __builtin_memcmp(p+17,anonce,32))) return;
            if (phase==M1) {
                read_random(snonce,sizeof snonce);
                __builtin_memcpy(anonce,p+17,32);
                derive(local,peer);
                eraseBytes(pmk,sizeof pmk);
            }
            __builtin_memcpy(counter,p+9,8);
            phase=M2;
            return;
        }
        if (phase!=M3 || info!=0x13ca || len<24 || (len&7) ||
            __builtin_memcmp(p+9,counter,8)<=0 || __builtin_memcmp(p+17,anonce,32)) return;
        __builtin_memcpy(packet,p,n);
        __builtin_memset(packet+81,0,16);
        uint8_t digest[20];
        hmac(ptk,16,packet,n,digest);
        unsigned diff=0;
        for (unsigned i=0;i<16;++i) diff|=digest[i]^p[81+i];
        eraseBytes(digest,sizeof digest);
        if (diff) return fail(1);
        if (!unwrap(ptk+16,p+99,len,plain)) return fail(2);
        if (!parse(len-8,rsn,rsnLen)) return fail(3);
        eraseBytes(plain,sizeof plain);
        for (unsigned i=0;i<6;++i) rsc|=uint64_t(p[65+i])<<(8*i);
        __builtin_memcpy(counter,p+9,8);
        phase=M4;
    }
    unsigned reply(const uint8_t *local,const uint8_t *peer)
    {
        static constexpr uint8_t ie[]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
        unsigned n=99+(phase==M2?sizeof ie:0);
        __builtin_memset(packet,0,n+14);
        __builtin_memcpy(packet,peer,6);
        __builtin_memcpy(packet+6,local,6);
        packet[12]=0x88; packet[13]=0x8e;
        auto p=packet+14;
        p[0]=2; p[1]=3; p[3]=n-4; p[4]=2; p[5]=phase==M2?1:3; p[6]=10;
        __builtin_memcpy(p+9,counter,8);
        if (phase==M2) {
            __builtin_memcpy(p+17,snonce,32);
            p[98]=sizeof ie;
            __builtin_memcpy(p+99,ie,sizeof ie);
        }
        uint8_t digest[20];
        hmac(ptk,16,p,n,digest);
        __builtin_memcpy(p+81,digest,16);
        eraseBytes(digest,sizeof digest);
        return n+14;
    }
};
}
