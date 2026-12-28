/* SPDX-License-Identifier: BSD-2-Clause-Patent */
// Adapted from onepluspad-2pro-macos@c5dee36f drivers/soc/wifi/Sm8750Wifi/WifiQrtr.c.
/* package/Sm8750Power/QcomQrtr.c of this repository, copied with these provenance lines, the include of the copied header and the
 * additions marked "Sm8750Wifi addition": two at the end, and the received header in either version (before lapis_wifi_qrtr_receive,
 * which reads it through that; UPSTREAM has the original's sha256); and one "Sm8750Wifi change": the address of the flow-control
 * answer (resume_tx, before lapis_wifi_qrtr_receive). Sm8750Power is not modified. */
#include "WifiQrtr.h"

static uint16_t le16(const uint8_t *p) {return (uint16_t)(p[0] | (uint16_t)p[1] << 8);}
static uint32_t le32(const uint8_t *p) {return (uint32_t)le16(p) | (uint32_t)le16(p + 2) << 16;}
static void put16(uint8_t *p, uint32_t v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);}
static void put32(uint8_t *p, uint32_t v) {put16(p, v); put16(p + 2, v >> 16);}

#define CTRL_BYTES 20u  /* command and four words */
#define MAX_PACKET (QCOM_QRTR_HEADER + QCOM_QRTR_MAX_DATA)

void lapis_wifi_qrtr_init(QcomQrtr *q, uint32_t local_node, QcomQrtrSend send, void *send_context)
{
    *q = (QcomQrtr){0};
    q->local_node = local_node;
    q->remote_node = QCOM_QRTR_NODE_BROADCAST;
    q->send = send;
    q->send_context = send_context;
}

static int emit(QcomQrtr *q, uint32_t type, uint32_t from_port, uint32_t node, uint32_t port, const uint8_t *data, uint32_t length)
{
    uint8_t packet[MAX_PACKET];
    const uint32_t padded = (length + 3) & ~3u;
    if (length > QCOM_QRTR_MAX_DATA || QCOM_QRTR_HEADER + padded > sizeof packet) return -1;
    put32(packet, 1);
    put32(packet + 4, type);
    put32(packet + 8, q->local_node);
    put32(packet + 12, from_port);
    put32(packet + 16, 0);  /* confirm_rx: we never ask for flow control acks */
    put32(packet + 20, length);
    put32(packet + 24, node);
    put32(packet + 28, port);
    for (uint32_t i = 0; i < padded; ++i) packet[QCOM_QRTR_HEADER + i] = i < length ? data[i] : 0;
    if (q->send(q->send_context, packet, QCOM_QRTR_HEADER + padded)) {q->tx_refused++; return -1;}
    q->tx_packets++;
    return 0;
}

static int control(QcomQrtr *q, uint32_t command, const uint32_t words[4])
{
    uint8_t pkt[CTRL_BYTES] = {0};
    put32(pkt, command);
    for (unsigned i = 0; words && i < 4; ++i) put32(pkt + 4 + 4 * i, words[i]);
    return emit(q, command, QCOM_QRTR_PORT_CTRL, q->remote_node, QCOM_QRTR_PORT_CTRL, pkt, sizeof pkt);
}

static void announce(QcomQrtr *q, unsigned i)
{
    if (!q->local[i].service) return;  /* a client port (lapis_wifi_qrtr_add_client): it receives answers, it is not a server */
    const uint32_t words[4] = {q->local[i].service, q->local[i].instance, q->local_node, q->local[i].port};
    control(q, QCOM_QRTR_NEW_SERVER, words);
}

int lapis_wifi_qrtr_add_service(QcomQrtr *q, uint32_t service, uint32_t instance, uint32_t port, QcomQrtrReceive receive, void *context)
{
    if (q->local_count == QCOM_QRTR_MAX_LOCAL || port == QCOM_QRTR_PORT_CTRL) return -1;
    const unsigned i = q->local_count++;
    q->local[i].service = service; q->local[i].instance = instance; q->local[i].port = port;
    q->local[i].receive = receive; q->local[i].context = context;
    if (q->hello_received) announce(q, i);
    return 0;
}

int lapis_wifi_qrtr_add_client(QcomQrtr *q, uint32_t port, QcomQrtrReceive receive, void *context)
{
    return lapis_wifi_qrtr_add_service(q, 0, 0, port, receive, context);
}

void lapis_wifi_qrtr_start(QcomQrtr *q)
{
    if (!control(q, QCOM_QRTR_HELLO, 0)) q->hello_sent = 1;
}

static void remote_server(QcomQrtr *q, const uint8_t *w, int add)
{
    const uint32_t service = le32(w), instance = le32(w + 4), node = le32(w + 8), port = le32(w + 12);
    if (!service && !instance && !node && !port) return;  /* the end of a listing */
    for (uint32_t i = 0; i < q->remote_count; ++i) {
        if (q->remote[i].node != node || q->remote[i].port != port) continue;
        if (add) {q->remote[i].service = service; q->remote[i].instance = instance; return;}
        q->remote[i] = q->remote[--q->remote_count];
        return;
    }
    if (!add || q->remote_count == QCOM_QRTR_MAX_REMOTE) return;
    q->remote[q->remote_count].service = service; q->remote[q->remote_count].instance = instance;
    q->remote[q->remote_count].node = node; q->remote[q->remote_count].port = port;
    q->remote_count++;
}

/* Sm8750Wifi addition: the header of a received packet in either version the router protocol has. Version 1 (the first word 1):
 * 32 bytes of 32-bit words, as this file sends. Version 2 (the first byte 3): version, type, flags (bit 0: the sender wants a
 * RESUME_TX), the count of optional 32-bit words, a 32-bit size, then 16-bit source node and port and destination node and port
 * (port 0xffff is the control port), and the optional words; a remote may use it on a link where this side sends version 1.
 * Returns the header's length, 0 when it is not a header. */
static uint32_t header(const uint8_t *p, uint32_t length, uint32_t *type, uint32_t *src_node, uint32_t *src_port,
                       uint32_t *confirm, uint32_t *size, uint32_t *dst_port)
{
    if (length >= QCOM_QRTR_HEADER && le32(p) == 1) {
        *type = le32(p + 4); *src_node = le32(p + 8); *src_port = le32(p + 12);
        *confirm = le32(p + 16); *size = le32(p + 20); *dst_port = le32(p + 28);
        return QCOM_QRTR_HEADER;
    }
    if (length < 16 || p[0] != 3) return 0;
    const uint32_t bytes = 16u + 4u * p[3];
    if (length < bytes) return 0;
    *type = p[1]; *confirm = p[2] & 1u; *size = le32(p + 4);
    *src_node = le16(p + 8); *src_port = le16(p + 10); *dst_port = le16(p + 14);
    if (*src_port == 0xffffu) *src_port = QCOM_QRTR_PORT_CTRL;
    if (*dst_port == 0xffffu) *dst_port = QCOM_QRTR_PORT_CTRL;
    return bytes;
}

/* Sm8750Wifi change (2026-11-12, P21 in docs/drivers/wifi.md section 10.26): the flow-control answer as the router protocol has it.
 * A sender that sets confirm_rx counts the packets it has sent to one destination node:port and stops sending to it at its
 * high-water mark (net/qrtr: ten packets, the confirmation asked for on the fifth) until a RESUME_TX names that destination. The
 * payload's client node and port are therefore the *receiver's* own address (ours: the data packet's destination), and the packet
 * goes from that port to the sender's node:port (net/qrtr's form, which the WLAN firmware answers on Ubuntu). The copied file put
 * the sender's own address in the payload and sent it from the control port: the WLAN firmware matched it to no flow and sent
 * nothing more after its tenth packet to our port (the 2026-11-12 boots: 10 data packets in, the answer to the regulatory
 * database's last segment never came). An answer the link refuses is kept and sent again by lapis_wifi_qrtr_poll. */
static int resume_tx(QcomQrtr *q, uint32_t node, uint32_t port, uint32_t our_port)
{
    uint8_t pkt[CTRL_BYTES] = {0};
    put32(pkt, QCOM_QRTR_RESUME_TX);
    put32(pkt + 4, q->local_node);
    put32(pkt + 8, our_port);
    if (!emit(q, QCOM_QRTR_RESUME_TX, our_port, node, port, pkt, sizeof pkt)) {
        q->resumes_sent++;
        q->resume_owed = 0;
        return 0;
    }
    q->resume_owed = 1;
    q->resume_node = node;
    q->resume_port = port;
    q->resume_from = our_port;
    return -1;
}

int lapis_wifi_qrtr_receive(QcomQrtr *q, const uint8_t *packet, uint32_t length)
{
    uint32_t type = 0, src_node = 0, src_port = 0, confirm = 0, size = 0, dst_port = 0;
    const uint32_t bytes = header(packet, length, &type, &src_node, &src_port, &confirm, &size, &dst_port);
    if (!bytes) {q->rx_bad++; return -1;}
    if (size > length - bytes) {q->rx_bad++; return -1;}
    const uint8_t *data = packet + bytes;
    q->rx_packets++;
    if (type == QCOM_QRTR_DATA) {
        q->rx_data++;
        unsigned i = 0;
        while (i < q->local_count && q->local[i].port != dst_port) ++i;
        if (i < q->local_count) q->local[i].receive(q->local[i].context, q, dst_port, src_node, src_port, data, size);
        else q->rx_unrouted++;
        if (confirm) {  /* the sender waits for this before it sends more to the port (Sm8750Wifi change: resume_tx) */
            q->rx_confirms++;
            resume_tx(q, src_node, src_port, dst_port);
        }
        return 0;
    }
    /* control packets carry their command again in the payload */
    if (size < 4) {q->rx_bad++; return -1;}
    switch (type) {
    case QCOM_QRTR_HELLO:
        q->remote_node = src_node;
        if (!q->hello_sent) lapis_wifi_qrtr_start(q);
        q->hello_received = 1;
        for (unsigned i = 0; i < q->local_count; ++i) announce(q, i);
        break;
    case QCOM_QRTR_NEW_SERVER:
    case QCOM_QRTR_DEL_SERVER:
        if (size >= CTRL_BYTES) remote_server(q, data + 4, type == QCOM_QRTR_NEW_SERVER);
        break;
    case QCOM_QRTR_BYE:
        q->remote_count = 0;
        q->hello_received = 0;
        break;
    default:  /* DEL_CLIENT, RESUME_TX (we never ask), PING, lookups (the remote keeps its own name service) */
        break;
    }
    return 0;
}

/* ---- Sm8750Wifi additions (WifiQrtr.h) ---- */
/* Sm8750Wifi change (P21): a flow-control answer the link refused, sent again (the owner calls this on every turn). */
int lapis_wifi_qrtr_poll(QcomQrtr *q)
{
    if (!q || !q->resume_owed) return 0;
    return resume_tx(q, q->resume_node, q->resume_port, q->resume_from) ? -1 : 1;
}

int lapis_wifi_qrtr_send_buffer(QcomQrtr *q, uint8_t *buffer, uint32_t capacity, uint32_t from_port, uint32_t node, uint32_t port,
                          uint32_t length)
{
    const uint32_t padded = (length + 3) & ~3u;
    uint32_t i;
    if (!q || !buffer || capacity < QCOM_QRTR_HEADER || padded < length || padded > capacity - QCOM_QRTR_HEADER) return -1;
    put32(buffer, 1);
    put32(buffer + 4, QCOM_QRTR_DATA);
    put32(buffer + 8, q->local_node);
    put32(buffer + 12, from_port);
    put32(buffer + 16, 0);  /* confirm_rx: we never ask for flow control acks */
    put32(buffer + 20, length);
    put32(buffer + 24, node);
    put32(buffer + 28, port);
    for (i = length; i < padded; ++i) buffer[QCOM_QRTR_HEADER + i] = 0;
    if (q->send(q->send_context, buffer, QCOM_QRTR_HEADER + padded)) {q->tx_refused++; return -1;}
    q->tx_packets++;
    return 0;
}

int lapis_wifi_qrtr_find_service(const QcomQrtr *q, uint32_t service, uint32_t instance, uint32_t *node, uint32_t *port)
{
    for (uint32_t i = 0; i < q->remote_count; ++i) {
        if (q->remote[i].service != service) continue;
        if (instance && q->remote[i].instance != instance) continue;
        if (node) *node = q->remote[i].node;
        if (port) *port = q->remote[i].port;
        return 0;
    }
    return -1;
}

/* ---- QMI ---- */
int lapis_wifi_qmi_parse(const uint8_t *data, uint32_t length, QcomQmiMessage *m)
{
    if (length < QCOM_QMI_HEADER) return -1;
    m->type = data[0];
    m->transaction = le16(data + 1);
    m->message = le16(data + 3);
    m->length = le16(data + 5);
    if (m->length != length - QCOM_QMI_HEADER) return -1;
    for (uint32_t at = QCOM_QMI_HEADER; at < length;) {
        if (length - at < 3) return -1;
        at += 3 + le16(data + at + 1);
        if (at > length) return -1;
    }
    m->tlvs = data + QCOM_QMI_HEADER;
    return 0;
}

const uint8_t *lapis_wifi_qmi_tlv(const QcomQmiMessage *m, uint8_t type, uint32_t *size)
{
    for (uint32_t at = 0; at + 3 <= m->length;) {
        const uint32_t n = le16(m->tlvs + at + 1);
        if (n > m->length - at - 3) return 0;
        if (m->tlvs[at] == type) {*size = n; return m->tlvs + at + 3;}
        at += 3 + n;
    }
    return 0;
}
