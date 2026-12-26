// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU AppleKeyStore extensions:
// - Per-UID software user keybags (UID >= 500, staging slot 1, handles -uid/-2)
//   for secd Data Protection Keychain & applekeystored user.kb lifecycle
// - Software EC (P-256/P-384) & Kyber/ML-KEM (768/1024) reference keys (selector 43)
//   via live prelinked com.apple.kec.corecrypto
// - Notification arming & SE support queries (selectors 100/102/103/107/150)
// Adapted cleanly from onepluspad-2pro-macos (111362e0, 4c735967, 0d2219df, c017fa07)
// and UniXNU-tb710fu (build-tb710fu-macos27-services.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct IOExternalMethodArguments;

void tb520fu_aks_ext_init(void);
void tb520fu_aks_client_init(void *task, void *security, uint32_t *caps_out, uint32_t *uid_out);
bool tb520fu_aks_external_method(uint32_t selector, struct IOExternalMethodArguments *args,
                                 uint32_t caps, uint32_t uid, int32_t *rc_out);

#ifdef __cplusplus
}
#endif
