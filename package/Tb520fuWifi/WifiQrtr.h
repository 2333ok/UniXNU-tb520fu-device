/* SPDX-License-Identifier: BSD-2-Clause-Patent */
// Adapted from onepluspad-2pro-macos@c5dee36f drivers/soc/wifi/Sm8750Wifi/WifiQrtr.h.
/* package/Sm8750Power/QcomQrtr.h of this repository, copied with the include guard changed, these provenance lines added and the two
 * additions marked "Sm8750Wifi addition" below, with the "Sm8750Wifi change" of the flow-control answer (UPSTREAM has its sha256):
 * Sm8750Power is not modified, so level 5's QMI path carries
 * its own copy. The link is a different one (the Wi-Fi chip's MHI IPCR channels, not the DSP's GLINK), and the messages are far
 * larger than the DSP's, which is what the additions are for.
 *
 * The IPC router (QRTR, version 1 headers) on one link to one remote node, with the name service duties of this side: say hello, announce
 * our services to the remote once it has said hello, answer flow control, and keep the list of the services the remote announces. Our
 * services are ports with a receive callback. No allocation and no waiting: the owner feeds every received packet in and gives a send
 * callback that queues one packet (it may refuse; the counters show it). */
#ifndef LAPIS_WIFI_QRTR_H
#define LAPIS_WIFI_QRTR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_QRTR_HEADER 32u
#define QCOM_QRTR_PORT_CTRL 0xfffffffeu
#define QCOM_QRTR_NODE_BROADCAST 0xffffffffu
#define QCOM_QRTR_MAX_LOCAL 12u    /* UniXNU-piano: Sm8750Power's two ports and the eight client ports (Sm8750AdspContract.h) */
#define QCOM_QRTR_MAX_REMOTE 64u
#define QCOM_QRTR_MAX_DATA 20u   /* one data packet's payload we send */

enum {
    QCOM_QRTR_DATA = 1, QCOM_QRTR_HELLO = 2, QCOM_QRTR_BYE = 3, QCOM_QRTR_NEW_SERVER = 4, QCOM_QRTR_DEL_SERVER = 5,
    QCOM_QRTR_DEL_CLIENT = 6, QCOM_QRTR_RESUME_TX = 7, QCOM_QRTR_EXIT = 8, QCOM_QRTR_PING = 9, QCOM_QRTR_NEW_LOOKUP = 10,
    QCOM_QRTR_DEL_LOOKUP = 11,
};

typedef struct QcomQrtr QcomQrtr;
/* One packet of length bytes (header included); returns 0 when queued. */
typedef int (*QcomQrtrSend)(void *context, const uint8_t *packet, uint32_t length);
/* A data packet for one of our ports from node:port. */
typedef void (*QcomQrtrReceive)(void *context, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t from_port, const uint8_t *data,
                                uint32_t length);

struct QcomQrtr {
    uint32_t local_node, remote_node;  /* remote_node: QCOM_QRTR_NODE_BROADCAST until the remote's hello */
    uint8_t hello_sent, hello_received;
    QcomQrtrSend send;
    void *send_context;
    struct {uint32_t service, instance, port; QcomQrtrReceive receive; void *context;} local[QCOM_QRTR_MAX_LOCAL];
    uint32_t local_count;
    struct {uint32_t service, instance, node, port;} remote[QCOM_QRTR_MAX_REMOTE];
    uint32_t remote_count;
    /* counters for the log */
    uint32_t rx_packets, rx_data, rx_bad, rx_unrouted, tx_packets, tx_refused, resumes_sent;
    /* Sm8750Wifi change (P21): data packets that asked for a flow-control answer, and an answer the link refused, kept for
     * lapis_wifi_qrtr_poll (the sender's node and port, and our port the answer names) */
    uint32_t rx_confirms, resume_owed, resume_node, resume_port, resume_from;
};

void lapis_wifi_qrtr_init(QcomQrtr *q, uint32_t local_node, QcomQrtrSend send, void *send_context);
/* Adds one of our services (instance as announced: version | instance << 8) on port; announced to the remote after its hello, or at
 * once when that has been. Returns 0, or -1 when full. */
int lapis_wifi_qrtr_add_service(QcomQrtr *q, uint32_t service, uint32_t instance, uint32_t port, QcomQrtrReceive receive, void *context);
/* A client port: data packets to it go to receive, and it is never announced (UniXNU-piano addition, for the servreg listener of
 * Sm8750Qrtr.c). Returns 0, or -1 when full. */
int lapis_wifi_qrtr_add_client(QcomQrtr *q, uint32_t port, QcomQrtrReceive receive, void *context);
/* The link is up: says hello. */
void lapis_wifi_qrtr_start(QcomQrtr *q);
/* One received packet. Returns 0, or -1 when it was not a valid packet. */
int lapis_wifi_qrtr_receive(QcomQrtr *q, const uint8_t *packet, uint32_t length);
/* Sm8750Wifi addition: a data packet whose payload the caller has already placed at buffer + QCOM_QRTR_HEADER, so that nothing
 * copies it again. The WLAN firmware's board-file and calibration downloads carry 6144 data bytes per message, which neither
 * QCOM_QRTR_MAX_DATA nor a kernel stack has room for; the owner's transport buffer (in its DMA window) does. Writes the header in
 * place, zeroes the padding to the next multiple of four, and sends the whole packet. Returns 0 when queued, -1 when it does not
 * fit the buffer or the send was refused. */
int lapis_wifi_qrtr_send_buffer(QcomQrtr *q, uint8_t *buffer, uint32_t capacity, uint32_t from_port, uint32_t node, uint32_t port,
                          uint32_t length);
/* Sm8750Wifi change (P21): a flow-control answer (RESUME_TX) that the link refused when it was due, sent again. Returns 1 when one
 * went out, 0 when none was owed, -1 when the link refused it again (it stays owed). lapis_wifi_qrtr_receive sends the answer for every
 * data packet whose header asks for it: it names our port (the packet's destination) as the destination the sender resumes, and
 * goes from that port to the sender's node:port. */
int lapis_wifi_qrtr_poll(QcomQrtr *q);
/* Sm8750Wifi addition: the node and port of a remote service in the list (both filled when it returns 0, -1 when it is not
 * announced). The WLFW service is matched on its instance word as well (version | instance << 8), as the router's own lookups do:
 * the Wi-Fi firmware announces one service of several versions on this link. */
int lapis_wifi_qrtr_find_service(const QcomQrtr *q, uint32_t service, uint32_t instance, uint32_t *node, uint32_t *port);

/* ---- QMI messages carried in data packets: a 7-byte header (type, transaction, message id, length) and TLVs ---- */
#define QCOM_QMI_HEADER 7u
enum {QCOM_QMI_REQUEST = 0, QCOM_QMI_RESPONSE = 2, QCOM_QMI_INDICATION = 4};
typedef struct {uint8_t type; uint16_t transaction, message; const uint8_t *tlvs; uint32_t length;} QcomQmiMessage;
int lapis_wifi_qmi_parse(const uint8_t *data, uint32_t length, QcomQmiMessage *m);
/* The value of TLV type in m (length in *size), or null. */
const uint8_t *lapis_wifi_qmi_tlv(const QcomQmiMessage *m, uint8_t type, uint32_t *size);

#ifdef __cplusplus
}
#endif
#endif
