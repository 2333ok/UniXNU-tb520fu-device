"""Host-only lapis SEC/EnvDxe compatibility checks. Never follow a live pointer."""
import re
import struct
from uuid import UUID

BASE = 0xa7000000
LIMIT = 0xff000  # Reserve the entire BootShim mailbox page.
ROW = struct.Struct('<32sQQIIIII4x')
INFO = UUID('90a49afd-422f-08ae-9611-e788d3804845').bytes_le
SHIM = UUID('bedaeabc-5e70-4d66-9733-213d072b9d04').bytes_le
SCHED = UUID('8ec2bd8d-56d7-49ef-8796-631778f8ebf8').bytes_le
DTB = UUID('3a06e1e8-61f6-11eb-bbed-4b476e2ff6a7').bytes_le


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def section(blob, header, count, label):
    require(0 < count <= 32 and header+count*40 <= len(blob), 'section table')
    entries = [struct.unpack_from('<8sIIII', blob, header+i*40) for i in range(count)]
    (_, size, rva, raw, offset), = [e for e in entries if e[0].rstrip(b'\0') == label]
    require(rva == offset and 0 < size <= raw and offset+size <= len(blob), 'section bounds')
    return offset, size


def descriptors(data):
    # Pinned board ABI: array starts at RSRV0 and ends at APSS_HM.
    marker = b'RSRV0'.ljust(32, b'\0')
    require(data.count(marker) == 1, 'ambiguous memory table')
    start = data.index(marker)
    rows = {}
    for pos in range(start, len(data)-ROW.size+1, ROW.size):
        name, addr, length, *attrs = ROW.unpack_from(data, pos)
        key = name.rstrip(b'\0').decode('ascii')
        require(re.fullmatch(r'\w+', key) and key not in rows, 'invalid descriptor name')
        require(addr+length <= 1 << 64, 'region overflow')
        rows[key] = (addr, length)
        if key == 'SMMU':
            require(attrs == [2, 1, 1024, 11, 6], 'SMMU attributes')
        if key == 'APSS_HM':
            return rows, data[start:pos+ROW.size]
    raise ValueError('incomplete memory table')


def compiled_map(pe, fd):
    require(len(pe) >= 64 and pe[:2] == b'MZ', 'SEC PE')
    nt, = struct.unpack_from('<I', pe, 60)
    require(nt+24 <= len(pe) and pe[nt:nt+6] == b'PE\0\0d\xaa', 'SEC machine')
    opt, = struct.unpack_from('<H', pe, nt+20)
    off, size = section(pe, nt+24+opt, int.from_bytes(pe[nt+6:nt+8], 'little'), b'.data')
    # First FFS is SEC, with padding before the aligned TE section.
    require(len(fd) == 0x300000 and fd[40:44] == b'_FVH' and fd[72+18] == 3, 'SEC FFS')
    end = 72+int.from_bytes(fd[92:95], 'little')
    require(end <= len(fd), 'SEC FFS size')
    te = fd.index(b'VZd\xaa', 96, end)
    require(fd[te-1] == 0x12 and te+40 <= end and
            te-4+int.from_bytes(fd[te-4:te-1], 'little') == end, 'SEC TE section')
    delta = te+40-int.from_bytes(fd[te+6:te+8], 'little')
    require(delta == 0 and off+size <= end, 'SEC placement')
    require(section(fd[:end], te+40, fd[te+4], b'.data') == (off, size), 'SEC section mismatch')
    rows, table = descriptors(pe[off:off+size])
    require(descriptors(fd[off:off+size])[1] == table, 'packed SEC descriptors differ')
    return rows


def candidates(window):
    """Recognize only bounded, direct ADRP + ADD registrations in this stock SEC."""
    require(len(window) == 0x100000, 'reserved window length')
    found = {}
    for match in re.finditer(bytes.fromhex('ff8300d1fd7b01a9'), window[:LIMIT]):
        start = match.start()
        if start % 4 or start+60 > LIMIT:
            continue
        words = struct.unpack_from('<15I', window, start)
        if words[8] & ~31 != 0x52800100:
            continue
        pages, values = {}, {}
        for i, op in enumerate(words):
            if op == 0xd65f03c0:
                break
            rd = op & 31
            if op & 0x9f000000 == 0x90000000:
                imm = ((op >> 5 & 0x7ffff) << 2) | (op >> 29 & 3)
                pages[rd] = ((start+4*i) & ~4095) + ((imm ^ 0x100000)-0x100000)*4096
            elif op & 0xffc00000 == 0x91000000 and rd in pages and rd == (op >> 5 & 31):
                values[rd] = pages[rd]+(op >> 10 & 4095)
        guid = values.get(0, -1)
        if not 0 <= guid <= LIMIT-16:
            continue
        key = bytes(window[guid:guid+16])
        if key not in (SCHED, DTB):
            continue
        require(key not in found and op == 0xd65f03c0 and 8 in values, 'registration')
        found[key] = values[8]
    require(set(found) == {SCHED, DTB}, 'missing scheduler or DTB')
    return found


def interfaces(window, text, data):
    entries = candidates(window)

    def ptr(off, size, bounds=data, align=8):
        lo, length = bounds
        require(off % align == 0 and lo <= off and off+size <= min(lo+length, LIMIT),
                'out-of-range interface')
        if size >= 8:
            return struct.unpack_from('<Q', window, off)[0]
        return struct.unpack_from('<I', window, off)[0]

    sched, dtb = entries[SCHED], entries[DTB]
    require(ptr(sched, 96) == 0x1000b and ptr(dtb, 16) == 0x10002, 'interface version')
    lock = ptr(sched+88, 8)-BASE
    init = ptr(lock, 40)-BASE
    for code in (init, ptr(dtb+8, 8)-BASE):
        require(ptr(code, 4, text, 4) not in (0, 0xffffffff), 'empty code')
    return tuple(BASE+x for x in (sched, dtb, lock, init))


def validate(a, board, build):
    elf = a['elf']  # SHA-pinned and ELF-checked by check_lapis_stock_ufs.py
    window = elf[4096:4096+0x100000]
    te = window.index(b'VZd\xaa')
    adjust = te+40-int.from_bytes(window[te+6:te+8], 'little')

    def bounds(label):
        start, size = section(window, te+40, window[te+4], label)
        return start+adjust, size

    addresses = interfaces(window, bounds(b'.text'), bounds(b'.data'))
    require(addresses == (0xa703fd38, 0xa703f0e8, 0xa703fd10, 0xa702baac), 'stock drift')
    env = a['images']['EnvDxeEnhanced']
    for pos, guid in [(0xf118, INFO), (0xf0c8, SHIM), (0xf3b8, SCHED), (0xf098, DTB)]:
        require(env[pos:pos+16] == guid, 'EnvDxe HOB GUID')
    require(board['Info_Blk'] == (0xa7601000, 4096), 'InfoBlk reservation')
    header, = build.glob('AARCH64/QcomPkg/Library/PlatformPeiLib/*/DEBUG/AutoGen.h')
    flags = re.findall(r'^#define\s+_PCD_VALUE_PcdBuildXblHobs\s+(\S+)', header.read_text(), re.M)
    require(flags == ['0'], 'unexpected XBL HOB configuration')
    print('Stock scheduler/DTB/Lock/InitLock', *(hex(p) for p in addresses))
    print('XBL static inputs PASS; EnvDxe handoff BLOCKED: PCD=0, no InfoBlk HOB from PlatformPei')


def check_hobs(blob, expected):
    """Validate the four EnvDxe pointer HOBs in a simulated PI HOB stream."""
    seen = set()
    pos = 0
    while pos+8 <= len(blob):
        kind, length, reserved = struct.unpack_from('<HHI', blob, pos)
        require(not reserved and length >= 8 and not length % 8 and
                pos+length <= len(blob), 'bad HOB header')
        if kind == 0xffff:
            require(length == 8 and pos+8 == len(blob), 'invalid end HOB')
            return set(expected)-seen
        if kind == 4:
            require(length >= 24, 'short GUID HOB')
            guid = bytes(blob[pos+8:pos+24])
            if guid in expected:
                require(length == 32 and guid not in seen, 'duplicate or invalid pointer HOB')
                value, = struct.unpack_from('<Q', blob, pos+24)
                require(value and value == expected[guid], 'unexpected HOB pointer')
                seen.add(guid)
        pos += length
    raise ValueError('missing end HOB')
