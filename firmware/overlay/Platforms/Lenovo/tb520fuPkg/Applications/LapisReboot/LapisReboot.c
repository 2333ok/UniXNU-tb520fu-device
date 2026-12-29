// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Tiny UniXNU menu helper for Lenovo TB520FU (lapis, SM8650).
// Passes LoadOptions ("recovery", "fastboot", or "edl") to LapisUfsDxe via
// UEFI EfiResetPlatformSpecific so all PMK8550 SDAM2, UFS teardown, and PSCI
// SYSTEM_RESET2 logic stays centralized in one verified DXE driver.
//
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/LoadedImage.h>

STATIC
BOOLEAN
MatchArg (
  IN CONST CHAR16  *Arg,
  IN CONST CHAR16  *Target
  )
{
  while ((*Arg == L' ') || (*Arg == L'\t')) {
    Arg++;
  }

  while (*Target != L'\0') {
    CHAR16  c = *Arg;
    if ((c >= L'A') && (c <= L'Z')) {
      c = (CHAR16)(c - L'A' + L'a');
    }

    if (c != *Target) {
      return FALSE;
    }

    Arg++;
    Target++;
  }

  while ((*Arg == L' ') || (*Arg == L'\t')) {
    Arg++;
  }

  return (*Arg == L'\0');
}

EFI_STATUS
EFIAPI
LapisRebootEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                 Status;
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded = NULL;
  CONST CHAR16               *Mode   = NULL;

  (VOID)SystemTable;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR (Status) || (Loaded == NULL) || (Loaded->LoadOptions == NULL) || (Loaded->LoadOptionsSize < sizeof (CHAR16))) {
    return EFI_INVALID_PARAMETER;
  }

  CONST CHAR16  *Opt = (CONST CHAR16 *)Loaded->LoadOptions;
  if (MatchArg (Opt, L"recovery")) {
    Mode = L"recovery";
  } else if (MatchArg (Opt, L"fastboot")) {
    Mode = L"fastboot";
  } else if (MatchArg (Opt, L"edl")) {
    Mode = L"edl";
  } else {
    return EFI_INVALID_PARAMETER;
  }

  gRT->ResetSystem (EfiResetPlatformSpecific, EFI_SUCCESS, StrSize (Mode), (VOID *)Mode);
  return EFI_DEVICE_ERROR;
}
