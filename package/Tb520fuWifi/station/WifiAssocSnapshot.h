// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiAssocSnapshot.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SM8750_WIFI_ASSOC_SNAPSHOT_VERSION 4u
#define SM8750_WIFI_ASSOC_SSID_MAX 32u

enum {
  SM8750_WIFI_AUTH_OPEN = 1,
  SM8750_WIFI_AUTH_WPA2_PSK = 2,
  SM8750_WIFI_AUTH_WPA2_PSK_SHA256 = 3,
  SM8750_WIFI_AUTH_WPA3_SAE = 4,
  SM8750_WIFI_AUTH_WPA2_ENTERPRISE = 5,
  SM8750_WIFI_AUTH_WPA2_ENTERPRISE_SHA256 = 6,
};

static inline int sm8750_wifi_auth_type_is_enterprise(uint8_t auth_type)
{
  return auth_type == SM8750_WIFI_AUTH_WPA2_ENTERPRISE || auth_type == SM8750_WIFI_AUTH_WPA2_ENTERPRISE_SHA256;
}

struct sm8750_wifi_assoc_snapshot {
  uint32_t version;
  uint8_t power;
  uint8_t associated;
  uint8_t authorized;
  uint8_t state;       // Apple80211 STATE: 0 INIT, 3 ASSOC, 4 RUN
  uint8_t ssid_length;
  uint8_t ssid[SM8750_WIFI_ASSOC_SSID_MAX];
  uint8_t bssid[6];
  uint16_t channel;
  uint32_t frequency_mhz;
  int32_t rssi_dbm;
  int32_t noise_dbm;
  uint32_t rate_mbps;
  uint8_t auth_type;  // SM8750_WIFI_AUTH_*
  uint8_t cipher;     // 0=open, 4=CCMP-128
  uint8_t op_mode;    // 1=station
  uint8_t reserved;
  uint32_t associate_result;
  uint32_t user_stop;  // public link hidden during user stop/replacement; local leave is voluntary
  uint32_t join_generation;  // accepted SET20 serial, zero for kernel-only diagnostic joins
  uint32_t link_generation;  // level-8 802.1X link generation (atomic with associated/bssid for enterprise)
  uint8_t phy_kind;          // WifiHtVht.h PhyKind: 0=legacy, 1=HT, 2=VHT, 3=HE
  uint8_t bandwidth_mhz;     // 20, 40, 80, 160
  uint8_t ht40_above;        // 1 when 40 MHz secondary channel is above primary
  uint8_t nss;               // negotiated spatial streams
  uint8_t mcs;               // negotiated max MCS index
  uint8_t reserved_phy;
  uint16_t guard_interval_ns;  // 400, 800, 1600, 3200
};

int sm8750_wifi_assoc_snapshot(struct sm8750_wifi_assoc_snapshot *out);

int sm8750_wifi_assoc_radio_usable(void);

enum { SM8750_WIFI_USER_OFF = 0, SM8750_WIFI_USER_ON = 1, SM8750_WIFI_USER_LEAVE = 2 };
int sm8750_wifi_user_control(uint32_t operation);

int sm8750_wifi_country(char *alpha2, uint32_t *generation);
int sm8750_wifi_set_country(const char *alpha2);

#define SM8750_WIFI_REG_CHANNELS_VERSION 1u
#define SM8750_WIFI_REG_CHANNELS_MAX 48u
enum {
  SM8750_WIFI_REG_CHAN_INDOOR = 1u << 0,
  SM8750_WIFI_REG_CHAN_RADAR = 1u << 1,
  SM8750_WIFI_REG_CHAN_PASSIVE = 1u << 2,
};

struct sm8750_wifi_reg_channel {
  uint16_t frequency;
  uint8_t flags;       // SM8750_WIFI_REG_CHAN_*
  uint8_t max_bw_mhz;  // 20, 40, or 80
};

struct sm8750_wifi_reg_channels {
  uint32_t version;
  uint32_t generation;
  uint32_t count;
  struct sm8750_wifi_reg_channel channels[SM8750_WIFI_REG_CHANNELS_MAX];
};

int sm8750_wifi_reg_channels(struct sm8750_wifi_reg_channels *out);

int sm8750_wifi_scan(const uint8_t (*names)[32], const uint8_t *lengths, uint32_t count, uint32_t *serial);
uint32_t sm8750_wifi_scan_done(int *result, uint32_t *published);

void sm8750_wifi_enterprise_observe(uint32_t link_generation, uint64_t owner_id);
int sm8750_wifi_enterprise_set_pmk(uint32_t link_generation, uint64_t owner_id,
                                   const uint8_t *pmk, uint32_t pmk_len);

#ifdef __cplusplus
}
#endif
