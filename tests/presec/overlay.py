"""Stage a pinned Mu SEC module in the isolated diagnostic workspace."""
from pathlib import Path
from hashlib import sha256
import shutil
import sys

src = Path(sys.argv[1])/'Silicon'
fw = Path(__file__).resolve().parents[2]/'firmware/dualboot'
dest = Path('SiliciumPkg/Sec')
if Path.cwd().name != 'fv-work' or dest.exists():
    raise SystemExit('fresh FV work directory required')
ref = src/'Silicium'/dest
for name, digest in (
    ('Sec.c','602fe8677697c29889a2eaf04b89517b223a18ef4b8b2a6872165e2c03ca5437'),
    ('Sec.inf','0d4a9f6a1896cdd65491db3effa5c638b3a8a171be1d192651835738767ed392'),
    ('AArch64/Exception.S','6cbd46db3d3c5cab457d93271b4eba7c0bdff6be2a8b1d5c3d71f3b17584eed2')):
    if sha256((ref/name).read_bytes()).hexdigest() != digest:
        raise SystemExit('unexpected SEC input '+name)
shutil.copytree(ref,dest)
for name in ('presec.c','presec.h','presec_board.c','presec_board.h','presec_hci.h','diag_crc.h'):
    shutil.copyfile(fw/name,dest/name)
shutil.copyfile('../presec_epoch.h',dest/'presec_epoch.h')
shutil.copyfile(fw/'presec_load.inc',dest/'AArch64/presec_load.inc')


def edit(name, old, new):
    path = dest/name
    data = path.read_text()
    if data.count(old)!=1:
        raise SystemExit('unexpected pattern '+old)
    path.write_text(data.replace(old,new))


edit('Sec.inf','  PlatformSecLib\n','')
edit('Sec.inf','  Sec.c\n','  Sec.c\n  presec.c\n  presec_board.c\n')
edit('Sec.c','#include <Library/PlatformSecLib.h>','''#include "presec_board.h"
extern void LapisBefore(LapisHandoff *);
static EFI_GUID mLapisPreGuid = LAPIS_PRE_GUID;''')
edit('Sec.c','  PlatformInitialize ();','''  LapisHandoff Sample;
  LapisBefore (&Sample);''')
edit('Sec.c','  // Build CPU HOB','''  BuildGuidDataHob (&mLapisPreGuid, &Sample, sizeof (Sample));

  // Build CPU HOB''')
# Lanai PlatformAssemblyInitialize is a no-op. Do not link the detach library.
edit('AArch64/ModuleEntryPoint.S','  bl    ASM_PFX (PlatformAssemblyInitialize)','  nop')
edit('AArch64/Exception.S','_DefaultSyncExceptHandler_h:',
     '_DefaultSyncExceptHandler_h: b LapisSync ;\\\nLapisDefault:')
# Trim in BaseTools drops included assembly, so stage it in the vector source.
edit('AArch64/Exception.S','AARCH64_BTI_NOTE ()',
     (fw/'presec_load.inc').read_text().replace('.text', '.balign 2048') + 'AARCH64_BTI_NOTE ()')
