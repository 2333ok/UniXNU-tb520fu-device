// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for TB520FU AudioReach capture ring, READ_DONE_V2 parsing, and shared buffer ABI.
#include "../package/Tb520fuAudio/Tb520fuAudioAbi.h"
#include "../package/Tb520fuAudio/Tb520fuAudioEngine.h"
#include "../package/Tb520fuAudio/Tb520fuAudioReach.h"
#include "../package/Tb520fuAudio/Tb520fuGpr.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static int dummy_send(void *ctx, const uint8_t *packet, uint32_t bytes)
{
    uint32_t *count = (uint32_t *)ctx;
    (void)packet;
    assert(bytes >= TB520FU_GPR_HEADER_BYTES);
    (*count)++;
    return 0;
}

static void test_read_done_v2(void)
{
    /* Payload < 20 bytes must be rejected as Tb520fuArBad */
    uint8_t short_pkt[TB520FU_GPR_HEADER_BYTES + 16];
    memset(short_pkt, 0, sizeof short_pkt);
    tb520fu_gpr_header(short_pkt, sizeof short_pkt,
                       TB520FU_GPR_DOMAIN_APPS, TB520FU_GPR_DOMAIN_ADSP,
                       TB520FU_AR_IID_CAP_SHMEM, TB520FU_GPR_PORT_CLIENT,
                       77u, TB520FU_AR_OP_READ_DONE);
    Tb520fuArAnswer ans;
    assert(tb520fu_ar_parse(short_pkt, sizeof short_pkt, &ans) == Tb520fuArBad);

    /* 56-byte SM8650 READ_DONE_V2: d+20 is timestamp_lsw, NOT offset, so ans.offset MUST be 0 */
    uint8_t v2_pkt[TB520FU_GPR_HEADER_BYTES + 56];
    memset(v2_pkt, 0, sizeof v2_pkt);
    tb520fu_gpr_header(v2_pkt, sizeof v2_pkt,
                       TB520FU_GPR_DOMAIN_APPS, TB520FU_GPR_DOMAIN_ADSP,
                       TB520FU_AR_IID_CAP_SHMEM, TB520FU_GPR_PORT_CLIENT,
                       88u, TB520FU_AR_OP_READ_DONE);
    uint8_t *pay = v2_pkt + TB520FU_GPR_HEADER_BYTES;
    put32(pay + 0, 0u);           /* data_status */
    put32(pay + 4, 0xd0001e00u);  /* lsw */
    put32(pay + 8, 0u);           /* msw */
    put32(pay + 12, 0x11223344u); /* mem_map_handle */
    put32(pay + 16, 1920u);       /* data_size */
    put32(pay + 20, 0xdeadbeefu); /* timestamp_lsw (must NOT be parsed as offset!) */
    put32(pay + 36, 1920u);       /* buf_size */

    assert(tb520fu_ar_parse(v2_pkt, sizeof v2_pkt, &ans) == Tb520fuArReadDone);
    assert(ans.status == 0u);
    assert(ans.address == 0xd0001e00ull);
    assert(ans.handle == 0x11223344u);
    assert(ans.data_bytes == 1920u);
    assert(ans.offset == 0u);
    assert(ans.token == 88u);
}

static void test_capture_publish_and_consume(void)
{
    uint8_t region[TB520FU_AUDIO_SHARED_HEADER + 2u * TB520FU_AUDIO_SHARED_BYTES];
    memset(region, 0, sizeof region);
    Tb520fuAudioSharedHeader *hdr = (Tb520fuAudioSharedHeader *)region;
    hdr->magic = TB520FU_AUDIO_ABI_MAGIC;
    hdr->version = TB520FU_AUDIO_ABI_VERSION;
    hdr->bytes = sizeof region;
    hdr->chunk_bytes = TB520FU_AUDIO_CHUNK_BYTES;
    hdr->chunks = TB520FU_AUDIO_CHUNKS;

    int16_t pcm16[TB520FU_AUDIO_CHUNK_BYTES / sizeof(int16_t)];
    for (unsigned i = 0; i < TB520FU_AUDIO_CHUNK_BYTES / sizeof(int16_t); ++i)
        pcm16[i] = (int16_t)(i - 400);

    for (unsigned c = 0; c < TB520FU_AUDIO_CHUNKS; ++c) {
        assert(tb520fu_capture_publish(hdr, (const volatile uint8_t *)pcm16, 0, sizeof pcm16, 2, 16) == 0);
        assert(hdr->captured == c + 1u);
    }
    /* Ring full: next publish drops */
    assert(tb520fu_capture_publish(hdr, (const volatile uint8_t *)pcm16, 0, sizeof pcm16, 2, 16) != 0);
    assert(hdr->captured == TB520FU_AUDIO_CHUNKS);

    /* Verify contents of chunk 0 */
    const int16_t *cap0 = (const int16_t *)(region + TB520FU_AUDIO_SHARED_HEADER + TB520FU_AUDIO_SHARED_BYTES);
    assert(memcmp(cap0, pcm16, sizeof pcm16) == 0);

    /* Out-of-order consume fails */
    assert(tb520fu_capture_consume(hdr, 1) != 0);
    for (unsigned c = 0; c < TB520FU_AUDIO_CHUNKS; ++c) {
        assert(tb520fu_capture_consume(hdr, c) == 0);
        assert(hdr->fetched == c + 1u);
    }
    /* Empty ring fails */
    assert(tb520fu_capture_consume(hdr, 0) != 0);

    /* 32-bit stereo downshift test (within one 1920-byte DMA read period = 240 frames) */
    int32_t pcm32[2 * (TB520FU_AUDIO_PERIOD_FRAMES / 2u)];
    for (unsigned i = 0; i < 2u * (TB520FU_AUDIO_PERIOD_FRAMES / 2u); ++i)
        pcm32[i] = (int32_t)((uint32_t)(int32_t)(i - 100) << 16);
    assert(tb520fu_capture_publish(hdr, (const volatile uint8_t *)pcm32, 0, sizeof pcm32, 2, 32) == 0);
    assert(cap0[0] == -100 && cap0[1] == -99 && cap0[100] == 0);
}

static void test_graph_periods_and_retire(void)
{
    Tb520fuAudioGraph g;
    Tb520fuGraphConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.open_capture = 1;
    cfg.map_buffer = 1;
    cfg.gpr_dst_domain = TB520FU_GPR_DOMAIN_ADSP;
    cfg.gpr_src_domain = TB520FU_GPR_DOMAIN_APPS;
    cfg.buffer_address = 0xd0000000ull;
    cfg.buffer_bytes = 8u * TB520FU_AUDIO_CHUNK_BYTES;

    uint32_t sent = 0;
    Tb520fuAudioPort port = {dummy_send, &sent};
    tb520fu_graph_init(&g, &port, &cfg);
    g.step = Tb520fuGraphRunning;
    g.handle = 0x12345678u;

    /* Allocate 4 playback and 4 capture periods simultaneously with zero overlap */
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t off = 0;
        assert(tb520fu_graph_period(&g, 0, &off) == 0);
        assert(off == i * TB520FU_AUDIO_CHUNK_BYTES);
        assert(tb520fu_graph_write(&g, off, TB520FU_AUDIO_CHUNK_BYTES, 1000 + i) == 0);
    }
    /* 5th playback period must fail (all 4 playback slots in use) */
    uint32_t off = 0;
    assert(tb520fu_graph_period(&g, 0, &off) != 0);

    for (unsigned i = 0; i < 4; ++i) {
        assert(tb520fu_graph_period(&g, 1, &off) == 0);
        assert(off == (4u + i) * TB520FU_AUDIO_CHUNK_BYTES);
        assert(tb520fu_graph_read(&g, off, TB520FU_AUDIO_CHUNK_BYTES, 2000 + i) == 0);
    }
    /* 5th capture period must fail */
    assert(tb520fu_graph_period(&g, 1, &off) != 0);
    assert(g.read_started == 4u && g.read_done == 0u);

    /* Retire in-flight reads; verify READ_DONE_V2 matching them increments discard_completed */
    tb520fu_graph_retire_reads(&g);
    uint8_t pkt[TB520FU_GPR_HEADER_BYTES + 56];
    memset(pkt, 0, sizeof pkt);
    tb520fu_gpr_header(pkt, sizeof pkt,
                       TB520FU_GPR_DOMAIN_APPS, TB520FU_GPR_DOMAIN_ADSP,
                       TB520FU_AR_IID_CAP_SHMEM, TB520FU_GPR_PORT_CLIENT,
                       g.data[4].token, TB520FU_AR_OP_READ_DONE);
    uint8_t *pay = pkt + TB520FU_GPR_HEADER_BYTES;
    put32(pay + 0, 0u);
    put32(pay + 4, (uint32_t)(0xd0000000u + 4u * TB520FU_AUDIO_CHUNK_BYTES));
    put32(pay + 8, 0u);
    put32(pay + 12, g.handle);
    put32(pay + 16, TB520FU_AUDIO_CHUNK_BYTES);
    put32(pay + 20, 0u);
    put32(pay + 36, TB520FU_AUDIO_CHUNK_BYTES);

    assert(tb520fu_graph_packet(&g, pkt, sizeof pkt) == 1);
    assert(g.read_done == 1u);
    assert(g.discard_completed == 1u);
    assert(g.discard_reads == 0xe0u);
}

int main(void)
{
    test_read_done_v2();
    test_capture_publish_and_consume();
    test_graph_periods_and_retire();
    printf("PASS: test_audio_capture\n");
    return 0;
}
