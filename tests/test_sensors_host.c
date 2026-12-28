// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for TB520FU ADSP Sensors (SensorsPack, SensorsSsc, SensorsPb, QcomQrtr, SensorsArena).
#include "../package/Tb520fuSensors/QcomQrtr.h"
#include "../package/Tb520fuSensors/SensorsArena.h"
#include "../package/Tb520fuSensors/SensorsPack.h"
#include "../package/Tb520fuSensors/SensorsPb.h"
#include "../package/Tb520fuSensors/SensorsSsc.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_pack(const char *path)
{
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long sz = ftell(fp);
    assert(sz > 32 && sz < 8 * 1024 * 1024);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, fp) == (size_t)sz);
    fclose(fp);

    SspHeader h;
    assert(ssp_header(buf, (uint32_t)sz, &h) == 0);
    assert(h.total == (uint64_t)sz);
    SspPack p;
    assert(ssp_open(&p, &h, buf + SSP_HEADER) == 0);

    /* Verify lapis soc0 properties */
    int idx = ssp_find(&p, "/sys/devices/soc0/hw_platform");
    assert(idx >= 0);
    SspEntry e;
    ssp_entry(&p, (uint32_t)idx, &e);
    assert(e.size == 4 && memcmp(buf + e.offset, "QRD\n", 4) == 0);

    idx = ssp_find(&p, "/sys/devices/soc0/soc_id");
    assert(idx >= 0);
    ssp_entry(&p, (uint32_t)idx, &e);
    assert(e.size == 4 && memcmp(buf + e.offset, "557\n", 4) == 0);

    idx = ssp_find(&p, "/sys/devices/soc0/sensor_tp");
    assert(idx >= 0);
    ssp_entry(&p, (uint32_t)idx, &e);
    assert(e.size == 6 && memcmp(buf + e.offset, "Lapis\n", 6) == 0);

    /* Verify sns_reg_config references sensor_tp */
    idx = ssp_find(&p, "/vendor/etc/sensors/sns_reg_config");
    assert(idx >= 0);
    ssp_entry(&p, (uint32_t)idx, &e);
    char *reg = (char *)malloc((size_t)e.size + 1);
    assert(reg != NULL);
    memcpy(reg, buf + e.offset, (size_t)e.size);
    reg[e.size] = '\0';
    assert(strstr(reg, "file=sensor_tp=/sys/devices/soc0/sensor_tp") != NULL);
    free(reg);

    /* Verify lapis sensor configs exist and kirby configs were excluded */
    assert(ssp_find(&p, "/vendor/etc/sensors/config/lanai_icm4x6xx_0_lapis.json") >= 0);
    assert(ssp_find(&p, "/vendor/etc/sensors/config/lanai_bu52053nvx_0_lapis.json") >= 0);
    assert(ssp_find(&p, "/vendor/etc/sensors/config/lanai_lsm6dso_lapis.json") >= 0);
    assert(ssp_find(&p, "/vendor/etc/sensors/config/lanai_icm4x6xx_0_kirby.json") < 0);
    assert(ssp_find(&p, "/vendor/etc/sensors/config/lanai_bu52053nvx_0_kirby.json") < 0);

    /* Path canonicalization alias checks */
    char canon[SSP_PATH];
    assert(ssp_path("/system/vendor/etc/sensors/sns_reg_config", 41, canon, sizeof canon) > 0);
    assert(strcmp(canon, "/vendor/etc/sensors/sns_reg_config") == 0);
    assert(ssp_path("/persist/sensors/registry", 25, canon, sizeof canon) > 0);
    assert(strcmp(canon, "/mnt/vendor/persist/sensors/registry") == 0);
    assert(ssp_path("../etc/passwd", 13, canon, sizeof canon) < 0);

    free(buf);
}

static void test_ssc_and_qrtr(void)
{
    uint8_t suidReq[64];
    uint32_t n = ssc_build_suid_req(suidReq, sizeof suidReq, "hall", 1, 1);
    assert(n > 0);
    uint8_t reqPb[256];
    uint32_t pbLen = ssc_build_request(reqPb, sizeof reqPb, &ssc_suid_lookup, SSC_MSG_SUID_REQ,
                                       SSC_DELIVERY_NO_WAKEUP, suidReq, n, -1);
    assert(pbLen > 0);
    uint8_t qmiBuf[320];
    uint32_t qmiLen = ssc_build_qmi_request(qmiBuf, sizeof qmiBuf, 42, reqPb, pbLen, -1);
    assert(qmiLen > QCOM_QMI_HEADER);

    SscQmi m;
    assert(ssc_qmi_parse(qmiBuf, qmiLen, &m) == 0);
    assert(m.type == SSC_QMI_REQUEST && m.transaction == 42 && m.message == SSC_QMI_REQ);

    /* Test QCOM_SERVLOC_SERVICE domain query for tms/servreg */
    static const QcomPdDomain domains[] = {
        {"msm/adsp/sensor_pd", 74u, NULL},
    };
    uint8_t qreq[32];
    const char *svc = "tms/servreg";
    uint32_t slen = (uint32_t)strlen(svc);
    qreq[0] = QCOM_QMI_REQUEST;
    qreq[1] = 7; qreq[2] = 0;
    qreq[3] = QCOM_SERVLOC_GET_DOMAIN_LIST; qreq[4] = 0;
    qreq[5] = (uint8_t)(3 + slen); qreq[6] = 0;
    qreq[7] = 0x01; qreq[8] = (uint8_t)slen; qreq[9] = 0;
    memcpy(qreq + 10, svc, slen);
    uint8_t reply[256];
    uint32_t rlen = qcom_servloc_answer(domains, 1, qreq, 10 + slen, reply, sizeof reply);
    assert(rlen > QCOM_QMI_HEADER);
    assert(reply[0] == QCOM_QMI_RESPONSE && reply[1] == 7);

    /* Test SensorsArena unaligned-safe access */
    uint8_t arena[32];
    sar_zero(arena, sizeof arena);
    sar_put32(arena + 1, 0x11223344u);
    assert(sar_get32(arena + 1) == 0x11223344u);
    sar_put64(arena + 3, 0x0102030405060708ull);
    assert(sar_get64(arena + 3) == 0x0102030405060708ull);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_pack(argv[1]);
    test_ssc_and_qrtr();
    printf("PASS: test_sensors_host\n");
    return 0;
}
