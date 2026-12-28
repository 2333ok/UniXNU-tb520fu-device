// SPDX-License-Identifier: BSD-2-Clause-Patent
// Build with C++17 and -lcrypto. Synthetic AP packets generated independently
// with Python hmac and cryptography.hazmat.primitives.keywrap.
#include "../package/Tb520fuWifi/Station.h"
#include <cassert>
#include <cstring>
#include <openssl/hmac.h>
#include <openssl/evp.h>
namespace lapissta {
void read_random(void *p,unsigned n)
{
    for (unsigned i=0;i<n;++i) static_cast<uint8_t *>(p)[i]=32+i;
}
void hmac(const uint8_t *key,unsigned size,const uint8_t *data,unsigned n,uint8_t *out)
{
    unsigned len=20;
    assert(HMAC(EVP_sha1(),key,size,data,n,out,&len) && len==20);
}
bool unwrap(const uint8_t *key,const uint8_t *src,unsigned n,uint8_t *out)
{
    auto ctx=EVP_CIPHER_CTX_new();
    int len=0;
    bool ok=ctx && EVP_DecryptInit_ex(ctx,EVP_aes_128_wrap(),nullptr,key,nullptr)==1 &&
            EVP_DecryptUpdate(ctx,out,&len,src,n)==1 && unsigned(len)==n-8;
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}
}
static void handshake()
{
    using lapissta::Wpa;
    const uint8_t m1[] = {
        2,1,2,3,4,5,2,17,18,19,20,21,136,142,2,3,
        0,95,2,0,138,0,16,0,0,0,0,0,0,0,1,64,
        65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,
        81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,
    };
    const uint8_t m2[] = {
        2,17,18,19,20,21,2,1,2,3,4,5,136,142,2,3,
        0,117,2,1,10,0,0,0,0,0,0,0,0,0,1,32,
        33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,
        49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,144,
        140,50,168,167,113,5,221,35,232,162,25,243,208,215,191,0,
        22,48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,
        0,0,15,172,2,0,0,
    };
    const uint8_t m3[] = {
        2,1,2,3,4,5,2,17,18,19,20,21,136,142,2,3,
        0,151,2,19,202,0,16,0,0,0,0,0,0,0,2,64,
        65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,
        81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,200,
        20,45,251,185,225,166,118,248,148,3,104,75,18,9,180,0,
        56,116,157,192,112,149,89,62,161,193,42,103,209,152,149,51,
        131,120,35,219,34,3,39,0,165,102,195,218,15,121,150,91,
        252,184,84,88,84,167,40,69,182,172,133,142,191,121,67,78,
        73,135,28,226,152,33,242,160,207,
    };
    const uint8_t m4[] = {
        2,17,18,19,20,21,2,1,2,3,4,5,136,142,2,3,
        0,95,2,3,10,0,0,0,0,0,0,0,0,0,2,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,107,
        181,224,125,164,221,12,92,204,223,151,149,221,65,54,112,0,
        0,
    };
    Wpa w{};
    w.phase=Wpa::M1;
    for (unsigned i=0;i<32;++i) w.pmk[i]=i;
    auto receive=[&](const uint8_t *p,unsigned n){ w.receive(p,n,m1,m1+6,m2+113,22); };
    for (unsigned i=0;i<sizeof m1;++i) receive(m1,i);
    assert(w.phase==Wpa::M1);
    receive(m1,sizeof m1);
    assert(w.phase==Wpa::M2 && w.reply(m1,m1+6)==sizeof m2 && !memcmp(w.packet,m2,sizeof m2));
    w.phase=Wpa::M3;
    auto saved=w;
    uint8_t copy[sizeof m3];
    memcpy(copy,m3,sizeof copy);
    copy[30]=1;
    receive(copy,sizeof copy);
    assert(w.phase==Wpa::M3);
    copy[30]=2;
    copy[95]^=1;
    receive(copy,sizeof copy);
    assert(w.phase==Wpa::Failed && w.reason==1);
    for (auto c:w.ptk) assert(!c);
    w=saved;
    receive(m3,sizeof m3);
    assert(w.phase==Wpa::M4 && w.index==1 && w.gtk[15]==111);
    assert(w.reply(m1,m1+6)==sizeof m4 && !memcmp(w.packet,m4,sizeof m4));
    w.phase=Wpa::Online;
    w.clear();
    receive(m3,sizeof m3);
    assert(w.phase==Wpa::Online);
    for (auto c:w.gtk) assert(!c);
}
static lapissta::Station st{};
static LapisWifi::Radio radio{};
alignas(4096) static uint8_t data[LapisWifi::residentBytes];
static uint32_t rd(void*,uint32_t a){
 assert(!(a&3));
 assert((a>=0xa34000 && a<0xa3c000)||(a>=0xa44000 && a<0xa48000));
 return 0;
}
static void wr(void*,uint32_t a,uint32_t){rd(nullptr,a);}
int main(){
 LapisWifi::Arena pool{data,0x1810000,sizeof data};
 assert(st.plan(radio,pool,{nullptr,rd,wr}));
 assert(!radio.begin(pool,{nullptr,[](void*,uint32_t){return 0u;},[](void*,uint32_t,uint32_t){}},0));
 assert(pool.next < sizeof data); handshake();
}
