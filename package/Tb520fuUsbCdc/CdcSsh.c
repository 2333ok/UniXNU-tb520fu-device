// SPDX-License-Identifier: BSD-2-Clause-Patent
// dev only. One serial client, one fixed loopback destination. OpenSSH handles
// authentication and encryption. Never interpret payload bytes as CDC verbs.
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/socket.h>
#include <sys/kpi_socket.h>
#include <sys/errno.h>
#include <netinet/in.h>
#include "CdcKernelTap.h"

static socket_t peer;
static uint8_t buf[2048];
static char reply[2 * sizeof(buf) + 32];

void tb520fu_ssh_close(void);
void tb520fu_ssh_request(const char *arg);

void tb520fu_ssh_close(void)
{
    if (peer) sock_close(peer);
    peer = NULL;
}

static int open_peer(void)
{
    tb520fu_ssh_close();
    struct sockaddr_in addr = {
        .sin_len = sizeof(addr), .sin_family = AF_INET,
        .sin_port = htons(222), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)
    };
    int error = sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, NULL, &peer);
    if (error) return error;
    error = sock_connect(peer, (const struct sockaddr *)&addr, MSG_DONTWAIT);
    if (error == EINPROGRESS) {
        const struct timeval timeout = { .tv_usec = 250000 };
        error = sock_connectwait(peer, &timeout);
    }
    return error;
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Stop-and-wait framing. The client retains bytes until acknowledged. A
// single append keeps console messages outside the framed SSH data.
static int exchange(const char *arg, size_t *sent, size_t *got)
{
    if (!peer) return ENOTCONN;
    size_t len = strlen(arg);
    if (len > 2048 || (len & 1)) return EINVAL;
    for (size_t i = 0; i < len; i += 2) {
        int a = nibble(arg[i]), b = nibble(arg[i + 1]);
        if (a < 0 || b < 0) return EINVAL;
        buf[i / 2] = (uint8_t)((a << 4) | b);
    }
    struct iovec io = { .iov_base = buf, .iov_len = len / 2 };
    struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1 };
    if (len) {
        int error = sock_send(peer, &msg, MSG_DONTWAIT, sent);
        if (error && error != EWOULDBLOCK) return error;
    }
    io.iov_len = sizeof(buf);
    int error = sock_receive(peer, &msg, MSG_DONTWAIT, got);
    if (error == EWOULDBLOCK) return 0;
    if (!error && !*got) return ECONNRESET;
    return error;
}

void tb520fu_ssh_request(const char *arg)
{
    static const char hex[] = "0123456789abcdef";
    size_t sent = 0, got = 0;
    int error = 0;
    if (!strcmp(arg, "open")) error = open_peer();
    else if (!strcmp(arg, "close")) tb520fu_ssh_close();
    else error = exchange(arg, &sent, &got);
    if (error) {
        tb520fu_ssh_close();
        got = 0;
    }
    size_t n = snprintf(reply, sizeof(reply), "\n@SSH %d %u ", error, (unsigned)sent);
    for (size_t i = 0; i < got; ++i) {
        reply[n++] = hex[buf[i] >> 4];
        reply[n++] = hex[buf[i] & 15];
    }
    reply[n++] = '\n';
    tb710fu_cdc_log_tap_append(reply, n);
}
