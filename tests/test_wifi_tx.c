// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <string.h>
typedef const unsigned char *mbuf_t;
typedef int ifnet_t;
static int interrupt;
int tb520fu_wifi_net(int);
static int ifnet_find_by_name(const char *s, int *i) { assert(!strcmp(s,"en0")); *i=1; return 0; }
static void ifnet_release(int i) { assert(i==1); }
void tb520fu_wifi_link(int up) { (void)up; }
static size_t mbuf_pkthdr_len(mbuf_t m) { (void)m; return 64; }
static int mbuf_copydata(mbuf_t m, int offset, size_t bytes, void *target)
{
    if (interrupt) {
        interrupt=0;
        assert(tb520fu_wifi_net(0));
        assert(tb520fu_wifi_net(1));
    }
    memcpy(target,m+offset,bytes);
    return 0;
}
#include "tx.inc"
int main(void)
{
    unsigned char packet[64]={1};
    unsigned len;
    assert(tb520fu_wifi_net(1));
    for (unsigned i=0;i<256;i++) {
        packet[0]=1;
        tb520fu_wifi_output(packet);
        interrupt=1;
        tb520fu_wifi_output(packet);
        packet[0]=2;
        tb520fu_wifi_output(packet);
        const unsigned char *frame=tb520fu_wifi_front(&len);
        assert(frame && *frame==2 && len==64);
        tb520fu_wifi_pop();
        assert(!tb520fu_wifi_front(&len));
    }
    return 0;
}
