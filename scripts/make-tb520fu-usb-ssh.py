#!/usr/bin/env python3
"""Add a dev-only, loopback-only OpenSSH job to a copy of an NGPUADD2 addon."""
import argparse
import base64
from pathlib import Path
import plistlib
import runpy

BASE = '/private/var/ngpu/tb520fu-ssh'
LABEL = 'org.unixnu.tb520fu.usb-ssh'
CONFIG = f"""AddressFamily inet
ListenAddress 127.0.0.1
Port 222
HostKey {BASE}/host_ed25519
AuthorizedKeysFile {BASE}/authorized_keys
AllowUsers lapis
PermitRootLogin no
AuthenticationMethods publickey
PubkeyAuthentication yes
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM yes
DisableForwarding yes
PermitUserEnvironment no
Subsystem sftp internal-sftp
"""
START = f"""set -eu
umask 077
cd {BASE}
if [ ! -s host_ed25519 ]; then
    /usr/bin/ssh-keygen -q -t ed25519 -N '' -f host_ed25519
fi
exec /usr/sbin/sshd -D -e -f {BASE}/sshd_config
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('framework', 'addon', 'public_key', 'output'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error('choose a fresh output path')
    key = args.public_key.read_text().split()
    if len(key) < 2 or key[0] != 'ssh-ed25519':
        parser.error('expected an Ed25519 public key')
    raw = base64.b64decode(key[1], validate=True)
    if len(raw) != 51 or not raw.startswith(b'\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20'):
        parser.error('invalid Ed25519 key')
    codec = runpy.run_path(str(args.framework / 'scripts/addon-add-dir.py'))
    files = codec['read'](args.addon)
    job = dict(Label=LABEL, RunAtLoad=True, KeepAlive=True, ThrottleInterval=15,
               ProgramArguments=['/bin/sh', '-c', START],
               StandardErrorPath='/private/var/log/tb520fu-usb-ssh.log')
    additions = [
        (f'Library/LaunchDaemons/{LABEL}.plist', 0o644, plistlib.dumps(job)),
        ('tb520fu-ssh/sshd_config', 0o600, CONFIG.encode()),
        ('tb520fu-ssh/authorized_keys', 0o644, (' '.join(key[:2]) + '\n').encode()),
    ]
    if any(name.startswith('tb520fu-ssh/') or name == additions[0][0] for name, _, _ in files):
        parser.error('use the original addon without USB SSH')
    codec['write'](args.output, files + additions)
    if codec['read'](args.output) != files + additions:
        raise SystemExit('addon round-trip mismatch')


if __name__ == '__main__':
    main()
