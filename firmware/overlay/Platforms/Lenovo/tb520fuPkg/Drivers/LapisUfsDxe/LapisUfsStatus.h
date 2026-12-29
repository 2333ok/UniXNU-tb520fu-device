// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only status table published by LapisUfsDxe via EFI Configuration Table.
#pragma once
#include <Uefi.h>

#define LAPIS_UFS_STATUS_GUID \
  { 0x6b4c7d2e, 0x520f, 0x4a91, { 0x9c, 0x3b, 0x8e, 0x2d, 0x71, 0xf0, 0x52, 0x01 } }

#define LAPIS_UFS_STATUS_MAGIC    0x5346554CU  // 'LUFS'
#define LAPIS_UFS_STATUS_VERSION  1U

typedef struct {
  UINT32  Magic;
  UINT32  Version;
  CHAR8   Stage[24];
  UINT32  Ok;
  UINT32  EspFound;
  UINT32  Published;
  UINT32  MultiReadOk;
  UINT32  TeardownOk;
  UINT32  ExitStopped;
  UINT32  Smr0;
  UINT32  S2cr0;
  UINT32  Cr0;
  UINT32  SmmuSlot;
  UINT32  SmmuBank;
  UINT32  Fsr;
  UINT32  Gfsr;
  UINT32  PwrBefore;
  UINT32  PwrAfter;
  UINT32  LastLba;
  UINT32  BlockBytes;
  UINT32  PmbrOk;
  UINT32  Gpt1Ok;
  UINT32  ArrOk;
  UINT32  Gpt2Ok;
  UINT32  GptEntries;
  UINT32  GptEntrySize;
  UINT32  ActiveParts;
  UINT32  GptArrCrc;
  UINT32  EspFirst;
  UINT32  EspCount;
} LAPIS_UFS_STATUS;
