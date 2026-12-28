// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only sysctl hw.tb520fu_fairplay_diag reporting SoftwareAES, vmm-hide,
// device-tree misses, FairPlayIOKit user-client calls, AppleKeyStore extension
// counters, and synthetic identity / NVRAM / corecrypto status.
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <libkern/libkern.h>
#include <stdint.h>

struct unixnu_dt_miss {
    uint32_t seq;
    uint32_t reserved;
    uint64_t entry_id;
    uint64_t caller;
    uint64_t time;
    char key[32];
};

extern struct unixnu_dt_miss unixnu_dt_misses[64];
extern uint32_t unixnu_dt_miss_seq;

extern uint32_t unixnu_uc_seq;
extern uint32_t unixnu_uc_other_selectors;
extern uint32_t unixnu_uc_sel_calls[64];
extern uint32_t unixnu_uc_sel_failures[64];
extern int32_t unixnu_uc_sel_last_failure[64];

extern volatile uint32_t native_vmm_hide_hits;
extern const char *native_vmm_hide_effective_list(void);

extern volatile uint32_t native_aes_kat_status;
extern volatile uint32_t native_aes_registered;
extern volatile uint32_t native_aes_interface_status;
extern volatile uint32_t native_aes_completed;
extern volatile uint32_t native_aes_unsupported_key;
extern volatile uint32_t native_aes_last_unsupported_selector;
extern volatile uint32_t native_aes_last_unsupported_bits;
extern volatile uint32_t native_aes_nonce_key_uses;
extern volatile uint32_t native_aes_fairplay_key_uses;
extern volatile uint32_t native_aes_fairplay_89c_uses;
extern volatile uint32_t native_aes_fairplay_89d_uses;
extern volatile uint32_t native_aes_key_queries;
extern volatile uint32_t native_aes_refused_queries;
extern volatile uint32_t native_aes_last_refused_query;

extern volatile uint32_t tb520fu_aks_opens;
extern volatile uint32_t tb520fu_aks_refused;
extern volatile uint32_t tb520fu_aks_calls;
extern volatile uint32_t tb520fu_aks_last_sel;
extern volatile int32_t tb520fu_aks_last_rc;
extern volatile uint32_t tb520fu_aks_unsup_calls;
extern volatile uint32_t tb520fu_aks_last_unsup_sel;
extern volatile uint32_t tb520fu_aks_userbag_ops;
extern volatile uint32_t tb520fu_aks_refkey_ok;
extern volatile uint32_t tb520fu_aks_refkey_err;
extern volatile uint32_t tb520fu_aks_corecrypto_bound;

extern volatile uint32_t tb520fu_id_ready;
extern volatile uint32_t tb520fu_id_nvram_chrp_ok;
extern volatile uint32_t tb520fu_id_nvram_live_ok;
extern volatile uint32_t tb520fu_id_fallback_hits;
extern char tb520fu_id_serial[11];
extern char tb520fu_id_mlb[18];

static int
sysctl_tb520fu_fairplay_diag(__unused struct sysctl_oid *oidp,
    __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
    char buf[1536];
    int n = snprintf(buf, sizeof(buf),
        "id_ready=%u serial=%s mlb=%s nvram_chrp=%u nvram_live=%u dt_fb=%u\n"
        "aes kat=%u reg=%u iface=%u done=%u 0x899=%u 0x89c=%u 0x89d=%u 0x8a4=%u "
        "unsup=%u last_unsup=0x%x/%ub q=%u refq=%u last_refq=0x%x\n"
        "vmm_hide hits=%u list=%s\n"
        "aks opens=%u ref=%u calls=%u last=%u/0x%x unsup=%u last_unsup=%u "
        "userbag=%u refkey_ok=%u refkey_err=%u cc=%u\n"
        "fp_uc seq=%u other=%u",
        tb520fu_id_ready, tb520fu_id_serial, tb520fu_id_mlb,
        tb520fu_id_nvram_chrp_ok, tb520fu_id_nvram_live_ok, tb520fu_id_fallback_hits,
        native_aes_kat_status, native_aes_registered, native_aes_interface_status,
        native_aes_completed, native_aes_fairplay_key_uses, native_aes_fairplay_89c_uses,
        native_aes_fairplay_89d_uses, native_aes_nonce_key_uses,
        native_aes_unsupported_key, native_aes_last_unsupported_selector,
        native_aes_last_unsupported_bits, native_aes_key_queries,
        native_aes_refused_queries, native_aes_last_refused_query,
        native_vmm_hide_hits, native_vmm_hide_effective_list(),
        tb520fu_aks_opens, tb520fu_aks_refused, tb520fu_aks_calls,
        tb520fu_aks_last_sel, (uint32_t)tb520fu_aks_last_rc,
        tb520fu_aks_unsup_calls, tb520fu_aks_last_unsup_sel,
        tb520fu_aks_userbag_ops, tb520fu_aks_refkey_ok, tb520fu_aks_refkey_err,
        tb520fu_aks_corecrypto_bound,
        unixnu_uc_seq, unixnu_uc_other_selectors);
    if (n < 0) n = 0;
    size_t used = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1u;

    for (unsigned s = 0; s < 64u && used + 32u < sizeof(buf); ++s) {
        uint32_t calls = unixnu_uc_sel_calls[s];
        uint32_t fails = unixnu_uc_sel_failures[s];
        if (calls != 0u) {
            int added = snprintf(buf + used, sizeof(buf) - used,
                " s%u=%u/%u(0x%x)", s, calls, fails, (uint32_t)unixnu_uc_sel_last_failure[s]);
            if (added > 0) {
                used += (size_t)added < sizeof(buf) - used ? (size_t)added : sizeof(buf) - used - 1u;
            }
        }
    }

    uint32_t mseq = unixnu_dt_miss_seq;
    if (used + 32u < sizeof(buf)) {
        int added = snprintf(buf + used, sizeof(buf) - used, "\ndt_miss seq=%u", mseq);
        if (added > 0) {
            used += (size_t)added < sizeof(buf) - used ? (size_t)added : sizeof(buf) - used - 1u;
        }
    }
    uint32_t count = mseq < 12u ? mseq : 12u;
    for (uint32_t i = 0; i < count && used + 48u < sizeof(buf); ++i) {
        uint32_t idx = (mseq - 1u - i) & 63u;
        if (unixnu_dt_misses[idx].seq != 0u) {
            int added = snprintf(buf + used, sizeof(buf) - used, " [%s@0x%llx]",
                unixnu_dt_misses[idx].key, (unsigned long long)unixnu_dt_misses[idx].caller);
            if (added > 0) {
                used += (size_t)added < sizeof(buf) - used ? (size_t)added : sizeof(buf) - used - 1u;
            }
        }
    }

    return SYSCTL_OUT(req, buf, used + 1u);
}

SYSCTL_PROC(_hw, OID_AUTO, tb520fu_fairplay_diag,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY,
    0, 0, sysctl_tb520fu_fairplay_diag, "A",
    "TB520FU FairPlay / SoftwareAES / vmm-hide / AppleKeyStore diagnostics");

void
tb520fu_fairplay_diag_register(void)
{
    /* SYSCTL_PROC auto-registers in __DATA_CONST,__sysctl_set; keep symbol for link retention. */
}
