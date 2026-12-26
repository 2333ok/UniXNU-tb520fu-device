#!/usr/bin/env python3
"""Connect WSL OpenSSH to the dev-only TB520FU CDC bridge. Exclusive use of COM3."""
import os
from pathlib import Path
import secrets
import select
import shlex
import socket
import subprocess
import sys
import time

# Windows owns the serial device. Connect back to a one-shot WSL loopback
# socket so PowerShell never consumes terminal input or re-encodes SSH bytes.
BRIDGE = r"""
$ErrorActionPreference = 'Stop'
# WSL may publish a new localhost listener after this process starts.
for ($n = 0; $n -lt 20; $n++) {
    try {
        $client = New-Object Net.Sockets.TcpClient('127.0.0.1',PORT)
        break
    } catch {
        if ($n -eq 19) { throw }
        Start-Sleep -Milliseconds 150
    }
}
$client.NoDelay = $true
$stream = $client.GetStream()
$reader = New-Object IO.StreamReader($stream)
$writer = New-Object IO.StreamWriter($stream, [Text.Encoding]::ASCII)
$writer.AutoFlush = $true
$writer.WriteLine('TOKEN')
$sp = New-Object IO.Ports.SerialPort 'COM3',115200,None,8,one
$sp.DtrEnable = $true
$sp.RtsEnable = $true
$sp.ReadBufferSize = 262144
$sp.ReadTimeout = 6000
$sp.WriteTimeout = 3000
try {
    $sp.Open()
    Start-Sleep -Milliseconds 600
    $sp.DiscardInBuffer()
    while ($true) {
        # OpenSSH can terminate its proxy as soon as it receives exit-status.
        try { $line = $reader.ReadLine() } catch [System.IO.IOException] { break }
        if ($null -eq $line) { break }
        if ($line -cnotmatch '^(open|close|[0-9a-f]{0,2048})$') { throw 'invalid frame' }
        $sp.WriteLine('ssh ' + $line)
        do { $reply = $sp.ReadLine() } until ($reply.StartsWith('@SSH '))
        try { $writer.WriteLine($reply) } catch [System.IO.IOException] { break }
        if ($line -eq 'close') { break }
    }
} finally {
    $sp.Close()
    $client.Close()
}
"""


def proxy():
    token = secrets.token_hex(24)
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(8)
        script = BRIDGE.replace('PORT', str(listener.getsockname()[1])).replace('TOKEN', token)
        proc = subprocess.Popen(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
                                stdin=subprocess.DEVNULL, stdout=sys.stderr)
        try:
            conn, _ = listener.accept()
            listener.close()
            conn.settimeout(10)
            with conn, conn.makefile('rb') as rx:
                if rx.readline(100).strip() != token.encode():
                    raise RuntimeError('unexpected local peer')

                def exchange(frame):
                    conn.sendall(frame + b'\n')
                    fields = rx.readline(4200).split()
                    if len(fields) not in (3, 4) or fields[0] != b'@SSH':
                        raise RuntimeError('missing CDC reply')
                    if fields[1] != b'0':
                        raise RuntimeError('device socket error ' + fields[1].decode())
                    return int(fields[2]), bytes.fromhex(fields[3].decode()) if len(fields) == 4 else b''

                exchange(b'open')
                pending = b''
                idle = 0
                while True:
                    if not pending and select.select([0], [], [], 0.015 if idle > 4 else 0)[0]:
                        pending = os.read(0, 1024)
                        if not pending:
                            exchange(b'close')
                            break
                    sent, data = exchange(pending.hex().encode())
                    if not 0 <= sent <= len(pending):
                        raise RuntimeError('invalid CDC acknowledgement')
                    pending = pending[sent:]
                    if data:
                        sys.stdout.buffer.write(data)
                        sys.stdout.buffer.flush()
                    idle = 0 if sent or data else idle + 1
                    if pending and idle > 4:
                        time.sleep(0.01)
        finally:
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == '__main__':
    if sys.argv[1:] == ['--proxy']:
        try:
            proxy()
        except (OSError, RuntimeError, ValueError) as exc:
            sys.exit(f'USB SSH: {exc}')
    else:
        script = Path(__file__).resolve()
        keys = script.parents[3] / 'inputs/tb520fu/keys'
        os.execvp('ssh', ['ssh', '-F', '/dev/null', '-i', str(keys / 'usb-ssh'),
                          '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes',
                          '-o', 'ConnectTimeout=15', '-o', 'StrictHostKeyChecking=accept-new',
                          '-o', 'UserKnownHostsFile=' + str(keys / 'usb-ssh.known_hosts'),
                          '-o', 'ProxyCommand=python3 -B ' + shlex.quote(str(script)) + ' --proxy',
                          'lapis@tb520fu-usb', *sys.argv[1:]])
