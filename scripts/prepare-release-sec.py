"""Make the pinned Mu-Silicium SEC match its RELEASE BaseDebugLibNull binding."""
import os
from pathlib import Path

sec = Path(os.environ['UNIXNU_UEFI']) / 'Silicon/Silicium/SiliciumPkg/Sec/Sec.c'
source = sec.read_bytes()
nl = b'\r\n' if b'\r\n' in source else b'\n'
call = b'  BaseDebugLibSerialPortConstructor ();' + nl
guarded = b'#ifndef MDEPKG_NDEBUG' + nl + call + b'#endif' + nl
if source.count(call) != 1:
    raise SystemExit('Unexpected SEC constructor list. Check uefi-sheng revision 66421cb.')
if guarded not in source:
    sec.write_bytes(source.replace(call, guarded))
