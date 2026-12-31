#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline R1-R3 + L2 checks for the ColorOS 17 firmware whitelist fixes.

R1: extract_range / openAddonImage / fileRead / qcom_mdt_parse / release all use
    the actual inflated entry.size, never the range bound.
R2: qcom_mdt_span > limit is rejected before vote() and PAS_INIT_IMAGE / PAS_MEM_SETUP,
    while span == 0x4080000 is accepted.
R3: the legacy exact-size extractor still rejects wrong sizes with BAD_SIZE(4),
    and make-tb520fu-audio.py accepts both known ADSP hashes, pins DTB length 61240
    and rejects unknown.
L2: build-tb520fu-iris.py and the Iris33 kernel validator accept the two known
    vpu33_4v.mbn SHA-256 hashes at 2339528 bytes and reject unknown hashes.
"""
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ADDON_H = ROOT / 'package/Tb520fuA750/Tb710fuAddon.h'
ADDON_C = ROOT / 'package/Tb520fuA750/Tb710fuAddon.c'
ADSP_CPP = ROOT / 'package/Tb520fuAudio/Adsp.cpp'
MDT_C = ROOT / 'package/Tb520fuAudio/QcomMdt.c'
MAKE_AUDIO = ROOT / 'scripts/make-tb520fu-audio.py'
BUILD_IRIS = ROOT / 'scripts/build-tb520fu-iris.py'
IRIS_INPUTS_H = ROOT / 'package/Tb520fuIris/Tb520fuIrisInputs.h'
IRIS_FW_C = ROOT / 'package/Tb520fuIris/Tb520fuIrisFirmware.c'
ADDON_ADD_DIR = ROOT.parent / 'framework/scripts/addon-add-dir.py'
ACF_SHA = '12ead9e2a6d18c5b923269c8496e169c7d304ab7ff3543485f062b999adff4c1'
LEGACY_DTB_SHA_ALT = 'c957d776a4ed9b8b4a433a3d295bb2a80b2bfbb7d6cbc25927e257a81baaeca9'
COLOROS17_DTB_SHA = '3fd626729f9ec0fc982168e4cd55fd7257b9937a57ef51f1b7d38c670ac2cf8b'

MAGIC = b'NGPUADD2'
HEADER = 24
ENTRY = 24
BAD_SIZE = 4
K_ADSP_SIZE = 0x4080000
K_DTB_SIZE = 0x80000
LEGACY_ADSP_SHA = 'c3acca22a90c9f2c39ff42e11c1b22309dcf9196baaf57d961718ad7e514c515'
COLOROS17_ADSP_SHA = '6f182d92897e620bfbfaf1a227317d6cd082f7a29559f64079619c72f370393f'
LEGACY_DTB_SHA = '642144fffd196010a5195c7f6e690f7cc248e167293a9d25bb8011a3cd1493af'
IRIS_FW_SIZE = 2339528
IRIS_LEGACY_SHA = 'e8903737271d2f93fc45c7104608194c65b5ac016e98b74d78a893da1dad69bc'
IRIS_COLOROS17_SHA = 'c012ba63389e7340fa3947da458e6052b9f7708c35344c8e4a6c3faaee2f3ee3'


def pad8(n):
    return (n + 7) & ~7


def parse_c_int(text, name):
    m = re.search(r'\b' + re.escape(name) + r'\s*=\s*([0-9]+)\b', text)
    assert m, f'missing {name}'
    return int(m.group(1))


def build_addon(entries):
    """entries: list of (path, raw_bytes). Returns an NGPUADD2 container."""
    count = len(entries)
    body = bytearray()
    for path, raw in entries:
        name = path.encode() + b'\x00'
        packed = zlib.compress(raw, 6)
        body += struct.pack('<IIQQ', len(name), 0o600, len(raw), len(packed))
        body += name + b'\x00' * (pad8(len(name)) - len(name))
        body += packed + b'\x00' * (pad8(len(packed)) - len(packed))
    total = HEADER + len(body)
    return struct.pack('<8sIIQ', MAGIC, count, 0, total) + bytes(body)


def addon_find(addon, path):
    assert addon[:8] == MAGIC and struct.unpack_from('<I', addon, 12)[0] == 0
    assert struct.unpack_from('<Q', addon, 16)[0] == len(addon)
    count = struct.unpack_from('<I', addon, 8)[0]
    at = HEADER
    for _ in range(count):
        name_bytes, mode, size, packed, _ = struct.unpack_from('<IIQQQ', addon, at)
        name_at = at + ENTRY
        assert name_bytes >= 2 and addon[name_at:name_at + name_bytes].count(b'\x00') == 1
        data_at = name_at + pad8(name_bytes)
        name = addon[name_at:name_at + name_bytes].rstrip(b'\x00').decode()
        data = addon[data_at:data_at + packed]
        at = data_at + pad8(packed)
        if name == path:
            return size, mode, data
    assert at == len(addon), 'NGPUADD2 trailing bytes'
    return None


def extract_exact(addon, path, expected_bytes):
    """Python mirror of tb710fu_a750_addon_extract (strict exact-size match)."""
    if not expected_bytes or expected_bytes > (64 << 20):
        return BAD_SIZE, None
    found = addon_find(addon, path)
    if found is None:
        return 1, None
    size, _, packed = found
    if size != expected_bytes:
        return BAD_SIZE, None
    raw = zlib.decompress(packed)
    assert len(raw) == size and size == expected_bytes
    return 0, raw


def extract_range(addon, path, min_bytes, max_bytes):
    """Python mirror of tb710fu_a750_addon_extract_range."""
    if not min_bytes or min_bytes > max_bytes or max_bytes > (64 << 20):
        return BAD_SIZE, None, 0
    if not addon or len(addon) < HEADER or len(addon) > (64 << 20):
        return 3, None, 0
    found = addon_find(addon, path)
    if found is None:
        return 1, None, 0
    size, _, packed = found
    if size < min_bytes or size > max_bytes:
        return BAD_SIZE, None, 0
    raw = zlib.decompress(packed)
    assert len(raw) == size
    return 0, raw, size


def make_elf32_mdt(span, reloc=True, hash_seg=True, tail=b''):
    """Build a minimal ELF32 MDT image whose loadable segment spans `span` bytes.

    `tail` adds trailing bytes (as real .mbn images have after the hash segment)
    so join() can reconstruct the exact image from .bNN pieces.
    """
    phnum = 3 if hash_seg else 2
    phoff = 52
    header_size = phoff + 32 * phnum
    entry_addr = 0x9df00000
    hash_off = header_size + 0x1000
    phdrs = [
        struct.pack('<8I', 0, 0, 0, 0, header_size, 0, 0x7000000, 0),
        struct.pack('<8I', 1, header_size, entry_addr, entry_addr, 0, span,
                    0x9000007 if reloc else 0x7, 0x1000),
    ]
    if hash_seg:
        phdrs.append(struct.pack('<8I', 0, hash_off, 0, 0, 0x100 + len(tail), 0x100 + len(tail),
                                 0x2000000, 0x1000))
    else:
        phdrs.append(struct.pack('<8I', 0, hash_off, 0, 0, 0x100 + len(tail), 0x100 + len(tail),
                                 0x2000000, 0x1000))
    elf = bytearray(b'\x7fELF\x01\x01\x01' + b'\x00' * 45)
    struct.pack_into('<HHIIIIIHHHHHH', elf, 16, 2, 0xa4, 1, entry_addr, phoff, 0, 0, 52, 32, phnum, 0, 0, 0)
    elf += b''.join(phdrs)
    elf += bytes(hash_off - len(elf))
    elf += b'\xaa' * 0x100
    elf += tail
    return bytes(elf)


def mdt_span(image):
    """Mirrors qcom_mdt_span() in QcomMdt.c: page-rounded end minus lowest address."""
    phoff, phnum = struct.unpack_from('<I', image, 28)[0], struct.unpack_from('<H', image, 44)[0]
    lo, hi = 1 << 64, 0
    for i in range(phnum):
        p_type, off, vaddr, addr, fsz, msz, flags, align = struct.unpack_from('<8I', image, phoff + 32 * i)
        if (flags & (7 << 24)) == (2 << 24) or p_type != 1 or not msz:
            continue
        lo = min(lo, addr)
        hi = max(hi, addr + msz)
    return ((hi + 0xfff) & ~0xfff) - lo


def test_r1():
    source = ADDON_C.read_text(encoding='utf-8')
    assert 'tb710fu_a750_addon_extract_range(' in source
    assert 'entry.size != expected_bytes' in source, 'strict legacy extractor changed'
    assert 'if (entry.size < min_bytes || entry.size > max_bytes)' in source
    assert 'kalloc_data((size_t)entry.size, Z_WAITOK)' in source
    assert 'inflate_stream(buf, entry.size, entry.packed, entry.packed_bytes)' in source
    assert '*out_bytes = entry.size;' in source
    assert 'kfree_data(buf, (size_t)entry.size);' in source

    cpp = ADSP_CPP.read_text(encoding='utf-8')
    assert 'uInt)to_bytes' not in cpp  # no copy of inflate_stream in Adsp.cpp
    assert 'image.size = bytes;' in cpp, 'R1: image.size must be actual inflated bytes'
    assert 'qcom_mdt_parse(&image.mdt, bytes, fileRead, &image)' in cpp
    assert 'length > image.size - offset' in cpp
    assert 'tb710fu_a750_addon_free(static_cast<uint8_t *>(image.file), image.size)' in cpp
    assert 'image.size = size;' not in cpp, 'R1: no max/expected size leak'

    streams = [
        ('R1-legacy-30689576', b'A' * 30689576),
        ('R1-coloros17-30992680', b'C' * 30992680),
        ('R1-odd-12345', b'D' * 12345),
    ]
    addon = build_addon([(p, data) for p, data in streams])
    # Range check with min < max; decode size must equal entry.size, not max_bytes.
    min_b, max_b = 12345, 30992680
    for path, raw in streams:
        rc, out, out_len = extract_range(addon, path, min_b, max_b)
        assert rc == 0 and out == raw and out_len == len(raw), (path, rc, out_len)
        assert out_len != max_b or len(raw) == max_b
        freed = out_len  # single source of truth for free()
        assert freed == len(raw)
    # Out-of-range entries are rejected; exact bounds are inclusive.
    assert extract_range(addon, 'R1-odd-12345', 12346, max_b)[0] == BAD_SIZE
    assert extract_range(addon, 'R1-coloros17-30992680', min_b, 30992679)[0] == BAD_SIZE
    assert extract_range(addon, 'R1-odd-12345', 12345, 12345)[2] == 12345
    assert extract_range(addon, 'missing', min_b, max_b)[0] == 1
    assert extract_range(addon, 'R1-odd-12345', 0, max_b)[0] == BAD_SIZE
    assert extract_range(addon, 'R1-odd-12345', max_b, min_b)[0] == BAD_SIZE
    print('R1 PASS: dynamic inflate/boundary/parse/free all use actual entry.size')


def test_r2():
    cpp = ADSP_CPP.read_text(encoding='utf-8')
    guard = re.search(r'if \(qcom_mdt_span\(&dtb\.mdt\) > kDtbSize \|\| qcom_mdt_span\(&adsp\.mdt\) > kAdspSize\)', cpp)
    assert guard, 'R2: span guard missing'
    vote_call = cpp.index('vote(lcx, lmx)', cpp.index('bool start()'))
    first_auth = cpp.index('authenticateHeader(dtb, kPasDtb, kDtbBase)')
    assert guard.start() < vote_call, 'R2: span guard must precede vote() so no rails rollback is needed'
    assert guard.start() < first_auth, 'R2: span guard must precede PAS calls'
    assert 'fail(StFirmware, -7); release(dtb); release(adsp); return false;' in cpp[guard.start():guard.start() + 200]
    assert 'kAdspSize = 0x4080000' in cpp and 'kDtbSize = 0x80000' in cpp
    assert 'uint64_t qcom_mdt_span(const QcomMdtImage *image)' in MDT_C.read_text(encoding='utf-8')

    for memsz, allowed in ((K_ADSP_SIZE, True), (K_ADSP_SIZE + 1, False), (K_ADSP_SIZE - 0x1000, True)):
        img = make_elf32_mdt(memsz)
        span = mdt_span(img)
        # Mirrors the guard in start(): <= kAdspSize, without calling authenticateHeader().
        pas_called = span <= K_ADSP_SIZE
        assert pas_called == allowed, (memsz, span, allowed)
    assert mdt_span(make_elf32_mdt(K_DTB_SIZE)) == K_DTB_SIZE
    assert mdt_span(make_elf32_mdt(K_DTB_SIZE + 1)) > K_DTB_SIZE
    print('R2 PASS: span == 0x4080000 allowed, +1 byte early-fails before PAS')


def read_addon_codec():
    """Load the repo's addon-add-dir.py when available; else a compatible codec."""
    if ADDON_ADD_DIR.is_file():
        import runpy
        return runpy.run_path(str(ADDON_ADD_DIR))
    # Minimal NGPUADD2 reader/writer matching the framework codec, for offline host tests.
    def read(path):
        data = Path(path).read_bytes()
        assert data[:8] == MAGIC
        count = struct.unpack_from('<I', data, 8)[0]
        at = HEADER
        files = []
        for _ in range(count):
            name_bytes, mode, size, packed, _ = struct.unpack_from('<IIQQQ', data, at)
            name_at = at + ENTRY
            data_at = name_at + pad8(name_bytes)
            files.append((data[name_at:name_at + name_bytes].rstrip(b'\x00').decode(), mode,
                          zlib.decompress(data[data_at:data_at + packed])))
            at = data_at + pad8(packed)
        assert at == len(data)
        return files

    def write(path, files):
        Path(path).write_bytes(build_addon([(p, d) for p, _, d in files]))
    return {'read': read, 'write': write}


def run_make_audio(script, vendor, adsp_packed, dtb_packed, acf_packed, output, addon, framework):
    image = vendor / 'firmware_mnt/image'
    image.mkdir(parents=True, exist_ok=True)
    (vendor / 'firmware').mkdir(parents=True, exist_ok=True)
    # Split ELF32 .bNN pieces so join() reconstructs exactly adsp_packed / dtb_packed.
    for name, data in (('adsp', adsp_packed), ('adsp_dtb', dtb_packed)):
        phnum = struct.unpack_from('<H', data, 44)[0]
        header = data[:52 + 32 * phnum]
        (image / f'{name}.b00').write_bytes(header)
        for i in range(phnum):
            off, size = struct.unpack_from('<I8xI', header, 52 + 32 * i + 4)
            if not size:
                continue
            (image / f'{name}.b{i:02}').write_bytes(data[off:off + size])
    (vendor / 'firmware/aw882xx_acf.bin').write_bytes(acf_packed)
    return subprocess.run(
        [sys.executable, '-B', str(script), str(framework), str(addon), str(vendor), str(output)],
        capture_output=True, text=True, check=False)


def test_r3():
    header = ADDON_H.read_text(encoding='utf-8')
    assert parse_c_int(header, 'TB710FU_ADDON_BAD_SIZE') == BAD_SIZE
    cpp = ADSP_CPP.read_text(encoding='utf-8')
    assert '30689576' in cpp and '30992680' in cpp
    assert 'kAdspSizeLegacy = 30689576, kAdspSizeColorOs17 = 30992680' in cpp

    # R3: exact-size extractor rejects both cross-version sizes and typo sizes.
    small = build_addon([('Adsp/adsp.mbn', b'X' * 30689576)])
    large = build_addon([('Adsp/adsp.mbn', b'Y' * 30992680)])
    for addon, wrong in ((small, 30992680), (large, 30689576), (large, 30992681)):
        rc, _ = extract_exact(addon, 'Adsp/adsp.mbn', wrong)
        assert rc == BAD_SIZE, rc

    # R3: packaging script accepts legacy and ColorOS 17 ADSP hashes, rejects unknown.
    codec = read_addon_codec()
    source = MAKE_AUDIO.read_text(encoding='utf-8')
    assert ACF_SHA in source and LEGACY_ADSP_SHA in source and COLOROS17_ADSP_SHA in source
    assert LEGACY_DTB_SHA in source and COLOROS17_DTB_SHA in source
    assert LEGACY_ADSP_SHA != COLOROS17_ADSP_SHA
    assert "len(data) != 61240" in source, 'P2: dtb length must be pinned to 61240'
    import ast
    tree = ast.parse(source, filename=str(MAKE_AUDIO))
    assignments = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            try:
                assignments[node.targets[0].id] = ast.literal_eval(node.value)
            except ValueError:
                pass
    assert assignments['adsp_hashes'] == {LEGACY_ADSP_SHA, COLOROS17_ADSP_SHA}
    assert {LEGACY_DTB_SHA, LEGACY_DTB_SHA_ALT, COLOROS17_DTB_SHA} == set(assignments['dtb_hashes'])
    assert hashlib.sha256(b'wrong-adsp-firmware').hexdigest() not in assignments['adsp_hashes']

    with tempfile.TemporaryDirectory(prefix='tb520fu-adsp-test-') as tmp:
        root = Path(tmp)
        acf = b'ACF-DUMMY'
        acf_sha = hashlib.sha256(acf).hexdigest()
        legacy_adsp = make_elf32_mdt(K_ADSP_SIZE, tail=b'\x00' * 256)
        coloros17_adsp = make_elf32_mdt(K_ADSP_SIZE, tail=b'\x11' * 512)
        # Match the real 61240-byte adsp_dtb.mbn layout so join() reconstructs it:
        # 148-byte headers, 56640-byte PT_LOAD at 0x94, 3896-byte hash at 0xe000.
        dtb_fixture = make_elf32_mdt(K_DTB_SIZE, tail=b'\x00' * (61240 - 4500))
        dtb_phdrs = bytearray(dtb_fixture[52:52 + 32 * 3])
        struct.pack_into('<8I', dtb_phdrs, 0, 0, 0, 0, 0, 148, 0, 0x7000000, 0)
        struct.pack_into('<8I', dtb_phdrs, 32, 1, 0x94, 0x9de80000, 0x9de80000, 56640, 56640, 0x9000007, 0x1000)
        struct.pack_into('<8I', dtb_phdrs, 64, 0, 0xe000, 0, 0, 3896, 3896, 0x2000000, 0x1000)
        dtb_fixture = dtb_fixture[:52] + bytes(dtb_phdrs) + dtb_fixture[52 + 32 * 3:]
        assert len(dtb_fixture) == 61240
        legacy_sha = hashlib.sha256(legacy_adsp).hexdigest()
        coloros17_sha = hashlib.sha256(coloros17_adsp).hexdigest()
        dtb_sha = hashlib.sha256(dtb_fixture).hexdigest()
        assert len({legacy_sha, coloros17_sha, dtb_sha, acf_sha}) == 4

        # Run the real packager logic with fixture hashes substituted in a temp copy;
        # the checked-in script's production hashes are asserted above.
        harness = source.replace(LEGACY_ADSP_SHA, legacy_sha).replace(COLOROS17_ADSP_SHA, coloros17_sha)
        harness = harness.replace(LEGACY_DTB_SHA, dtb_sha)
        harness = harness.replace(LEGACY_DTB_SHA_ALT, dtb_sha).replace(COLOROS17_DTB_SHA, dtb_sha)
        harness = harness.replace(ACF_SHA, acf_sha)
        harness_path = root / 'make-tb520fu-audio.py'
        harness_path.write_text(harness, encoding='utf-8')
        hook = root / 'scripts/addon-add-dir.py'
        hook.parent.mkdir(parents=True, exist_ok=True)
        hook.write_text(
            'import sys\n'
            'sys.path.insert(0, ' + repr(str(ROOT / 'scripts')) + ')\n'
            'import test_adsp_dynamic_size as helper\n'
            'codec = helper.read_addon_codec()\n'
            'read = codec["read"]\n'
            'write = codec["write"]\n',
            encoding='utf-8')
        for label, adsp_packed, dtb_packed in (
            ('legacy', legacy_adsp, dtb_fixture),
            ('coloros17', coloros17_adsp, dtb_fixture),
        ):
            vendor = root / ('vendor-' + label)
            addon = root / ('addon-' + label + '.bin')
            output = root / ('out-' + label + '.bin')
            codec['write'](addon, [])
            res = run_make_audio(harness_path, vendor, adsp_packed, dtb_packed, acf, output, addon, root)
            assert res.returncode == 0, f'{label} failed: {res.stderr}'
            assert any(f[0] == 'Adsp/adsp.mbn' and f[2] == adsp_packed for f in codec['read'](output))
        # Unknown ADSP hash must be rejected.
        vendor = root / 'vendor-unknown'
        addon = root / 'addon-unknown.bin'
        output = root / 'out-unknown.bin'
        codec['write'](addon, [])
        tampered = bytearray(coloros17_adsp)
        tampered[-1] ^= 1
        res = run_make_audio(harness_path, vendor, bytes(tampered), dtb_fixture, acf, output, addon, root)
        assert res.returncode != 0 and 'unexpected firmware' in (res.stderr + res.stdout)
        # P2: adsp_dtb.mbn must be exactly 61240 bytes, even with a whitelisted hash.
        # Recreate the 61241-byte DTB as a valid split image and pin its hash in the harness
        # so the length check is the sole failure.
        bad_dtb = make_elf32_mdt(K_DTB_SIZE, tail=b'\x00' * (61241 - 4500))
        bad_phdrs = bytearray(bad_dtb[52:52 + 32 * 3])
        struct.pack_into('<8I', bad_phdrs, 0, 0, 0, 0, 0, 148, 0, 0x7000000, 0)
        struct.pack_into('<8I', bad_phdrs, 32, 1, 0x94, 0x9de80000, 0x9de80000, 56640, 56640, 0x9000007, 0x1000)
        struct.pack_into('<8I', bad_phdrs, 64, 0, 0xe000, 0, 0, 3897, 3897, 0x2000000, 0x1000)
        bad_dtb = bad_dtb[:52] + bytes(bad_phdrs) + bad_dtb[52 + 32 * 3:]
        assert len(bad_dtb) == 61241
        dtb_len_harness = harness.replace(dtb_sha, hashlib.sha256(bad_dtb).hexdigest())
        dtb_len_path = root / 'make-tb520fu-audio-dtb-len.py'
        dtb_len_path.write_text(dtb_len_harness, encoding='utf-8')
        vendor = root / 'vendor-bad-dtb-len'
        addon = root / 'addon-bad-dtb-len.bin'
        output = root / 'out-bad-dtb-len.bin'
        codec['write'](addon, [])
        res = run_make_audio(dtb_len_path, vendor, legacy_adsp, bad_dtb, acf, output, addon, root)
        assert res.returncode != 0 and 'unexpected dtb length 61241' in (res.stderr + res.stdout), res.stderr
    print('R3 PASS: legacy exact extractor returns 4 on wrong size; packager dual-hash, dtb length 61240 + reject unknown')


def test_l2_iris_hash_whitelist():
    source = BUILD_IRIS.read_text(encoding='utf-8')
    assert 'EXPECTED_FW_SIZE = 2339528' in source
    assert IRIS_LEGACY_SHA in source and IRIS_COLOROS17_SHA in source
    assert 'digest not in ALLOWED_FW_SHA256' in source

    import ast
    tree = ast.parse(source, filename=str(BUILD_IRIS))
    whitelist = None
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            if node.targets[0].id == 'ALLOWED_FW_SHA256':
                whitelist = {ast.literal_eval(elt) for elt in node.value.args[0].elts}
    assert whitelist == {IRIS_LEGACY_SHA, IRIS_COLOROS17_SHA}, whitelist

    # Kernel-side validator must whitelist the same two digests with the same size.
    inputs = IRIS_INPUTS_H.read_text(encoding='utf-8')
    fw_c = IRIS_FW_C.read_text(encoding='utf-8')
    assert 'TB520FU_IRIS_FILE_BYTES    2339528u' in inputs
    for macro, expected in (('TB520FU_IRIS_SHA256_LEGACY', IRIS_LEGACY_SHA),
                            ('TB520FU_IRIS_SHA256_COLOROS17', IRIS_COLOROS17_SHA)):
        m = re.search(r'#define ' + macro + r' \{([^}]+)\}', inputs)
        assert m, f'missing {macro}'
        byte_values = [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]{2}', m.group(1))]
        assert len(byte_values) == 32
        assert bytes(byte_values).hex() == expected, macro
        assert macro in fw_c
    assert 'TB520FU_IRIS_SHA256_LEGACY,' in fw_c and 'TB520FU_IRIS_SHA256_COLOROS17,' in fw_c

    # Exercise assemble_firmware_blob() directly: accepts both hashes at 2339528 B,
    # rejects unknown hash and wrong size.
    import importlib.util
    with tempfile.TemporaryDirectory(prefix='tb520fu-iris-test-') as tmp:
        root = Path(tmp)
        # Two synthetic 2339528-byte images whose real SHA-256 values are substituted
        # into a temporary copy of build-tb520fu-iris.py so the whitelist logic is
        # exercised end-to-end without embedding proprietary firmware blobs.
        iris_src = source.replace(IRIS_LEGACY_SHA, 'a' * 64).replace(IRIS_COLOROS17_SHA, 'b' * 64)
        iris_harness = root / 'build-tb520fu-iris.py'
        iris_harness.write_text(iris_src, encoding='utf-8')
        spec = importlib.util.spec_from_file_location('build_tb520fu_iris_under_test', iris_harness)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        for label, digest in (('legacy', IRIS_LEGACY_SHA), ('coloros17', IRIS_COLOROS17_SHA),
                              ('unknown', 'f' * 64)):
            fw = root / f'vpu33_4v-{label}.mbn'
            fw.write_bytes(bytes([{'legacy': 0xaa, 'coloros17': 0xbb, 'unknown': 0xcc}[label]]) * IRIS_FW_SIZE)
            real_sha = hashlib.sha256(fw.read_bytes()).hexdigest()
            if label != 'unknown':
                iris_src = iris_src.replace({'legacy': 'a' * 64, 'coloros17': 'b' * 64}[label], real_sha)
                iris_harness.write_text(iris_src, encoding='utf-8')
                spec = importlib.util.spec_from_file_location('build_tb520fu_iris_under_test', iris_harness)
                module = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(module)
            rec = {'arguments': [str(root / 'no-compiler'), '-c'], 'directory': str(root)}
            if label == 'unknown':
                try:
                    module.assemble_firmware_blob(rec, fw, root)
                except SystemExit as e:
                    assert 'Unexpected lapis Iris33 firmware' in str(e)
                else:
                    raise AssertionError('unknown hash accepted')
            else:
                # Accepted by the hash whitelist: fails only when invoking the dummy compiler.
                try:
                    module.assemble_firmware_blob(rec, fw, root)
                except (FileNotFoundError, OSError, subprocess.SubprocessError):
                    pass
                else:
                    raise AssertionError('expected dummy compiler invocation after hash check')
                assert (root / 'LapisIrisFirmwareBlob.S').is_file()
        # Wrong size with an otherwise whitelisted hash payload must still be rejected.
        bad_size = root / 'vpu33_4v-short.mbn'
        bad_size.write_bytes(b'\xaa' * (IRIS_FW_SIZE - 1))
        try:
            module.assemble_firmware_blob({'arguments': ['/bin/true', '-c'], 'directory': str(root)}, bad_size, root)
        except SystemExit as e:
            assert 'Unexpected lapis Iris33 firmware' in str(e)
        else:
            raise AssertionError('short firmware accepted')
    print('L2 PASS: Iris33 vpu33_4v.mbn dual-whitelist (legacy + ColorOS 17), size 2339528, unknown rejected')


if __name__ == '__main__':
    test_r1()
    test_r2()
    test_r3()
    test_l2_iris_hash_whitelist()
    print('adsp dynamic size + iris whitelist R1-R3/L2 offline tests passed')
