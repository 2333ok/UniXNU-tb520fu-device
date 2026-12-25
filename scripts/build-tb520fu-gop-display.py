#!/usr/bin/env python3
"""Build libTb520fuGopDisplay.a from upstream UniXNU/GopFramebuffer@06b3fbf.

Generates OriginalLegacyFramebufferABI.h and GopDisplayTraits.{h,c} from the
verified 26C5035r IOMobileFramebufferLegacy fixture, wraps only the metaclass/
superclass dynamic binding of upstream NativeLegacyDisplay.cpp, audits every
owned and IOService base vtable slot, and archives libTb520fuGopDisplay.a.
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

FIXTURE = 'legacy-display-26C5035r.json'
REBOUND_SLOTS = (318, 320, 361, 362)
IOSERVICE_SLOTS = ('start', 'stop', 'free', 'setProperties', 'setPowerState', 'newUserClient', 'registerService')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_helper(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def defer_constructor(obj, late, init_sym):
    data = bytearray(obj.read_bytes())
    if struct.unpack_from('<I', data)[0] != 0xfeedfacf:
        raise SystemExit(f'{obj}: not a 64-bit Mach-O object')
    count = struct.unpack_from('<I', data, 16)[0]
    symtab, renamed, offset = None, 0, 32
    for _ in range(count):
        command, size = struct.unpack_from('<II', data, offset)
        if command == 0x19:
            sections = struct.unpack_from('<I', data, offset + 64)[0]
            for index in range(sections):
                sec = offset + 72 + index * 80
                if data[sec:sec + 16].rstrip(b'\0') == b'__mod_init_func':
                    data[sec:sec + 16] = b'__mod_deferred\0\0'
                    flags = struct.unpack_from('<I', data, sec + 64)[0]
                    struct.pack_into('<I', data, sec + 64, flags & ~0xff)
                    renamed += 1
        elif command == 0x2:
            symtab = struct.unpack_from('<IIII', data, offset + 8)
        offset += size
    if not renamed:
        raise SystemExit(f'{obj}: expected __mod_init_func section missing')
    if symtab is None:
        raise SystemExit(f'{obj}: no LC_SYMTAB')
    symoff, nsyms, stroff, _ = symtab
    external = 0
    for index in range(nsyms):
        entry = symoff + index * 16
        string, n_type = struct.unpack_from('<IB', data, entry)
        name = bytes(data[stroff + string:]).split(b'\0', 1)[0]
        if name == init_sym.encode():
            struct.pack_into('<B', data, entry + 4, n_type | 0x01)
            external += 1
    if not external:
        raise SystemExit(f'{obj}: deferred constructor symbol {init_sym} not found')
    late.write_bytes(bytes(data))


def object_layout(data):
    count = struct.unpack_from('<I', data, 16)[0]
    sections, symbols, offset = [], [], 32
    for _ in range(count):
        command, size = struct.unpack_from('<II', data, offset)
        if command == 0x19:
            for index in range(struct.unpack_from('<I', data, offset + 64)[0]):
                sec = offset + 72 + index * 80
                name = data[sec:sec + 16].split(b'\0', 1)[0].decode()
                seg = data[sec + 16:sec + 32].split(b'\0', 1)[0].decode()
                addr, sec_size, sec_off, _, reloff, nreloc = struct.unpack_from('<QQIIII', data, sec + 32)
                sections.append((seg, name, addr, sec_size, sec_off, reloff, nreloc))
        elif command == 0x2:
            symoff, nsyms, stroff, _ = struct.unpack_from('<IIII', data, offset + 8)
            for index in range(nsyms):
                strx, ntype, sect, _, value = struct.unpack_from('<IBBHQ', data, symoff + index * 16)
                name = data[stroff + strx:].split(b'\0', 1)[0].decode()
                symbols.append((name, ntype, sect, value))
        offset += size
    return sections, symbols


def object_vtable(data, sections, symbols, vtable_symbol, count):
    found = [s for s in symbols if s[0] == vtable_symbol and (s[1] & 0x0e) == 0x0e]
    if len(found) != 1:
        raise SystemExit(f'Expected one {vtable_symbol}, found {len(found)}')
    _, _, sect, value = found[0]
    _, _, addr, _, sec_off, reloff, nreloc = sections[sect - 1]
    base = value - addr + 16
    slots = {}
    for index in range(nreloc):
        r_addr, r_info = struct.unpack_from('<iI', data, reloff + index * 8)
        if not (r_info & (1 << 27)) or r_addr < base or (r_addr - base) % 8:
            continue
        slot = (r_addr - base) // 8
        if 0 <= slot < count:
            sym_idx = r_info & 0xffffff
            r_type = (r_info >> 28) & 0xf
            word = struct.unpack_from('<Q', data, sec_off + r_addr)[0]
            div = (word >> 32) & 0xffff if r_type == 11 else 0
            slots[slot] = (symbols[sym_idx][0], div)
    return slots


def demangled_label(symbol, class_name='NativeLegacyDisplay'):
    s = symbol[1:] if symbol.startswith('__') else symbol
    for prefix in (f'_ZN{len(class_name)}{class_name}', f'_ZNK{len(class_name)}{class_name}'):
        if s.startswith(prefix):
            rest = s[len(prefix):]
            digits = ''
            while rest and rest[0].isdigit():
                digits += rest[0]
                rest = rest[1:]
            if digits:
                return rest[:int(digits)]
    return None


def generate_abi_header(path, abi):
    first = abi['base_slots']
    count = len(abi['slots'])
    methods = abi['methods']
    prototypes = abi['prototypes']
    display = abi['display']
    request = abi['request']
    notify = abi['notify']
    by_slot = {slot: name for name, slot in methods.items()}
    leaf_slots = [slot for slot in range(first, count) if slot not in by_slot]
    if len(by_slot) + len(leaf_slots) != count - first:
        raise SystemExit('Fixture does not classify every legacy slot')
    renames = []
    for base in abi['names']:
        if base in methods:
            renames.append((methods[base], base))
        else:
            renames.append((int(base[len('opaque'):]), base))
    renames.sort()
    leaves = ' '.join(f'F({slot})' for slot in leaf_slots)
    header = f'''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated from {FIXTURE} by scripts/build-tb520fu-gop-display.py. Do not edit.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSSet.h>
#include <libkern/libkern.h>
#include <string.h>
struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest {{ uint32_t skipRequested, requested, skipPowered, powered; uint8_t changed; uint8_t pad[11]; }};
struct IOMFBSwapRec;
static constexpr unsigned kLegacyVsyncClients={display['vsync_clients']};
static constexpr unsigned kLegacyCurrentSwap={display['current']};
static constexpr unsigned kLegacyDefaultSurface={display['default_surface']};
static constexpr unsigned kLegacySwapInfoTime={display['swap_info_time']};
static constexpr unsigned kLegacySwapInfoHeld={display['swap_info_held']};
static constexpr unsigned kSwapBrightnessFlag={request['brightness_flag']},kSwapBrightnessNits={request['brightness_nits']};
static constexpr unsigned kRequestRect0={request['rect0']},kRequestRect1={request['rect1']},kRequestMasks={request['masks']};
static constexpr unsigned kRequestOptions={request['options']},kRequestDims={request['dims']},kRequestSurfaces={request['surfaces']};
static constexpr unsigned kRequestNext={request['next']},kRequestPrev={request['prev']},kRequestDropReasons={request['drop_reasons']};
static constexpr unsigned kRequestSwapInfoA={request['swap_info_a']},kRequestSwapInfoB={request['swap_info_b']};
static constexpr unsigned kNotifyAsyncReference={notify['async_reference']},kNotifyMask={notify['mask']},kNotifyLastTime={notify['last_time']};
#define NATIVE_LEGACY_MACOS 1
#define NATIVE_LEGACY_DYNAMIC_BINDING 1
#define NATIVE_LEGACY_CANCEL_SWAPS 1
#define NATIVE_LEGACY_DEFAULT_SURFACE 0
#define NATIVE_LEGACY_LEAVES(F) {leaves}
extern "C" void native_legacy_parent_free(void *);
extern "C" bool native_legacy_parent_start(void *,IOService *);
extern "C" void native_legacy_parent_stop(void *,IOService *);
extern "C" IOReturn native_legacy_parent_set_properties(void *,OSObject *);
extern "C" IOReturn native_legacy_parent_set_power_state(void *,unsigned long,IOService *);
extern "C" IOReturn native_legacy_parent_new_user_client(void *,task_t,void *,UInt32,IOUserClient **);
extern "C" bool native_legacy_parent_refresh_attributes(void *,uint64_t *,bool);
extern "C" void native_legacy_parent_complete_current_swap(void *);
extern "C" void native_legacy_parent_display_dimensions(void *,uint32_t *,uint32_t *);
extern "C" int native_legacy_parent_apply_state_request(void *,OriginalLegacyStateRequest *,bool);
extern "C" void native_legacy_parent_create_default_surface(void *);
extern "C" IOReturn native_legacy_parent_swap_submit(void *,IOMFBSwapRec *,IOUserClient *,uint32_t *);
'''
    for _, base in renames:
        header += f'#define {base} {abi["names"][base][0]}\n'
    header += f'''class IOMobileFramebufferLegacy : public IOService {{
protected:
 IOMobileFramebufferLegacy(const OSMetaClass *meta) : IOService(meta) {{}}
 ~IOMobileFramebufferLegacy() override = default;
public:
 unsigned char originalPrivate[{int(abi['instance_size'], 16)}-sizeof(IOService)];
 void installBootDimensions(uint32_t width,uint32_t height) {{
  memcpy(reinterpret_cast<unsigned char *>(this)+{display['width']},&width,4);
  memcpy(reinterpret_cast<unsigned char *>(this)+{display['height']},&height,4);
 }}
 const OriginalLegacySwapRequest *pendingSwapRequest() const {{
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+{display['head']},sizeof(request));
  return request;
 }}
 const OriginalLegacySwapRequest *queuedAfter(const OriginalLegacySwapRequest *request) const {{
  if(!request)return nullptr;
  const OriginalLegacySwapRequest *next=nullptr;
  memcpy(&next,reinterpret_cast<const unsigned char *>(request)+kRequestNext,sizeof(next));
  return next;
 }}
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+{display['current']},8);memcpy(&head,self+{display['head']},8);memcpy(&tail,self+{display['tail']},8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+{request['next']},8);memcpy(&previous,bytes+{request['prev']},8);
  if(previous!=self+{display['head']})return false;
  if(next) {{
   const void *link=self+{display['head']};
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+{request['prev']},&link,8);
  }} else if(tail!=bytes+{request['next']})return false;
  memcpy(self+{display['current']},&request,8);
  if(next) {{memcpy(self+{display['head']},&next,8);}}
  else {{const void *empty=nullptr,*emptyTail=self+{display['head']};memcpy(self+{display['head']},&empty,8);memcpy(self+{display['tail']},&emptyTail,8);}}
  return true;
 }}
'''
    for slot in range(first, count):
        if slot in by_slot:
            prototype = prototypes[by_slot[slot]].replace('=0', '').strip()
            header += f' virtual {prototype}=0;\n'
        else:
            header += f' virtual __attribute__((noreturn)) void opaque{slot}()=0;\n'
    header += f'}};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)=={int(abi["instance_size"], 16)},"Actual original instance extent");\n'
    path.write_text(header)


def generate_traits(path, abi, owned_slots, ioservice_slots):
    offsets = (('SURFACE_DESCRIPTOR', 0x30, 8), ('SURFACE_WIDTH', 0x58, 8),
               ('SURFACE_HEIGHT', 0x60, 8), ('SURFACE_STRIDE', 0x68, 8),
               ('SURFACE_FORMAT', 0x80, 4), ('SURFACE_PLANES', 0x98, 4))
    lines = [
        '// SPDX-License-Identifier: BSD-2-Clause-Patent',
        f'// Generated from {FIXTURE} by scripts/build-tb520fu-gop-display.py. Do not edit.',
        '#pragma once',
        f'#define TB520FU_GOP_INSTANCE_SIZE 0x{int(abi["instance_size"], 16):x}u',
        f'#define TB520FU_GOP_BASE_SLOTS {abi["base_slots"]}u',
        f'#define TB520FU_GOP_SLOT_COUNT {len(abi["slots"])}u',
        f'#define TB520FU_GOP_METACLASS_VA 0x{int(abi["bindings"]["__ZN25IOMobileFramebufferLegacy10gMetaClassE"], 16):x}ull',
        f'#define TB520FU_GOP_VTABLE_VA 0x{int(abi["vtable"], 16):x}ull',
        f'#define TB520FU_GOP_OWNED_COUNT {len(owned_slots)}u',
        f'#define TB520FU_GOP_SLOT_SWAP_SUBMIT {abi["methods"]["swap_submit"]}u',
        f'#define TB520FU_GOP_SLOT_GETDISPLAYDIMENSIONS {abi["methods"]["getDisplayDimensions"]}u',
        f'#define TB520FU_GOP_SLOT_COMPLETECURRENTSWAP {abi["methods"]["completeCurrentSwap"]}u',
        f'#define TB520FU_GOP_SLOT_CREATEDEFAULTFBSURFACE {abi["methods"]["create_default_fb_surface"]}u',
        f'#define TB520FU_GOP_SLOT_GETREFRESHATTRIBUTES {abi["methods"]["getRefreshAttributes"]}u',
        f'#define TB520FU_GOP_SLOT_APPLYSTATEREQUEST {abi["methods"]["applyStateRequest"]}u',
        *(f'#define TB520FU_GOP_SLOT_{name.upper()} {slot}u' for name, slot in sorted(ioservice_slots.items())),
        *(f'#define TB520FU_GOP_{name} 0x{off:x}u\n#define TB520FU_GOP_{name}_WIDTH {width}u'
          for name, off, width in offsets),
        '#ifdef __cplusplus',
        'extern "C" {',
        '#endif',
        f'extern const unsigned tb520fu_gop_owned_slots[{len(owned_slots)}];',
        f'extern const unsigned short tb520fu_gop_slot_diversity[{len(abi["slots"])}];',
        '#ifdef __cplusplus',
        '}',
        '#endif',
        '',
    ]
    path.write_text('\n'.join(lines))

    source = [
        '// SPDX-License-Identifier: BSD-2-Clause-Patent',
        f'// Generated from {FIXTURE} by scripts/build-tb520fu-gop-display.py. Do not edit.',
        '#include "GopDisplayTraits.h"',
        f'const unsigned tb520fu_gop_owned_slots[{len(owned_slots)}] = {{',
        '    ' + ', '.join(str(slot) for slot in owned_slots),
        '};',
        f'const unsigned short tb520fu_gop_slot_diversity[{len(abi["slots"])}] = {{',
    ]
    values = [int(diversity, 16) for _, diversity in abi['slots']]
    for start in range(0, len(values), 16):
        source.append('    ' + ', '.join(f'0x{v:04x}u' for v in values[start:start + 16]) + ',')
    source.extend(['};', ''])
    path.with_suffix('.c').write_text('\n'.join(source))


def transform_display(source):
    macro = 'OSDefineMetaClassAndStructors(NativeLegacyDisplay,IOMobileFramebufferLegacy)'
    if source.count(macro) != 1:
        raise SystemExit('NativeLegacyDisplay.cpp metaclass macro changed')
    binding = '''extern "C" const OSMetaClass *native_tb520fu_legacy_parent(void);
extern "C" void native_tb520fu_gop_adopt(void *object);
NativeLegacyDisplay::MetaClass NativeLegacyDisplay::gMetaClass;
const OSMetaClass * const NativeLegacyDisplay::metaClass = &NativeLegacyDisplay::gMetaClass;
const OSMetaClass * const NativeLegacyDisplay::superClass = &IOService::gMetaClass;
NativeLegacyDisplay::NativeLegacyDisplay(const OSMetaClass *meta) : IOMobileFramebufferLegacy(meta) {}
NativeLegacyDisplay::~NativeLegacyDisplay() {}
const OSMetaClass *NativeLegacyDisplay::getMetaClass() const { return &gMetaClass; }
NativeLegacyDisplay::MetaClass::MetaClass()
    : OSMetaClass("NativeLegacyDisplay", native_tb520fu_legacy_parent(), sizeof(NativeLegacyDisplay)) {}
OSDefineBasicStructors(NativeLegacyDisplay, IOMobileFramebufferLegacy)
OSDefineOperatorMethods(NativeLegacyDisplay)'''
    source = source.replace(macro, binding, 1)

    allocate = 'IOService *native_legacy_display_allocate(void) {return new NativeLegacyDisplay;}'
    if source.count(allocate) != 1:
        raise SystemExit('NativeLegacyDisplay.cpp allocation entry changed')
    source = source.replace(
        allocate,
        'IOService *native_legacy_display_allocate(void) {NativeLegacyDisplay *display=new NativeLegacyDisplay;'
        'if(display)native_tb520fu_gop_adopt(display);return display;}',
        1,
    )

    # Route qualified IOMobileFramebufferLegacy:: superclass calls through the live adopted vtable.
    # Also remove duplicate native_legacy_request_layout definition or keep clean; every qualified
    # parent call must disappear so zero original family symbols are referenced.
    replacements = (
        ('IOMobileFramebufferLegacy::free()', 'native_legacy_parent_free(this)'),
        ('IOMobileFramebufferLegacy::stop(provider)', 'native_legacy_parent_stop(this,provider)'),
        ('IOMobileFramebufferLegacy::start(provider)', 'native_legacy_parent_start(this,provider)'),
        ('IOMobileFramebufferLegacy::setProperties(properties)', 'native_legacy_parent_set_properties(this,properties)'),
        ('IOMobileFramebufferLegacy::setPowerState(ordinal,device)', 'native_legacy_parent_set_power_state(this,ordinal,device)'),
        ('IOMobileFramebufferLegacy::getRefreshAttributes(words,fixed)', 'native_legacy_parent_refresh_attributes(this,words,fixed)'),
        ('IOMobileFramebufferLegacy::completeCurrentSwap()', 'native_legacy_parent_complete_current_swap(this)'),
        ('IOMobileFramebufferLegacy::newUserClient(task,security,type,client)', 'native_legacy_parent_new_user_client(this,task,security,type,client)'),
    )
    for before, after in replacements:
        if before not in source:
            raise SystemExit(f'NativeLegacyDisplay.cpp lost expected superclass call: {before}')
        source = source.replace(before, after)

    # Forward inherited IOMobileFramebufferLegacy virtuals to the live adopted vtable,
    # and answer getDigitalModeBlock(65) for macOS WindowServer display mode queries.
    leaf_anchor = '#define LEAF(n)'
    if source.count(leaf_anchor) != 1:
        raise SystemExit('NativeLegacyDisplay.cpp leaf anchor changed')
    forwarders = '''    void getDisplayDimensions(uint32_t *width,uint32_t *height) override { native_legacy_parent_display_dimensions(this,width,height); }
    void completeCurrentSwap() override { native_legacy_parent_complete_current_swap(this); }
    int applyStateRequest(OriginalLegacyStateRequest *request,bool powered) override { return native_legacy_parent_apply_state_request(this,request,powered); }
    void create_default_fb_surface() override { native_legacy_parent_create_default_surface(this); }
    IOReturn swap_submit(IOMFBSwapRec *record,IOUserClient *client,uint32_t *result) override { return native_legacy_parent_swap_submit(this,record,client,result); }
    IOReturn getDigitalModeBlock(task_t,uint32_t block,uint32_t offset,const uint64_t *,uint32_t parameterCount,uint8_t *output,size_t length) const override {
        if(block!=65)return kIOReturnUnsupported;
        uint32_t mode[11]={0,kDisplayColorID,kDisplayTimingID};
        if(offset!=0 || parameterCount!=0 || !output || length!=sizeof(mode))return kIOReturnBadArgument;
        if(!primary || !bootMapping)return kIOReturnNotReady;
        memcpy(output,mode,sizeof(mode));
        return kIOReturnSuccess;
    }
'''
    source = source.replace(leaf_anchor, forwarders + leaf_anchor, 1)

    # IOMobileFramebufferLegacy::start() on macOS does not call startHardware(); invoke it once
    # after parent start so bootMapping/primary are initialized before the PM gate.
    start_anchor = '    bool startDisplay(IOService *provider) {\n        if(!native_legacy_parent_start(this,provider))return false;\n'
    if source.count(start_anchor) != 1:
        raise SystemExit('NativeLegacyDisplay.cpp startDisplay anchor changed')
    source = source.replace(
        start_anchor,
        start_anchor +
        '        if(!bootMapping && !startHardware())return false;\n'
        '        if(primary)native_legacy_set_refresh_properties(this);\n',
        1,
    )

    # Use write-combining mapping for the GOP framebuffer (significant CPU copy speedup on SM8650).
    map_anchor = 'IOMemoryMap *mapping=provider->mapDeviceMemoryWithIndex(0,kIOMapInhibitCache);'
    if source.count(map_anchor) != 1:
        raise SystemExit('NativeLegacyDisplay.cpp GOP mapDeviceMemoryWithIndex anchor changed')
    source = source.replace(
        map_anchor,
        'IOMemoryMap *mapping=provider->mapDeviceMemoryWithIndex(0,kIOMapWriteCombineCache);',
        1,
    )
    return source


def compile_command(record, source, output, includes, extra):
    arguments = record['arguments']
    command = [arguments[0]]
    for inc in includes:
        command.extend(['-I', str(inc)])
    index = 1
    replaced = False
    while index < len(arguments):
        value = arguments[index]
        if value == record['file']:
            command.append(str(source))
            replaced = True
        elif value == '-o':
            command.extend(['-o', str(output)])
            index += 1
        elif value in ('-MF', '-MT', '-MQ', '-MJ'):
            index += 1
        elif value in ('-MD', '-MMD', '-MP'):
            pass
        elif value == '-Xclang' and index + 1 < len(arguments) and arguments[index + 1].startswith('-W'):
            index += 1
        elif not value.startswith('-W'):
            command.append(value)
        index += 1
    if not replaced:
        raise SystemExit(f'Compile record missing source argument for {source.name}')
    command += ['-Wall', '-Wextra', '-Wno-unused-parameter', '-mgeneral-regs-only']
    if source.suffix != '.c':
        command += ['-Wno-c99-designator', '-Wno-reorder-init-list',
                    '-Wno-deprecated-enum-enum-conversion', '-Wno-unnecessary-virtual-specifier']
    command += list(extra)
    return command


def main():
    device = Path(os.environ['UNIXNU_DEVICE']).resolve()
    tree = Path.cwd().resolve()
    target = load_helper('kernel_target', tree / 'scripts/kernel_target.py')

    gop_dir = (tree / 'drivers/GopFramebuffer').resolve()
    abi = json.loads((device / 'scripts' / FIXTURE).read_text())

    out_dir = tree / 'build/tb520fu-gop-display'
    out_dir.mkdir(parents=True, exist_ok=True)
    archive = out_dir / 'libTb520fuGopDisplay.a'
    archive.unlink(missing_ok=True)

    records = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    cpp_rec = json.loads((records / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json').read_text().strip().rstrip(','))
    c_rec = json.loads((records / 'osfmk/DEVELOPMENT/startup.o.json').read_text().strip().rstrip(','))

    osx = out_dir / 'macos-target.h'
    osx.write_text('#include <TargetConditionals.h>\n#undef TARGET_OS_OSX\n#define TARGET_OS_OSX 1\n')

    generate_abi_header(out_dir / 'OriginalLegacyFramebufferABI.h', abi)
    gen_display = out_dir / 'NativeLegacyDisplay.cpp'
    gen_display.write_text(transform_display((gop_dir / 'NativeLegacyDisplay.cpp').read_text()))

    includes = [out_dir, gop_dir, device / 'package', tree / 'build/storage-abi/include',
                tree / '.cache/xnu-work/osfmk', tree / '.cache/xnu-work/libkern']
    display_flags = ['-include', str(osx), '-DNATIVE_LEGACY_MACOS=1']
    display_obj = out_dir / 'NativeLegacyDisplay.o'
    cmd = compile_command(cpp_rec, gen_display, display_obj, includes, display_flags)
    res = subprocess.run(cmd, cwd=cpp_rec['directory'], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out_dir / 'NativeLegacyDisplay.log').write_text(res.stdout)
    if res.returncode:
        raise SystemExit(f'Compile failed for NativeLegacyDisplay.cpp:\n{res.stdout[-6000:]}')
    target.check_object(display_obj.read_bytes(), 'NativeLegacyDisplay.cpp')

    # Audit the compiled vtable against the 26C5035r fixture
    raw = display_obj.read_bytes()
    sections, symbols = object_layout(raw)
    vtable = object_vtable(raw, sections, symbols, '__ZTV19NativeLegacyDisplay', len(abi['slots']))
    owned, ioservice = [], {}
    owned_labels = {abi['names'][name][0] if name in abi['names'] else name for name in abi['methods']}
    for slot in range(abi['base_slots'], len(abi['slots'])):
        sym, div = vtable.get(slot, ('', 0))
        label = demangled_label(sym)
        if not label:
            raise SystemExit(f'Slot {slot} is not a NativeLegacyDisplay method: {sym}')
        expected_div = int(abi['slots'][slot][1], 16)
        if slot not in REBOUND_SLOTS and div != expected_div:
            raise SystemExit(f'Slot {slot} ({label}) PAC diversity {div:#06x} != expected {expected_div:#06x}')
        if label in owned_labels:
            owned.append(slot)
    if len(owned) != len(abi['methods']):
        raise SystemExit(f'Expected {len(abi["methods"])} owned legacy slots, got {len(owned)}: {owned}')
    for slot in range(abi['base_slots']):
        sym, div = vtable.get(slot, ('', 0))
        label = demangled_label(sym)
        if label in IOSERVICE_SLOTS:
            expected_div = int(abi['slots'][slot][1], 16)
            if div != expected_div:
                raise SystemExit(f'IOService slot {slot} ({label}) PAC diversity {div:#06x} != expected {expected_div:#06x}')
            ioservice[label] = slot
    missing = set(IOSERVICE_SLOTS) - set(ioservice)
    if missing:
        raise SystemExit(f'Missing expected IOService vtable overrides: {sorted(missing)}')

    display_late = out_dir / 'NativeLegacyDisplay.late.o'
    defer_constructor(display_obj, display_late, '__GLOBAL__sub_I_NativeLegacyDisplay.cpp')
    target.check_object(display_late.read_bytes(), 'NativeLegacyDisplay.late.o')

    traits_h = out_dir / 'GopDisplayTraits.h'
    generate_traits(traits_h, abi, sorted(owned), ioservice)

    objects = [display_late]
    for src, rec, extra in (
        (traits_h.with_suffix('.c'), c_rec, []),
        (device / 'package/GopDisplayStart.cpp', cpp_rec, ['-include', str(osx)]),
        (device / 'package/GopDisplaySupport.cpp', cpp_rec, ['-include', str(osx)]),
    ):
        obj = out_dir / (src.stem + '.o')
        c = compile_command(rec, src, obj, includes, extra)
        r = subprocess.run(c, cwd=rec['directory'], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (out_dir / f'{src.stem}.log').write_text(r.stdout)
        if r.returncode:
            raise SystemExit(f'Compile failed for {src.name}:\n{r.stdout[-6000:]}')
        target.check_object(obj.read_bytes(), src.name)
        objects.append(obj)

    undef = subprocess.check_output(['xcrun', 'nm', '-gU', *map(str, objects)], text=True)
    for forbidden in ('IOMobileFramebufferLegacy', 'IOMobileFramebuffer', 'IOAVElement'):
        if forbidden in undef:
            raise SystemExit(f'Archive references original family symbol: {forbidden}')

    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(archive), *[str(o) for o in objects]], check=True)
    digest = sha(archive)
    (out_dir / 'report.json').write_text(json.dumps({
        'archive': str(archive),
        'archive_sha256': digest,
        'owned_slots': sorted(owned),
        'ioservice_slots': ioservice,
        'objects_sha256': {o.name: sha(o) for o in objects},
    }, indent=2) + '\n')

    link_target = records / 'mach.development.bcm2837.unstripped.noctf'
    stamp = records / '.tb520fu-gop-display-link-input.json'
    stamp_text = json.dumps({'archive_sha256': digest}, indent=2) + '\n'
    if not stamp.is_file() or stamp.read_text() != stamp_text:
        link_target.unlink(missing_ok=True)
        with tempfile.NamedTemporaryFile(mode='w', dir=records, prefix=stamp.name + '.', delete=False) as tf:
            tmp = Path(tf.name)
            tf.write(stamp_text)
        os.replace(tmp, stamp)
    print(f'== wrote {archive} ({archive.stat().st_size} bytes, {len(owned)} legacy + {len(ioservice)} base slots, {digest[:12]})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
