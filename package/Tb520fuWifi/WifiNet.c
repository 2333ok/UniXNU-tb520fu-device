/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Single Wi-Fi worker owns the DP rings. en0 producers never wait for it. */
#include <sys/kpi_mbuf.h>
#include <net/kpi_interface.h>
#include <net/bpf.h>

enum { Slots=128, MaxFrame=1518 };
static struct { unsigned len, generation; unsigned char bytes[MaxFrame]; } queue[Slots];
static unsigned producer,consumer,writing,generation; // Only the worker advances this. Odd means link up.
static ifnet_t interface;
extern void tb520fu_wifi_link(int);

void tb520fu_wifi_output(mbuf_t packet)
{
    unsigned link=__atomic_load_n(&generation,__ATOMIC_ACQUIRE);
    if (!(link&1) ||
        __atomic_exchange_n(&writing,1,__ATOMIC_ACQUIRE)) return;
    size_t n=mbuf_pkthdr_len(packet);
    unsigned p=__atomic_load_n(&producer,__ATOMIC_RELAXED);
    unsigned next=(p+1)%Slots;
    if (n>=14 && n<=MaxFrame && next!=__atomic_load_n(&consumer,__ATOMIC_ACQUIRE) &&
        !mbuf_copydata(packet,0,n,queue[p].bytes)) {
        queue[p].generation=link;
        queue[p].len=(unsigned)n;
        __atomic_store_n(&producer,next,__ATOMIC_RELEASE);
    }
    __atomic_store_n(&writing,0,__ATOMIC_RELEASE);
}
const unsigned char *tb520fu_wifi_front(unsigned *len)
{
    unsigned c=__atomic_load_n(&consumer,__ATOMIC_RELAXED);
    // A producer may finish copying an old packet after the disconnect flush.
    for (;;) {
        if (c==__atomic_load_n(&producer,__ATOMIC_ACQUIRE)) return 0;
        if (queue[c].generation==__atomic_load_n(&generation,__ATOMIC_ACQUIRE)) break;
        c=(c+1)%Slots;
        __atomic_store_n(&consumer,c,__ATOMIC_RELEASE);
    }
    *len=queue[c].len;
    return queue[c].bytes;
}
void tb520fu_wifi_pop(void)
{
    unsigned c=__atomic_load_n(&consumer,__ATOMIC_RELAXED);
    __atomic_store_n(&consumer,(c+1)%Slots,__ATOMIC_RELEASE);
}
int tb520fu_wifi_net(int up)
{
    if (up && !interface && ifnet_find_by_name("en0",&interface)) return 0;
    if ((__atomic_load_n(&generation,__ATOMIC_RELAXED)&1u)!=(unsigned)!!up)
        __atomic_add_fetch(&generation,1,__ATOMIC_RELEASE);
    if (!up) {
        __atomic_store_n(&consumer,__atomic_load_n(&producer,__ATOMIC_ACQUIRE),__ATOMIC_RELEASE);
    }

    tb520fu_wifi_link(up);
    if (!up && interface) {
        ifnet_release(interface);
        interface=0;
    }
    return 1;
}
int tb520fu_wifi_input(const unsigned char *frame,unsigned n)
{
    mbuf_t m;
    /* As in UniXNU-tb710fu@4c507c1 on_rx_packet, align the IP header.
     * mbuf_copyback on an empty chain can leave the first mbuf empty.
     * A single cluster covers every Ethernet frame we accept. */
    if (!interface || n<14 || n>MaxFrame) return 0;
    unsigned chunks=1;
    if (mbuf_allocpacket(MBUF_DONTWAIT,2048,&chunks,&m)) return 0;
    if (mbuf_next(m) || mbuf_maxlen(m)<n+2 ||
        mbuf_setdata(m,(unsigned char *)mbuf_datastart(m)+2,n)) {
        mbuf_freem(m);
        return 0;
    }
    __builtin_memcpy(mbuf_data(m),frame,n);
    mbuf_pkthdr_setlen(m,n);
    mbuf_pkthdr_setrcvif(m,interface);
    bpf_tap_in(interface,DLT_EN10MB,m,0,0);
    mbuf_pkthdr_setheader(m,mbuf_data(m));
    mbuf_adj(m,14);
    mbuf_setnextpkt(m,0);
    struct ifnet_stat_increment_param stats={0};
    stats.packets_in=1;
    stats.bytes_in=n;
    return ifnet_input(interface,m,&stats)==0;
}
