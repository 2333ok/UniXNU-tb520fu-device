// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Strictly read-only SM8650 UFS 4.0 LUN 0 ESP driver for Lenovo TB520FU (lapis).
// Uses real-hardware-verified HA2437CC B-140..B-143 protocol:
//   - Exclusive ownership check before UniXNURamDiskDxe / UsbMassStorageDxe
//   - Strict GCC clock check + stability re-read (including AHB HWCG 0x80000003)
//   - Live UTRLRSR=1 quiesce before SMMU CB70 Stage-1 attach
//   - 4-page dual-root L0/L1/L2/L3 SMMU table mapping 18 DMA pages (64 KiB bounce)
//   - Handles both pre-detach unique SID 0x60 and post-ArmSmmuDetach VALID=0 slot
//   - W-LUN 0xD0 START STOP UNIT (PC=1, no data) wake from ABL PowerDown 0x33 -> 0x11
//   - Multi-block READ(10) up to 16 sectors (64 KiB) per single-PRDT SCSI command
//   - Zero SCSI WRITE opcodes; QHEE-safe teardown (never writes CBAR.TYPE=0)
//   - Graceful stock-Android fallback when macos_esp is not yet partitioned
//
#include <Uefi.h>
#include <Guid/Gpt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/ResetNotification.h>
#include "LapisUfsStatus.h"

#define LAPIS_SPMI_CORE         0x0C400000ULL
#define LAPIS_SPMI_CNFG         0x0C42D000ULL
#define LAPIS_SPMI_OBSV         0x0C440000ULL
#define LAPIS_SPMI_CHNL         0x0C500000ULL
#define LAPIS_SDAM_PPID         0x071U
#define LAPIS_SDAM_SIZE_REG     0x44U
#define LAPIS_SDAM_MIN_BLOCKS   2U
#define LAPIS_SDAM_REASON_REG   0x48U  /* live.dts restart@48, bits <1 7> */
#define LAPIS_REASON_RECOVERY   1U     /* mode-recovery = 0x01 */
#define LAPIS_REASON_BOOTLOADER 2U     /* mode-bootloader = 0x02 */
#define LAPIS_SDAM_OFFSET       0x50U
#define LAPIS_SDAM_ANDROID_V    0x01U
#define LAPIS_SDAM_ANDROID_I    0xFEU
#define LAPIS_PSCI_SYSTEM_RESET2 0xC4000012ULL
#define LAPIS_PSCI_SYSTEM_RESET  0x84000009ULL
#define LAPIS_PSCI_EDL_TYPE0     0x80000000ULL
#define LAPIS_PSCI_EDL_TYPE1     0x80000001ULL
#define LAPIS_PSCI_EDL_COOKIE    1ULL
/* Verified in TB520FU live.dts (qcom,dload-mode = <0x03 0x19000> -> 0x01FC0000+0x19000)
 * and stock uefi_b.img uefiplat.cfg (DloadCookieAddr = 0x01FD9000, DloadCookieValue = 0x10). */
#define LAPIS_TCSR_BOOT_MISC     0x01FD9000ULL
#define LAPIS_DLOAD_MASK         0x31U  /* bit 0 = EDL (9008), bit 4 = fulldump, bit 5 = minidump */
#define LAPIS_DLOAD_EDL          0x01U
#define LAPIS_QCOM_SCM_IO_READ64 0xC2000501ULL
#define LAPIS_QCOM_SCM_IO_WR64   0xC2000502ULL
#define LAPIS_QCOM_SCM_IO_READ32 0x82000501ULL
#define LAPIS_QCOM_SCM_IO_WR32   0x82000502ULL

#define LAPIS_GCC_BASE       0x00177000ULL
#define LAPIS_HCI_BASE       0x01D84000ULL
#define LAPIS_SMMU_BASE      0x15000000ULL
#define LAPIS_SMMU_SIZE      0x00200000U
#define LAPIS_IOVA_BASE      0x40000000U
#define LAPIS_PAGE_SIZE      4096U
#define LAPIS_DATA_PAGES     16U
#define LAPIS_DMA_PAGES      (2U + LAPIS_DATA_PAGES)
#define LAPIS_TOTAL_PAGES    (4U + LAPIS_DMA_PAGES)
#define LAPIS_UFS_FATAL      0x71880U
#define LAPIS_AHB_HWCG_OFF   0x80000003U
#define LAPIS_LAST_LBA       60884991U
#define LAPIS_ESP_SLOT       16U
#define LAPIS_GPT_TABLE_BLKS 4U

STATIC EFI_GUID  mStatusGuid = LAPIS_UFS_STATUS_GUID;
STATIC LAPIS_UFS_STATUS  mStatus;

typedef struct {
  BOOLEAN  Attached;
  UINT32   Slot;
  UINT32   Bank;
  UINT32   Cb;
  UINT32   OrigSmr;
  UINT32   OrigS2cr;
} LAPIS_SMMU_STATE;

STATIC EFI_PHYSICAL_ADDRESS  mPages;
STATIC UINT64                *mTables;
STATIC UINT8                 *mDma;
STATIC LAPIS_SMMU_STATE      mSmmu;
STATIC UINT32                mOrigLo;
STATIC UINT32                mOrigHi;
STATIC BOOLEAN               mQueueOwned;
STATIC BOOLEAN               mPoisoned;
STATIC BOOLEAN               mOnline;
STATIC EFI_EVENT             mExitEvent;
STATIC EFI_HANDLE            mHandle;
STATIC UINT32                mEspFirst;
STATIC UINT32                mEspCount;

STATIC EFI_PARTITION_INFO_PROTOCOL  mPartInfo;
STATIC EFI_BLOCK_IO_MEDIA           mMedia = {
  .MediaId          = 1,
  .RemovableMedia   = FALSE,
  .MediaPresent     = TRUE,
  .LogicalPartition = TRUE,
  .ReadOnly         = TRUE,
  .WriteCaching     = FALSE,
  .BlockSize        = LAPIS_PAGE_SIZE,
  .IoAlign          = 1,
  .LastBlock        = 0
};

#pragma pack(push, 1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  HARDDRIVE_DEVICE_PATH       Hd;
  EFI_DEVICE_PATH_PROTOCOL    End;
} LAPIS_ESP_PATH;
#pragma pack(pop)

STATIC LAPIS_ESP_PATH  mPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0xf1a1e423, 0x3b78, 0x42d3, { 0xb7, 0x8b, 0x44, 0xe3, 0xc9, 0x1a, 0x36, 0xae } }
  },
  {
    { MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, { (UINT8)sizeof (HARDDRIVE_DEVICE_PATH), 0 } },
    LAPIS_ESP_SLOT + 1,
    0,
    0,
    { 0 },
    2,
    2
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { 4, 0 } }
};

STATIC
VOID
SetStage (
  IN CONST CHAR8  *Name
  )
{
  UINTN  i;

  for (i = 0; i + 1 < sizeof (mStatus.Stage) && Name[i] != '\0'; i++) {
    mStatus.Stage[i] = Name[i];
  }

  mStatus.Stage[i] = '\0';
}

STATIC
UINT32
Crc32Buf (
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINT32  c = 0xFFFFFFFFU;

  while (Len--) {
    c ^= *Data++;
    for (UINTN b = 0; b < 8; b++) {
      c = (c >> 1) ^ (0xEDB88320U & (UINT32)-(INT32)(c & 1U));
    }
  }

  return ~c;
}

STATIC
UINT32
Le32 (
  IN CONST UINT8  *p
  )
{
  return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}

STATIC
UINT64
Le64 (
  IN CONST UINT8  *p
  )
{
  return (UINT64)Le32 (p) | ((UINT64)Le32 (p + 4) << 32);
}

STATIC
UINT32
Be32 (
  IN CONST UINT8  *p
  )
{
  return ((UINT32)p[0] << 24) | ((UINT32)p[1] << 16) | ((UINT32)p[2] << 8) | (UINT32)p[3];
}

STATIC
VOID
PutBe32 (
  OUT UINT8   *p,
  IN  UINT32  v
  )
{
  p[0] = (UINT8)(v >> 24);
  p[1] = (UINT8)(v >> 16);
  p[2] = (UINT8)(v >> 8);
  p[3] = (UINT8)v;
}

STATIC
VOID
PutBe16 (
  OUT UINT8   *p,
  IN  UINT16  v
  )
{
  p[0] = (UINT8)(v >> 8);
  p[1] = (UINT8)v;
}

STATIC
UINT32
GccR (
  IN UINT32  Off
  )
{
  UINT32  v = MmioRead32 (LAPIS_GCC_BASE + Off);

  MemoryFence ();
  return v;
}

STATIC
UINT32
HciR (
  IN UINT32  Off
  )
{
  UINT32  v = MmioRead32 (LAPIS_HCI_BASE + Off);

  MemoryFence ();
  return v;
}

STATIC
VOID
HciW (
  IN UINT32  Off,
  IN UINT32  Val
  )
{
  MmioWrite32 (LAPIS_HCI_BASE + Off, Val);
  MemoryFence ();
}

STATIC
UINT32
SmmuR (
  IN UINT32  Off
  )
{
  UINT32  v = MmioRead32 (LAPIS_SMMU_BASE + Off);

  MemoryFence ();
  return v;
}

STATIC
VOID
SmmuW (
  IN UINT32  Off,
  IN UINT32  Val
  )
{
  MmioWrite32 (LAPIS_SMMU_BASE + Off, Val);
  MemoryFence ();
}

STATIC
BOOLEAN
ClocksOk (
  VOID
  )
{
  UINT32  g = GccR (0x04);
  UINT32  a = GccR (0x18);
  UINT32  h = GccR (0x24);
  UINT32  r = GccR (0xE4);

  if ((g == MAX_UINT32) || (a == MAX_UINT32) || (h == MAX_UINT32) || (r == MAX_UINT32)) {
    return FALSE;
  }

  if ((g >> 31) == 0) {
    return FALSE;
  }

  if (((a & 1U) == 0) || ((a >> 31) != 0)) {
    return FALSE;
  }

  if (((r & 1U) == 0) || ((r >> 31) != 0)) {
    return FALSE;
  }

  if ((h != LAPIS_AHB_HWCG_OFF) && (((h & 1U) == 0) || ((h >> 31) != 0))) {
    return FALSE;
  }

  return (GccR (0x04) == g) && (GccR (0x18) == a) && (GccR (0x24) == h) && (GccR (0xE4) == r);
}

STATIC
BOOLEAN
WaitHci (
  IN UINT32  Off,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINT32  Steps,
  IN UINT32  StepUs
  )
{
  for (UINT32 i = 0; i < Steps; i++) {
    if ((HciR (Off) & Mask) == Want) {
      return TRUE;
    }

    gBS->Stall (StepUs);
  }

  return (HciR (Off) & Mask) == Want;
}

STATIC
BOOLEAN
SmmuAttach (
  VOID
  )
{
  UINT32  cr0, id0, id1, id2, count, banks, pages, bank, slot, matches;
  UINT32  matchSmr = 0, matchS2cr = 0;
  UINT32  cb, lim;
  UINT64  tablesPa = mPages;
  UINT64  dmaPa    = mPages + 4ULL * LAPIS_PAGE_SIZE;

  mSmmu.Attached = FALSE;
  if ((tablesPa == 0) || ((tablesPa & 4095U) != 0) ||
      (tablesPa > (1ULL << 36) - LAPIS_TOTAL_PAGES * (UINT64)LAPIS_PAGE_SIZE))
  {
    SetStage ("smmu-buf");
    return FALSE;
  }

  cr0 = SmmuR (0x00);
  id0 = SmmuR (0x20);
  id1 = SmmuR (0x24);
  id2 = SmmuR (0x28);
  if (((cr0 & 0x409U) != 0x400U) || ((id0 & (1U << 27)) == 0) ||
      ((id0 & (1U << 30)) == 0) || ((id2 & (1U << 12)) == 0) || ((id2 & 15U) != 1U))
  {
    SetStage ("smmu-caps");
    return FALSE;
  }

  count = id0 & 255U;
  banks = id1 & 255U;
  pages = 2U << ((id1 >> 28) & 7U);
  if (((id1 >> 31) != 0) || (count == 0) || (count > 128U) ||
      (banks < 2U) || (banks > 128U) || ((pages + banks) * LAPIS_PAGE_SIZE > LAPIS_SMMU_SIZE))
  {
    SetStage ("smmu-geom");
    return FALSE;
  }

  bank    = banks - 1U;
  slot    = MAX_UINT32;
  matches = 0;
  for (UINT32 i = 0; i < count; i++) {
    UINT32  smr = SmmuR (0x800U + 4U * i);
    if ((smr >> 31) == 0) {
      if (slot == MAX_UINT32) {
        slot = i;
      }

      continue;
    }

    UINT32   s2cr    = SmmuR (0xC00U + 4U * i);
    UINT32   mask    = (smr >> 16) & 0x7FFFU;
    BOOLEAN  isTrans = (((s2cr >> 16) & 3U) == 0);
    if ((((smr & 0xFFFFU) ^ 0x60U) & ~mask) == 0) {
      matches++;
      if ((matches > 1U) || (mask != 0) || !isTrans || ((s2cr & 255U) >= banks)) {
        SetStage ("smmu-conflict");
        return FALSE;
      }

      slot      = i;
      matchSmr  = smr;
      matchS2cr = s2cr;
    } else if (isTrans && ((s2cr & 255U) == bank)) {
      SetStage ("smmu-top-busy");
      return FALSE;
    }
  }

  if (slot == MAX_UINT32) {
    SetStage ("smmu-noslot");
    return FALSE;
  }

  if (matches == 1U) {
    UINT32  oldBank = matchS2cr & 255U;
    for (UINT32 i = 0; i < count; i++) {
      if (i == slot) {
        continue;
      }

      UINT32  smr = SmmuR (0x800U + 4U * i);
      if ((smr >> 31) == 0) {
        continue;
      }

      UINT32  s2cr = SmmuR (0xC00U + 4U * i);
      if ((((s2cr >> 16) & 3U) == 0) && ((s2cr & 255U) == oldBank)) {
        SetStage ("smmu-shared");
        return FALSE;
      }
    }
  }

  cb = (pages + bank) * LAPIS_PAGE_SIZE;
  if ((SmmuR (cb) & 1U) != 0) {
    SetStage ("smmu-cb-active");
    return FALSE;
  }

  for (UINT32 b = 0; b < banks; b++) {
    if (b == bank) {
      continue;
    }

    UINT32  ob    = (pages + b) * LAPIS_PAGE_SIZE;
    UINT32  sctlr = SmmuR (ob);
    UINT32  cbar  = SmmuR (0x1000U + 4U * b);
    if (((sctlr & 1U) == 0) || (((cbar >> 16) & 3U) == 0)) {
      continue;
    }

    if (((SmmuR (ob + 0x24U) >> 16) == bank) || ((SmmuR (ob + 0x2CU) >> 16) == bank)) {
      SetStage ("smmu-asid-busy");
      return FALSE;
    }
  }

  // 4-page dual-root L0/L1/L2/L3 table mapping only our 18 DMA pages at 1 GiB.
  ZeroMem (mTables, 4U * LAPIS_PAGE_SIZE);
  mTables[0]       = (tablesPa + LAPIS_PAGE_SIZE) | 3ULL;
  mTables[1]       = (tablesPa + 2U * LAPIS_PAGE_SIZE) | 3ULL;
  mTables[512 + 1] = (tablesPa + 2U * LAPIS_PAGE_SIZE) | 3ULL;
  mTables[1024]    = (tablesPa + 3U * LAPIS_PAGE_SIZE) | 3ULL;
  for (UINT32 i = 0; i < LAPIS_DMA_PAGES; i++) {
    mTables[1536 + i] = (dmaPa + (UINT64)i * LAPIS_PAGE_SIZE) | 0x743ULL | (3ULL << 53);
  }

  WriteBackInvalidateDataCacheRange (mTables, 4U * LAPIS_PAGE_SIZE);
  MemoryFence ();

  mSmmu.Slot     = slot;
  mSmmu.Bank     = bank;
  mSmmu.Cb       = cb;
  mSmmu.OrigSmr  = matches ? matchSmr : 0U;
  mSmmu.OrigS2cr = matches ? matchS2cr : SmmuR (0xC00U + 4U * slot);
  mStatus.SmmuSlot = slot;
  mStatus.SmmuBank = bank;

  SmmuW (cb, 0U);
  SmmuW (0x1800U + 4U * bank, 1U);
  SmmuW (0x1000U + 4U * bank, 1U << 16);
  if ((SmmuR (0x1800U + 4U * bank) != 1U) || (SmmuR (0x1000U + 4U * bank) != (1U << 16))) {
    SetStage ("smmu-cbar-rb");
    return FALSE;
  }

  SmmuW (cb + 0x10U, ((id2 >> 4) & 7U) | (7U << 15));
  SmmuW (cb + 0x20U, (UINT32)tablesPa);
  SmmuW (cb + 0x24U, (UINT32)(tablesPa >> 32) | (bank << 16));
  SmmuW (cb + 0x28U, 0U);
  SmmuW (cb + 0x2CU, bank << 16);
  SmmuW (cb + 0x30U, 28U | (1U << 8) | (1U << 10) | (3U << 12) | (1U << 23));
  SmmuW (cb + 0x34U, 0U);
  SmmuW (cb + 0x38U, 0x0444FFU);
  SmmuW (cb + 0x3CU, 0U);
  SmmuW (cb + 0x58U, SmmuR (cb + 0x58U));
  SmmuW (cb + 0x618U, MAX_UINT32);
  SmmuW (cb + 0x7F0U, MAX_UINT32);
  lim = 100000U;
  while (((SmmuR (cb + 0x7F4U) & 1U) != 0) && (--lim != 0)) {
  }

  if (lim == 0) {
    SetStage ("smmu-tlb");
    return FALSE;
  }

  SmmuW (cb, 0x67U);
  if (SmmuR (cb) != 0x67U) {
    SetStage ("smmu-sctlr-rb");
    return FALSE;
  }

  SmmuW (0xC00U + 4U * slot, bank);
  if (SmmuR (0xC00U + 4U * slot) != bank) {
    SetStage ("smmu-s2cr-rb");
    return FALSE;
  }

  if (mSmmu.OrigSmr == 0U) {
    SmmuW (0x800U + 4U * slot, 0x80000060U);
  }

  if (SmmuR (0x800U + 4U * slot) != 0x80000060U) {
    SetStage ("smmu-smr-rb");
    return FALSE;
  }

  mSmmu.Attached = TRUE;
  return TRUE;
}

STATIC
BOOLEAN
SmmuDetach (
  VOID
  )
{
  UINT32  lim;

  if (!mSmmu.Attached) {
    return TRUE;
  }

  mStatus.Fsr  = SmmuR (mSmmu.Cb + 0x58U);
  mStatus.Gfsr = SmmuR (0x48U);
  if (mSmmu.OrigSmr == 0U) {
    SmmuW (0x800U + 4U * mSmmu.Slot, 0U);
    if (SmmuR (0x800U + 4U * mSmmu.Slot) != 0U) {
      return FALSE;
    }
  }

  SmmuW (0xC00U + 4U * mSmmu.Slot, mSmmu.OrigS2cr);
  if (SmmuR (0xC00U + 4U * mSmmu.Slot) != mSmmu.OrigS2cr) {
    return FALSE;
  }

  SmmuW (mSmmu.Cb, 0U);
  if (SmmuR (mSmmu.Cb) != 0U) {
    return FALSE;
  }

  SmmuW (mSmmu.Cb + 0x618U, MAX_UINT32);
  SmmuW (mSmmu.Cb + 0x7F0U, MAX_UINT32);
  lim = 100000U;
  while (((SmmuR (mSmmu.Cb + 0x7F4U) & 1U) != 0) && (--lim != 0)) {
  }

  if (lim == 0) {
    return FALSE;
  }

  // QHEE/Gunyah traps CBAR.TYPE=0; leave VA64 Stage-1 bypass (CBAR=0x10000, CBA2R=1)
  // with CB.SCTLR=0 for ShengUfs handoff.
  mSmmu.Attached = FALSE;
  return TRUE;
}

STATIC
BOOLEAN
StopHardware (
  VOID
  )
{
  BOOLEAN  ok = TRUE;

  mOnline = FALSE;
  if (mQueueOwned) {
    if (mPoisoned || !ClocksOk () || (HciR (0x58) != 0) || (HciR (0x78) != 0)) {
      ok = FALSE;
    } else {
      HciW (0x60, 0U);
      if (!WaitHci (0x60, 1U, 0U, 1000U, 100U)) {
        ok = FALSE;
      } else {
        HciW (0x50, mOrigLo);
        HciW (0x54, mOrigHi);
        if ((HciR (0x50) != mOrigLo) || (HciR (0x54) != mOrigHi)) {
          ok = FALSE;
        } else {
          mQueueOwned = FALSE;
        }
      }
    }
  }

  if (ok && !SmmuDetach ()) {
    ok = FALSE;
  }

  mStatus.TeardownOk = ok ? 1U : 0U;
  return ok;
}

STATIC
BOOLEAN
SubmitDma (
  IN UINT32  DataBytes
  )
{
  UINTN  span = 2U * LAPIS_PAGE_SIZE + ((DataBytes + LAPIS_PAGE_SIZE - 1U) & ~(LAPIS_PAGE_SIZE - 1U));

  if (mPoisoned || (HciR (0x58) != 0) || (HciR (0x78) != 0)) {
    return FALSE;
  }

  WriteBackInvalidateDataCacheRange (mDma, span);
  MemoryFence ();
  mPoisoned = TRUE;
  HciW (0x58, 1U);
  for (UINT32 i = 0; i < 10000U; i++) {
    UINT32  db = HciR (0x58);
    if ((db & ~1U) != 0) {
      return FALSE;
    }

    if (db == 0U) {
      InvalidateDataCacheRange (mDma, span);
      MemoryFence ();
      UINT32  *t = (UINT32 *)mDma;
      if (((HciR (0x20) & LAPIS_UFS_FATAL) != 0) || ((t[2] & 0xFFU) != 0)) {
        return FALSE;
      }

      mPoisoned = FALSE;
      return TRUE;
    }

    gBS->Stall (100);
  }

  return FALSE;
}

STATIC
BOOLEAN
UfsNop (
  VOID
  )
{
  UINT32  *t      = (UINT32 *)mDma;
  UINT8   *ucd    = mDma + LAPIS_PAGE_SIZE;
  UINT64  ucdIova = (UINT64)LAPIS_IOVA_BASE + LAPIS_PAGE_SIZE;

  ZeroMem (mDma, 2U * LAPIS_PAGE_SIZE);
  t[0] = (1U << 28) | (1U << 24);
  t[2] = 0x0FU;
  t[4] = (UINT32)ucdIova;
  t[5] = (UINT32)(ucdIova >> 32);
  t[6] = (32U << 16) | 8U;
  if (!SubmitDma (0U)) {
    return FALSE;
  }

  CONST UINT8  *r = ucd + 128U;
  return ((r[0] & 0x3FU) == 0x20U) && (r[3] == 0U) && (r[6] == 0U) && (r[10] == 0U) && (r[11] == 0U);
}

STATIC
BOOLEAN
UfsReadPowerMode (
  OUT UINT32  *Mode
  )
{
  UINT32  *t      = (UINT32 *)mDma;
  UINT8   *ucd    = mDma + LAPIS_PAGE_SIZE;
  UINT64  ucdIova = (UINT64)LAPIS_IOVA_BASE + LAPIS_PAGE_SIZE;

  ZeroMem (mDma, 2U * LAPIS_PAGE_SIZE);
  t[0]    = (1U << 28) | (1U << 24);
  t[2]    = 0x0FU;
  t[4]    = (UINT32)ucdIova;
  t[5]    = (UINT32)(ucdIova >> 32);
  t[6]    = (32U << 16) | 8U;
  ucd[0]  = 0x16U;
  ucd[5]  = 1U;
  ucd[12] = 3U;
  ucd[13] = 2U;
  if (!SubmitDma (0U)) {
    return FALSE;
  }

  CONST UINT8  *r = ucd + 128U;
  if (((r[0] & 0x3FU) != 0x36U) || (r[3] != 0U) || (r[6] != 0U) || (r[12] != 3U) || (r[13] != 2U)) {
    return FALSE;
  }

  *Mode = r[23];
  return TRUE;
}

STATIC
BOOLEAN
UfsWakeActive (
  VOID
  )
{
  UINT32  mode = MAX_UINT32;

  if (!UfsReadPowerMode (&mode)) {
    return FALSE;
  }

  mStatus.PwrBefore = mode;
  if ((mode == 0x11U) || (mode == 0U)) {
    mStatus.PwrAfter = mode;
    return TRUE;
  }

  if ((mode != 0x22U) && (mode != 0x33U)) {
    return FALSE;
  }

  for (UINT32 attempt = 0; attempt < 3U; attempt++) {
    UINT32  *t      = (UINT32 *)mDma;
    UINT8   *ucd    = mDma + LAPIS_PAGE_SIZE;
    UINT64  ucdIova = (UINT64)LAPIS_IOVA_BASE + LAPIS_PAGE_SIZE;
    ZeroMem (mDma, 2U * LAPIS_PAGE_SIZE);
    t[0]    = (1U << 28) | (1U << 24);
    t[2]    = 0x0FU;
    t[4]    = (UINT32)ucdIova;
    t[5]    = (UINT32)(ucdIova >> 32);
    t[6]    = (32U << 16) | 16U;
    ucd[0]  = 1U;
    ucd[2]  = 0xD0U;
    ucd[16] = 0x1BU;
    ucd[20] = 0x10U;
    if (!SubmitDma (0U)) {
      return FALSE;
    }

    CONST UINT8  *r = ucd + 128U;
    if (((r[0] & 0x3FU) != 0x21U) || (r[2] != 0xD0U) || (r[3] != 0U) || (r[6] > 1U)) {
      return FALSE;
    }

    if ((r[6] == 0U) && (r[7] == 0U)) {
      if (!UfsReadPowerMode (&mode)) {
        return FALSE;
      }

      mStatus.PwrAfter = mode;
      return (mode == 0x11U) || (mode == 0U);
    }

    if (r[7] == 2U) {
      UINT32  seg  = ((UINT32)r[10] << 8) | r[11];
      UINT32  slen = ((UINT32)r[32] << 8) | r[33];
      if ((slen >= 14U) && (slen <= 30U) && (seg == slen + 2U) && ((r[34] & 0x7EU) == 0x70U)) {
        UINT8  sk = r[36] & 15U;
        if ((sk == 6U) || ((sk == 2U) && (r[46] == 4U) && (r[47] == 1U))) {
          gBS->Stall (10000);
          continue;
        }
      }
    }

    return FALSE;
  }

  return FALSE;
}

// Pure read-only SCSI transfer: Capacity==TRUE -> READ CAPACITY(10) (8 B),
// Capacity==FALSE -> READ(10) of 1..16 blocks (up to 64 KiB) in one PRDT entry.
STATIC
BOOLEAN
ScsiReadOnce (
  IN  BOOLEAN  Capacity,
  IN  UINT32   Lba,
  IN  UINT16   Blocks,
  OUT BOOLEAN  *Retryable
  )
{
  UINT32  *t       = (UINT32 *)mDma;
  UINT8   *ucd     = mDma + LAPIS_PAGE_SIZE;
  UINT32  *c       = (UINT32 *)ucd;
  UINT64  ucdIova  = (UINT64)LAPIS_IOVA_BASE + LAPIS_PAGE_SIZE;
  UINT64  dataIova = (UINT64)LAPIS_IOVA_BASE + 2U * LAPIS_PAGE_SIZE;
  UINT32  bytes    = Capacity ? 8U : ((UINT32)Blocks * LAPIS_PAGE_SIZE);

  *Retryable = FALSE;
  if (!Capacity && ((Blocks == 0U) || (Blocks > LAPIS_DATA_PAGES) ||
                    (Lba > LAPIS_LAST_LBA) || ((UINT32)(Blocks - 1U) > LAPIS_LAST_LBA - Lba)))
  {
    return FALSE;
  }

  ZeroMem (mDma, 2U * LAPIS_PAGE_SIZE);
  t[0]  = 0x15000000U;
  t[2]  = 0x0FU;
  t[4]  = (UINT32)ucdIova;
  t[5]  = (UINT32)(ucdIova >> 32);
  t[6]  = (32U << 16) | 16U;
  t[7]  = (64U << 16) | 1U;
  c[64] = (UINT32)dataIova;
  c[65] = (UINT32)(dataIova >> 32);
  c[67] = bytes - 1U;
  ucd[0] = 1U;
  ucd[1] = 0x40U;
  ucd[2] = 0U;
  PutBe32 (ucd + 12U, bytes);
  if (Capacity) {
    ucd[16] = 0x25U;
  } else {
    ucd[16] = 0x28U;
    PutBe32 (ucd + 18U, Lba);
    PutBe16 (ucd + 23U, Blocks);
  }

  if (!SubmitDma (bytes)) {
    return FALSE;
  }

  CONST UINT8  *r = ucd + 128U;
  if (((r[0] & 0x3FU) != 0x21U) || (r[2] != 0U) || (r[3] != 0U) || (r[6] > 1U)) {
    return FALSE;
  }

  if (r[7] == 2U) {
    UINT32  seg  = ((UINT32)r[10] << 8) | r[11];
    UINT32  slen = ((UINT32)r[32] << 8) | r[33];
    if ((slen >= 14U) && (slen <= 30U) && (seg == slen + 2U) && ((r[34] & 0x7EU) == 0x70U)) {
      UINT8  sk = r[36] & 15U;
      if ((sk == 6U) || ((sk == 2U) && (r[46] == 4U) && (r[47] == 1U))) {
        *Retryable = TRUE;
      }
    }

    return FALSE;
  }

  if ((r[6] != 0U) || (r[7] != 0U) || ((r[1] & 0x40U) != 0U) || (Be32 (r + 12U) != 0U)) {
    return FALSE;
  }

  return TRUE;
}

STATIC
BOOLEAN
ScsiRead (
  IN  BOOLEAN  Capacity,
  IN  UINT32   Lba,
  IN  UINT16   Blocks,
  OUT VOID     *Dst
  )
{
  UINT32  bytes = Capacity ? 8U : ((UINT32)Blocks * LAPIS_PAGE_SIZE);

  for (UINT32 attempt = 0; attempt < 3U; attempt++) {
    BOOLEAN  retryable = FALSE;
    if (ScsiReadOnce (Capacity, Lba, Blocks, &retryable)) {
      CopyMem (Dst, mDma + 2U * LAPIS_PAGE_SIZE, bytes);
      return TRUE;
    }

    if (!retryable) {
      return FALSE;
    }

    gBS->Stall (10000);
  }

  return FALSE;
}

STATIC
BOOLEAN
CheckGptHeader (
  IN  CONST UINT8  *p,
  IN  UINT64       ExpectedMy,
  IN  UINT64       ExpectedAlt,
  OUT UINT32       *ArrCrcOut,
  OUT UINT64       *FirstUsable,
  OUT UINT64       *LastUsable,
  OUT UINT64       *EntryLba,
  OUT UINT32       *Entries,
  OUT UINT32       *EntrySize
  )
{
  UINT8   copy[92];
  UINT32  savedCrc;

  if ((CompareMem (p, "EFI PART", 8) != 0) || (Le32 (p + 8) != 0x10000U) ||
      (Le32 (p + 12) != 92U) || (Le32 (p + 20) != 0U))
  {
    return FALSE;
  }

  savedCrc = Le32 (p + 16);
  CopyMem (copy, p, 92);
  ZeroMem (copy + 16, 4);
  if (Crc32Buf (copy, 92) != savedCrc) {
    return FALSE;
  }

  if ((Le64 (p + 24) != ExpectedMy) || (Le64 (p + 32) != ExpectedAlt)) {
    return FALSE;
  }

  *FirstUsable = Le64 (p + 40);
  *LastUsable  = Le64 (p + 48);
  *EntryLba    = Le64 (p + 72);
  *Entries     = Le32 (p + 80);
  *EntrySize   = Le32 (p + 84);
  *ArrCrcOut   = Le32 (p + 88);
  return (*FirstUsable >= 2U) && (*FirstUsable <= *LastUsable) &&
         (*Entries > 0U) && (*Entries <= 256U) &&
         (*EntrySize == 128U);
}

STATIC
BOOLEAN
LabelEquals (
  IN CONST UINT8  *Entry,
  IN CONST CHAR8  *Name
  )
{
  for (UINTN j = 56; j < 128; j += 2) {
    if ((Entry[j] != (UINT8)*Name) || (Entry[j + 1] != 0)) {
      return FALSE;
    }

    if (*Name != '\0') {
      Name++;
    }
  }

  return *Name == '\0';
}

STATIC
BOOLEAN
CheckDualbootEsp (
  IN  CONST UINT8  *Arr,
  IN  UINT32       Entries,
  OUT UINT32       *FirstOut,
  OUT UINT32       *CountOut,
  OUT UINT8        *GptEntryOut
  )
{
  STATIC CONST UINT8  zero[128] = { 0 };
  STATIC CONST UINT8  espGuid[16] = {
    0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
    0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b
  };
  STATIC CONST CHAR8  *CONST names[] = {
    "proinfo", "lenovolock", "lenovocust", "lenovoraw", "ssd", "persist", "misc",
    "keystore", "frp", "super", "vbmeta_system_a", "vbmeta_system_b", "metadata",
    "rawdump", "pstoredump", "userdata", "macos_esp", "macos", "macos_data"
  };

  if (Entries != 128U) {
    return FALSE;
  }

  UINT32  next = 6U, first = 0U, count = 0U;
  for (UINT32 i = 0; i < 128U; i++) {
    CONST UINT8  *e = Arr + i * 128U;
    if (i >= ARRAY_SIZE (names)) {
      if (CompareMem (e, zero, 128) != 0) {
        return FALSE;
      }

      continue;
    }

    UINT32  a = Le32 (e + 32), b = Le32 (e + 40);
    if (i == LAPIS_ESP_SLOT) {
      next = (next + 2047U) & ~2047U;
    }

    if (!LabelEquals (e, names[i]) || (Le32 (e + 36) != 0U) || (Le32 (e + 44) != 0U) ||
        (a != next) || (b < a) || (b > LAPIS_LAST_LBA - 5U) ||
        ((i == 15U) && (a != 5972392U)) ||
        (CompareMem (e, zero, 16) == 0) || (CompareMem (e + 16, zero, 16) == 0) ||
        ((CompareMem (e, espGuid, 16) == 0) != (i == LAPIS_ESP_SLOT)))
    {
      return FALSE;
    }

    for (UINT32 j = 0; j < i; j++) {
      if (CompareMem (e + 16, Arr + j * 128U + 16, 16) == 0) {
        return FALSE;
      }
    }

    next = b + 1U;
    if (i == LAPIS_ESP_SLOT) {
      first = a;
      count = next - a;
      CopyMem (GptEntryOut, e, 128);
    }
  }

  if ((next != LAPIS_LAST_LBA - 4U) || (count < 262144U) || ((count % 2048U) != 0U)) {
    return FALSE;
  }

  UINT8  *bpb = AllocatePool (LAPIS_PAGE_SIZE);
  if (bpb == NULL) {
    return FALSE;
  }

  BOOLEAN  fatOk = FALSE;
  if (ScsiRead (FALSE, first, 1, bpb)) {
    UINT32  reserved = (UINT32)bpb[14] + ((UINT32)bpb[15] << 8);
    UINT32  fat      = Le32 (bpb + 36);
    if ((bpb[510] == 0x55U) && (bpb[511] == 0xAAU) && (bpb[11] == 0U) && (bpb[12] == 16U) &&
        (bpb[13] == 1U) && (reserved != 0U) && (bpb[16] == 2U) && (Le32 (bpb + 17) == 0U) &&
        (bpb[22] == 0U) && (bpb[23] == 0U) && (Le32 (bpb + 32) == count) &&
        (fat != 0U) && (fat <= (count - reserved) / 2U))
    {
      UINT32  clusters = count - reserved - 2U * fat;
      if ((clusters >= 65525U) && (fat >= (clusters + 1025U) / 1024U) &&
          (Le32 (bpb + 44) >= 2U) && (Le32 (bpb + 44) < clusters + 2U))
      {
        fatOk = TRUE;
      }
    }
  }

  FreePool (bpb);
  if (!fatOk) {
    return FALSE;
  }

  *FirstOut = first;
  *CountOut = count;
  return TRUE;
}

STATIC
EFI_STATUS
EFIAPI
LapisBlockReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
LapisBlockRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  if (This->Media->MediaId != MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  if ((BufferSize % LAPIS_PAGE_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }

  UINTN  blocks = BufferSize / LAPIS_PAGE_SIZE;
  if ((Buffer == NULL) || (Lba >= mEspCount) || (blocks > mEspCount - Lba)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!mOnline || !ClocksOk ()) {
    return EFI_DEVICE_ERROR;
  }

  UINT32  cur = mEspFirst + (UINT32)Lba;
  UINT8   *out = (UINT8 *)Buffer;
  while (blocks > 0) {
    UINT16   n   = (blocks > LAPIS_DATA_PAGES) ? (UINT16)LAPIS_DATA_PAGES : (UINT16)blocks;
    EFI_TPL  old = gBS->RaiseTPL (TPL_NOTIFY);
    BOOLEAN  ok  = ScsiRead (FALSE, cur, n, out);
    gBS->RestoreTPL (old);
    if (!ok) {
      return EFI_DEVICE_ERROR;
    }

    cur    += n;
    out    += (UINTN)n * LAPIS_PAGE_SIZE;
    blocks -= n;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
LapisBlockWrite (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  (VOID)This;
  (VOID)MediaId;
  (VOID)Lba;
  (VOID)BufferSize;
  (VOID)Buffer;
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
LapisBlockFlush (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  (VOID)This;
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mMedia,
  LapisBlockReset,
  LapisBlockRead,
  LapisBlockWrite,
  LapisBlockFlush
};

STATIC
BOOLEAN
LapisSpmiWait (
  IN UINTN  ChannelBase
  )
{
  for (UINTN us = 0; us < 1000U; us++) {
    UINT32  St = MmioRead32 (ChannelBase + 0x08U);
    if ((St & 0x01U) != 0U) {
      return ((St & 0x0EU) == 0U);
    }

    gBS->Stall (1);
  }

  return FALSE;
}

STATIC
BOOLEAN
LapisSdamRead8 (
  IN  UINT16  Apid,
  IN  UINT8   Reg,
  OUT UINT8   *Val
  )
{
  UINTN  Ch = (UINTN)(LAPIS_SPMI_OBSV + 0x20ULL * Apid);

  MmioWrite32 (Ch + 0x00U, (1U << 27) | ((UINT32)Reg << 4));
  MemoryFence ();
  if (!LapisSpmiWait (Ch)) {
    return FALSE;
  }

  *Val = (UINT8)MmioRead32 (Ch + 0x18U);
  return TRUE;
}

STATIC
BOOLEAN
LapisSdamWriteVerified8 (
  IN UINT16  Apid,
  IN UINT8   Reg,
  IN UINT8   Val
  )
{
  UINTN  Ch = (UINTN)(LAPIS_SPMI_CHNL + 0x1000ULL * Apid);
  UINT8  Rb = (UINT8)~Val;

  MmioWrite32 (Ch + 0x10U, (UINT32)Val);
  MmioWrite32 (Ch + 0x00U, ((UINT32)Reg << 4));
  MemoryFence ();
  if (!LapisSpmiWait (Ch)) {
    return FALSE;
  }

  return LapisSdamRead8 (Apid, Reg, &Rb) && (Rb == Val);
}

STATIC
BOOLEAN
LapisSdamFindApid (
  OUT UINT16  *ApidOut
  )
{
  UINT32  Ver   = MmioRead32 ((UINTN)LAPIS_SPMI_CORE);
  UINT32  Count = MmioRead32 ((UINTN)(LAPIS_SPMI_CORE + 4U)) & 0x7FFU;

  if (((Ver >> 28) != 7U) || (Count == 0U) || (Count > 1024U)) {
    return FALSE;
  }

  for (UINT32 i = 0; i < Count; i++) {
    UINT32  Entry = MmioRead32 ((UINTN)(LAPIS_SPMI_CORE + 0x2000U + 4U * i));
    if ((Entry == 0U) || (((Entry >> 8) & 0xFFFU) != LAPIS_SDAM_PPID)) {
      continue;
    }

    if ((MmioRead32 ((UINTN)(LAPIS_SPMI_CNFG + 4U * i)) & 0x7U) != 0U) {
      continue;
    }

    UINT8  Sz = 0;
    if (!LapisSdamRead8 ((UINT16)i, LAPIS_SDAM_SIZE_REG, &Sz) || (Sz < LAPIS_SDAM_MIN_BLOCKS)) {
      return FALSE;
    }

    *ApidOut = (UINT16)i;
    return TRUE;
  }

  return FALSE;
}

STATIC
VOID
LapisSdamSetAndroidOneshot (
  VOID
  )
{
  UINT16  Apid = 0;

  if (!LapisSdamFindApid (&Apid)) {
    return;
  }

  // Write complement byte first so a torn write is never decoded as a valid pair.
  if (LapisSdamWriteVerified8 (Apid, (UINT8)(LAPIS_SDAM_OFFSET + 1U), LAPIS_SDAM_ANDROID_I)) {
    (VOID)LapisSdamWriteVerified8 (Apid, LAPIS_SDAM_OFFSET, LAPIS_SDAM_ANDROID_V);
  }
}

STATIC
VOID
LapisSdamClearAndroidOneshot (
  VOID
  )
{
  UINT16  Apid = 0;

  if (!LapisSdamFindApid (&Apid)) {
    return;
  }

  (VOID)LapisSdamWriteVerified8 (Apid, LAPIS_SDAM_OFFSET, 0U);
  (VOID)LapisSdamWriteVerified8 (Apid, (UINT8)(LAPIS_SDAM_OFFSET + 1U), 0U);
}

STATIC
VOID
LapisSdamSetRestartReason (
  IN UINT8  Reason
  )
{
  UINT16  Apid = 0;
  UINT8   Old  = 0;

  if (!LapisSdamFindApid (&Apid)) {
    return;
  }

  if (!LapisSdamRead8 (Apid, LAPIS_SDAM_REASON_REG, &Old)) {
    return;
  }

  // live.dts restart@48: bits <1 7>; preserve bit 0.
  UINT8  Val = (UINT8)((Old & 0x01U) | (UINT8)(Reason << 1));
  (VOID)LapisSdamWriteVerified8 (Apid, LAPIS_SDAM_REASON_REG, Val);
}

STATIC
INT64
LapisSmc4 (
  IN  UINT64  Fn,
  IN  UINT64  A1,
  IN  UINT64  A2,
  IN  UINT64  A3,
  OUT UINT64  *R1 OPTIONAL
  )
{
  register UINT64  x0 __asm__ ("x0") = Fn;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;
  register UINT64  x4 __asm__ ("x4") = 0ULL;
  register UINT64  x5 __asm__ ("x5") = 0ULL;
  register UINT64  x6 __asm__ ("x6") = 0ULL;
  register UINT64  x7 __asm__ ("x7") = 0ULL;

  __asm__ volatile ("smc #0"
                    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3),
                      "+r" (x4), "+r" (x5), "+r" (x6), "+r" (x7)
                    :
                    : "memory");
  if (R1 != NULL) {
    *R1 = x1;
  }

  return (INT64)x0;
}

STATIC
VOID
LapisSetEdlCookie (
  VOID
  )
{
  UINT64  OldVal  = 0ULL;
  UINT64  ReadFn  = LAPIS_QCOM_SCM_IO_READ64;
  UINT64  WriteFn = LAPIS_QCOM_SCM_IO_WR64;
  INT64   Rc      = LapisSmc4 (ReadFn, 1ULL, LAPIS_TCSR_BOOT_MISC, 0ULL, &OldVal);

  if (Rc != 0) {
    ReadFn  = LAPIS_QCOM_SCM_IO_READ32;
    WriteFn = LAPIS_QCOM_SCM_IO_WR32;
    Rc      = LapisSmc4 (ReadFn, 1ULL, LAPIS_TCSR_BOOT_MISC, 0ULL, &OldVal);
  }

  if (Rc != 0) {
    return;
  }

  // Clear fulldump (0x10) / minidump (0x20) bits and set EDL (0x01) for 9008 mode.
  UINT32  Want = (UINT32)((OldVal & ~(UINT64)LAPIS_DLOAD_MASK) | LAPIS_DLOAD_EDL);
  (VOID)LapisSmc4 (WriteFn, 2ULL, LAPIS_TCSR_BOOT_MISC, (UINT64)Want, NULL);
}

STATIC
VOID
LapisPsciReset2 (
  IN UINT64  ResetType,
  IN UINT64  Cookie
  )
{
  (VOID)LapisSmc4 (LAPIS_PSCI_SYSTEM_RESET2, ResetType, Cookie, 0ULL, NULL);
}

STATIC
BOOLEAN
ResetDataMatches (
  IN UINTN         DataSize,
  IN CONST VOID    *ResetData,
  IN CONST CHAR16  *Tag
  )
{
  UINTN  Need = StrSize (Tag);

  return (ResetData != NULL) && (DataSize >= Need) && (CompareMem (ResetData, Tag, Need) == 0);
}

STATIC
VOID
EFIAPI
LapisResetNotify (
  IN EFI_RESET_TYPE  ResetType,
  IN EFI_STATUS      ResetStatus,
  IN UINTN           DataSize,
  IN VOID            *ResetData OPTIONAL
  )
{
  BOOLEAN  EnterEdl = FALSE;

  (VOID)ResetStatus;

  if (((ResetType == EfiResetCold) || (ResetType == EfiResetWarm)) && (DataSize == 0U)) {
    LapisSdamSetAndroidOneshot ();
  } else if (ResetType == EfiResetPlatformSpecific) {
    if (ResetDataMatches (DataSize, ResetData, L"recovery")) {
      // Android 14 A/B GKI boots boot_b in recovery mode; arm one-shot Android bypass
      // so Stage 0 hands off straight to the recovery kernel instead of re-entering menu.
      LapisSdamSetAndroidOneshot ();
      LapisSdamSetRestartReason (LAPIS_REASON_RECOVERY);
    } else if (ResetDataMatches (DataSize, ResetData, L"fastboot")) {
      LapisSdamClearAndroidOneshot ();
      LapisSdamSetRestartReason (LAPIS_REASON_BOOTLOADER);
    } else if (ResetDataMatches (DataSize, ResetData, L"edl")) {
      LapisSdamClearAndroidOneshot ();
      EnterEdl = TRUE;
    }
  } else if (ResetType == EfiResetShutdown) {
    LapisSdamClearAndroidOneshot ();
  }

  if (mOnline) {
    StopHardware ();
    mStatus.ExitStopped = 1U;
  }

  if (EnterEdl) {
    // Switch TCSR_BOOT_MISC_DETECT (0x01FD9000) from CrashDump (0x10) to EDL (0x01)
    // via QCOM_SCM_IO_WRITE, then issue PSCI SYSTEM_RESET2 warm reset into 9008.
    LapisSetEdlCookie ();
    LapisPsciReset2 (LAPIS_PSCI_EDL_TYPE0, LAPIS_PSCI_EDL_COOKIE);
    LapisPsciReset2 (LAPIS_PSCI_EDL_TYPE1, LAPIS_PSCI_EDL_COOKIE);
    LapisPsciReset2 (0ULL, 0ULL);
    (VOID)LapisSmc4 (LAPIS_PSCI_SYSTEM_RESET, 0ULL, 0ULL, 0ULL, NULL);
  }
}

STATIC
VOID
EFIAPI
LapisExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  if (mOnline) {
    StopHardware ();
    mStatus.ExitStopped = 1U;
  }
}

EFI_STATUS
EFIAPI
LapisUfsDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                            HandleCount = 0;
  EFI_RESET_NOTIFICATION_PROTOCOL  *ResetNotify = NULL;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiResetNotificationProtocolGuid, NULL, (VOID **)&ResetNotify)) &&
      (ResetNotify != NULL))
  {
    (VOID)ResetNotify->RegisterResetNotify (ResetNotify, LapisResetNotify);
  }

  ZeroMem (&mStatus, sizeof (mStatus));
  mStatus.Magic    = LAPIS_UFS_STATUS_MAGIC;
  mStatus.Version  = LAPIS_UFS_STATUS_VERSION;
  mStatus.SmmuSlot = MAX_UINT32;
  mStatus.SmmuBank = MAX_UINT32;
  mStatus.PwrBefore = MAX_UINT32;
  mStatus.PwrAfter  = MAX_UINT32;
  mStatus.Smr0     = SmmuR (0x800U);
  mStatus.S2cr0    = SmmuR (0xC00U);
  mStatus.Cr0      = SmmuR (0x00U);
  SetStage ("excl");

  // Exclusive check: must dispatch before any BlockIo provider (e.g., UniXNURamDiskDxe).
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (!EFI_ERROR (Status)) {
    FreePool (Handles);
    SetStage ("blockio-busy");
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  if (Status != EFI_NOT_FOUND) {
    SetStage ("locate-err");
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  SetStage ("clocks");
  if (!ClocksOk ()) {
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  SetStage ("hci-preflight");
  UINT32  ver = HciR (0x08);
  UINT32  cap = HciR (0x00);
  UINT32  hce = HciR (0x34);
  UINT32  hcs = HciR (0x30);
  UINT32  is  = HciR (0x20);
  UINT32  ie  = HciR (0x24);
  UINT32  db  = HciR (0x58);
  UINT32  tm  = HciR (0x78);
  UINT32  tmr = HciR (0x80);
  if (((ver != 0x400U) && (ver != 0x410U)) || (cap == MAX_UINT32) ||
      ((hce & 1U) == 0U) || ((hcs & 15U) != 15U) || ((is & LAPIS_UFS_FATAL) != 0U) ||
      (ie != 0U) || (db != 0U) || (tm != 0U) || (tmr != 0U) ||
      (((cap & (1U << 30)) != 0U) && ((HciR (0x300) & 1U) != 0U)))
  {
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  SetStage ("alloc");
  mPages = (1ULL << 36) - 1ULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, LAPIS_TOTAL_PAGES, &mPages);
  if (EFI_ERROR (Status)) {
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  mTables = (UINT64 *)(UINTN)mPages;
  mDma    = (UINT8 *)(UINTN)(mPages + 4ULL * LAPIS_PAGE_SIZE);

  mOrigLo = HciR (0x50);
  mOrigHi = HciR (0x54);
  SetStage ("quiesce");
  if ((HciR (0x60) & 1U) != 0U) {
    HciW (0x60, 0U);
    if (!WaitHci (0x60, 1U, 0U, 1000U, 100U) || (HciR (0x58) != 0U) || (HciR (0x78) != 0U)) {
      gBS->FreePages (mPages, LAPIS_TOTAL_PAGES);
      gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
      return EFI_SUCCESS;
    }
  }

  if (!SmmuAttach ()) {
    gBS->FreePages (mPages, LAPIS_TOTAL_PAGES);
    gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
    return EFI_SUCCESS;
  }

  SetStage ("start-queue");
  HciW (0x50, LAPIS_IOVA_BASE);
  HciW (0x54, 0U);
  if ((HciR (0x50) == LAPIS_IOVA_BASE) && (HciR (0x54) == 0U)) {
    HciW (0x20, HciR (0x20));
    HciW (0x60, 1U);
    if (WaitHci (0x60, 1U, 1U, 1000U, 100U) && WaitHci (0x30, 3U, 3U, 1000U, 100U)) {
      mQueueOwned = TRUE;
    }
  }

  UINT8  *sec0  = AllocatePool (LAPIS_PAGE_SIZE);
  UINT8  *sec1  = AllocatePool (LAPIS_PAGE_SIZE);
  UINT8  *sec2  = AllocatePool (LAPIS_PAGE_SIZE);
  UINT8  *arr   = AllocatePool (LAPIS_GPT_TABLE_BLKS * LAPIS_PAGE_SIZE);
  UINT8  *multi = AllocatePool (LAPIS_DATA_PAGES * LAPIS_PAGE_SIZE);
  UINT8  espGpt[128];

  BOOLEAN  publishEsp = FALSE;
  if (mQueueOwned && (sec0 != NULL) && (sec1 != NULL) && (sec2 != NULL) &&
      (arr != NULL) && (multi != NULL))
  {
    SetStage ("nop");
    if (UfsNop ()) {
      SetStage ("wake");
      if (UfsWakeActive ()) {
        UINT8  capBuf[8];
        SetStage ("cap10");
        if (ScsiRead (TRUE, 0, 0, capBuf)) {
          mStatus.LastLba    = Be32 (capBuf);
          mStatus.BlockBytes = Be32 (capBuf + 4);
          if ((mStatus.LastLba == LAPIS_LAST_LBA) && (mStatus.BlockBytes == LAPIS_PAGE_SIZE)) {
            SetStage ("pmbr");
            if (ScsiRead (FALSE, 0, 1, sec0) &&
                (sec0[510] == 0x55U) && (sec0[511] == 0xAAU) &&
                (sec0[450] == 0xEEU) && (Le32 (sec0 + 454) == 1U))
            {
              mStatus.PmbrOk = 1U;
            }

            SetStage ("gpt1");
            UINT32  acrc1 = 0, ent1 = 0, esz1 = 0;
            UINT64  fu1 = 0, lu1 = 0, el1 = 0;
            if (ScsiRead (FALSE, 1, 1, sec1) &&
                CheckGptHeader (sec1, 1, LAPIS_LAST_LBA, &acrc1, &fu1, &lu1, &el1, &ent1, &esz1))
            {
              mStatus.Gpt1Ok       = 1U;
              mStatus.GptEntries   = ent1;
              mStatus.GptEntrySize = esz1;
              mStatus.GptArrCrc    = acrc1;

              UINT32  arrBytes = ent1 * esz1;
              UINT32  arrBlks  = (arrBytes + LAPIS_PAGE_SIZE - 1U) / LAPIS_PAGE_SIZE;
              if ((arrBlks > 0U) && (arrBlks <= LAPIS_GPT_TABLE_BLKS) && (el1 == 2U)) {
                SetStage ("gpt-arr");
                if (ScsiRead (FALSE, 2, (UINT16)arrBlks, arr) &&
                    (Crc32Buf (arr, arrBytes) == acrc1))
                {
                  mStatus.ArrOk = 1U;
                  for (UINT32 i = 0; i < ent1; i++) {
                    CONST UINT8  *e = arr + i * esz1;
                    UINT8        nz = 0;
                    for (UINTN j = 0; j < 16; j++) {
                      nz |= e[j];
                    }

                    if (nz != 0) {
                      mStatus.ActiveParts++;
                    }
                  }
                }
              }

              SetStage ("gpt2");
              UINT32  acrc2 = 0, ent2 = 0, esz2 = 0;
              UINT64  fu2 = 0, lu2 = 0, el2 = 0;
              if (ScsiRead (FALSE, LAPIS_LAST_LBA, 1, sec2) &&
                  CheckGptHeader (sec2, LAPIS_LAST_LBA, 1, &acrc2, &fu2, &lu2, &el2, &ent2, &esz2) &&
                  (CompareMem (sec2 + 56, sec1 + 56, 16) == 0) &&
                  (acrc2 == acrc1) && (ent2 == ent1) && (esz2 == esz1) &&
                  (fu2 == fu1) && (lu2 == lu1))
              {
                mStatus.Gpt2Ok = 1U;
              }

              // Read-only 16-block (64 KiB) multi-block DMA verification at LBA 0..15.
              SetStage ("multi16");
              if ((mStatus.PmbrOk != 0U) && (mStatus.Gpt1Ok != 0U) && (mStatus.ArrOk != 0U) &&
                  ScsiRead (FALSE, 0, LAPIS_DATA_PAGES, multi) &&
                  (CompareMem (multi, sec0, LAPIS_PAGE_SIZE) == 0) &&
                  (CompareMem (multi + LAPIS_PAGE_SIZE, sec1, LAPIS_PAGE_SIZE) == 0) &&
                  (CompareMem (multi + 2U * LAPIS_PAGE_SIZE, arr, arrBytes) == 0))
              {
                mStatus.MultiReadOk = 1U;
              }

              if ((mStatus.PmbrOk != 0U) && (mStatus.Gpt1Ok != 0U) &&
                  (mStatus.ArrOk != 0U) && (mStatus.Gpt2Ok != 0U) &&
                  CheckDualbootEsp (arr, ent1, &mEspFirst, &mEspCount, espGpt))
              {
                mStatus.EspFound = 1U;
                mStatus.EspFirst = mEspFirst;
                mStatus.EspCount = mEspCount;
                publishEsp       = TRUE;
              }
            }
          }
        }
      }
    }
  }

  if (sec0 != NULL) {
    FreePool (sec0);
  }

  if (sec1 != NULL) {
    FreePool (sec1);
  }

  if (sec2 != NULL) {
    FreePool (sec2);
  }

  if (arr != NULL) {
    FreePool (arr);
  }

  if (multi != NULL) {
    FreePool (multi);
  }

  if (publishEsp) {
    SetStage ("publish");
    mPartInfo.Revision = EFI_PARTITION_INFO_PROTOCOL_REVISION;
    mPartInfo.Type     = PARTITION_TYPE_GPT;
    mPartInfo.System   = 1;
    CopyMem (&mPartInfo.Info.Gpt, espGpt, 128);
    mPath.Hd.PartitionStart = mEspFirst;
    mPath.Hd.PartitionSize  = mEspCount;
    CopyMem (mPath.Hd.Signature, &mPartInfo.Info.Gpt.UniquePartitionGUID, 16);
    mMedia.LastBlock = mEspCount - 1U;

    Status = gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, LapisExitBootServices, NULL, &mExitEvent);
    if (!EFI_ERROR (Status)) {
      mOnline = TRUE;
      Status  = gBS->InstallMultipleProtocolInterfaces (
                       &mHandle,
                       &gEfiDevicePathProtocolGuid,
                       &mPath,
                       &gEfiPartitionInfoProtocolGuid,
                       &mPartInfo,
                       &gEfiBlockIoProtocolGuid,
                       &mBlockIo,
                       NULL
                       );
      if (!EFI_ERROR (Status)) {
        mStatus.Published = 1U;
        mStatus.Ok        = 1U;
        SetStage ("esp-mounted");
        gBS->ConnectController (mHandle, NULL, NULL, TRUE);
        gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
        return EFI_SUCCESS;
      }

      gBS->CloseEvent (mExitEvent);
      mOnline = FALSE;
    }
  }

  // No macos_esp yet (e.g. stock 16-partition Android disk) or failure: tear down cleanly.
  BOOLEAN  td = StopHardware ();
  if (td) {
    gBS->FreePages (mPages, LAPIS_TOTAL_PAGES);
  }

  if ((mStatus.PmbrOk != 0U) && (mStatus.Gpt1Ok != 0U) && (mStatus.ArrOk != 0U) &&
      (mStatus.Gpt2Ok != 0U) && (mStatus.MultiReadOk != 0U) && td)
  {
    mStatus.Ok = 1U;
    SetStage ("stock-gpt");
  }

  gBS->InstallConfigurationTable (&mStatusGuid, &mStatus);
  return EFI_SUCCESS;
}
