##
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# Lenovo TB520FU (lapis, SM8650) source-only UEFI platform DSC.
# Single source of truth for uefi-sheng@66421cb7 + LanaiPkg.
##

[Defines]
  PLATFORM_NAME                  = tb520fu
  PLATFORM_GUID                  = 8C4E5A20-520F-4E52-9B1A-71F0C0FEE520
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/tb520fuPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = tb520fuPkg/tb520fu.fdf

  USE_CUSTOM_DISPLAY_DRIVER      = 0
  TB520FU_VENDOR_HW              = 0
  TB520FU_ENABLE_UFS             = 0
  SOC_TYPE                       = 3
  DEVICE_MODEL                   = 0
  ENABLE_SECUREBOOT              = 0

!if $(USE_CUSTOM_DISPLAY_DRIVER) != 0
  !error TB520FU source-only overlay does not implement vendor display initialization
!endif
!if $(TB520FU_VENDOR_HW) != 0
  !error TB520FU source-only overlay does not include qualified vendor hardware inputs
!endif
!if $(ENABLE_SECUREBOOT) != 0
  !error TB520FU overlay has no qualified UEFI Secure Boot key and policy inputs
!endif

!include LanaiPkg/LanaiPkg.dsc.inc

!ifdef $(LAPIS_UFS_DIAGNOSTIC)
[BuildOptions]
  *_*_*_CC_FLAGS = -DLAPIS_UFS_DIAGNOSTIC
!endif

!if $(TB520FU_ENABLE_UFS) != 0
[BuildOptions]
  *_*_*_CC_FLAGS = -DLAPIS_EXCLUSIVE_WARM
!endif

[PcdsFixedAtBuild]
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  # Verified live on HA2437CC: 8 cores (2xA520 + 3xA720 + 2xA720 + 1xX4).
  gArmPlatformTokenSpaceGuid.PcdCoreCount|8

  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Lenovo"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"TB520FU"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Yoga Tab Plus"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"TB520FU"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"TB520FU"

  # Verified live on HA2437CC: Tianma NT36532 2944x1840 BGRA32.
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|2944
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|1840
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  gQcomPkgTokenSpaceGuid.PcdBuildXblHobs|FALSE
  gUniXNUPkgTokenSpaceGuid.PcdUniXNUDeviceModel|"TB520FU"

[LibraryClasses]
  MemoryMapLib|tb520fuPkg/Library/MemoryMapLib/MemoryMapLib.inf
  ConfigurationMapLib|tb520fuPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf

[Components]
  UniXNUPkg/Application/UniXNU/UniXNU.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf
  DarwinBootPkg/Driver/DarwinBoot.inf
  # Source-only PMIC status reads (SPMI v7 observer only); no vendor init chain.
  tb520fuPkg/Drivers/Tb520fuKeyInputDxe/Tb520fuKeyInputDxe.inf
!if $(TB520FU_ENABLE_UFS) != 0
  # Read-only SM8650 UFS 4.0 LUN 0 dualboot ESP driver (QHEE-safe teardown).
  tb520fuPkg/Drivers/LapisUfsDxe/LapisUfsDxe.inf
  # Tiny UniXNU menu helper for Reboot to Recovery / Fastboot / EDL (9008).
  tb520fuPkg/Applications/LapisReboot/LapisReboot.inf
!endif
