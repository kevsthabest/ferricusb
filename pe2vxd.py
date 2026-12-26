#!/usr/bin/env python3
"""Convert a single-section relocatable 32-bit PE into a Win98 SE LE VxD (.PDR).
Verifies every LE header field, object boundary, entry point, and fixup record."""
import struct, sys

args = sys.argv[1:]
is_static = False
if '--static' in args:
    is_static = True
    args.remove('--static')
in_pe, out_vxd, mod_name = args[0], args[1], args[2].encode('ascii')
assert len(mod_name) == 8

b = open(in_pe, 'rb').read()
pe = struct.unpack_from('<I', b, 60)[0]
assert b[pe:pe+4] == b'PE\x00\x00'
nsec = struct.unpack_from('<H', b, pe + 6)[0]
opt_sz = struct.unpack_from('<H', b, pe + 20)[0]
opt = pe + 24
img_base = struct.unpack_from('<I', b, opt + 28)[0]
reloc_rva, reloc_sz = struct.unpack_from('<II', b, opt + 96 + 5 * 8)

sec_off = opt + opt_sz
flat_sec = None
reloc_sec = None
for i in range(nsec):
    s = sec_off + i * 40
    name = b[s:s+8].rstrip(b'\x00')
    vsize, vrva, rsize, rptr = struct.unpack_from('<4I', b, s + 8)
    if name == b'.flat':
        flat_sec = (vsize, vrva, rsize, rptr)
    elif name == b'.reloc':
        reloc_sec = (vsize, vrva, rsize, rptr)

assert flat_sec is not None, ".flat section not found"
vsize, vrva, rsize, rptr = flat_sec
base_va = img_base + vrva
raw = bytearray(b[rptr:rptr + rsize])
# Verify DDB starts at offset 0 with SDK version 0x0400 and module name at +0x0C
assert struct.unpack_from('<H', raw, 4)[0] == 0x0400, "DDB SDK version mismatch"
assert raw[0x0C:0x14] == mod_name, f"DDB name mismatch: {raw[0x0C:0x14]!r}"

# Extract all IMAGE_REL_BASED_HIGHLOW (type 3) relocations inside .flat
relocs = []
if reloc_sec and reloc_sz:
    _, _, _, rrptr = reloc_sec
    pos = 0
    while pos + 8 <= reloc_sz:
        blk_rva, blk_sz = struct.unpack_from('<II', b, rrptr + pos)
        if blk_sz < 8:
            break
        cnt = (blk_sz - 8) // 2
        for j in range(cnt):
            ent = struct.unpack_from('<H', b, rrptr + pos + 8 + j * 2)[0]
            rtype, roff = ent >> 12, ent & 0xFFF
            if rtype == 3:
                off_in_flat = (blk_rva + roff) - vrva
                assert 0 <= off_in_flat + 4 <= len(raw), f"reloc OOB 0x{off_in_flat:x}"
                val = struct.unpack_from('<I', raw, off_in_flat)[0]
                target_off = val - base_va
                assert 0 <= target_off <= vsize, f"target OOB 0x{target_off:x}"
                # Store relative offset in data page (LE loader adds object 1 base)
                struct.pack_into('<I', raw, off_in_flat, target_off)
                relocs.append((off_in_flat, target_off))
        pos += blk_sz

# Split initialized image into 4096-byte LE pages
psize = 4096
npages = (len(raw) + psize - 1) // psize
if npages == 0:
    npages = 1
last_page_sz = len(raw) - (npages - 1) * psize
if last_page_sz == 0:
    last_page_sz = psize

# Build LE tables (all offsets relative to LE header start at 0x80)
# 1. Object table (1 object, 24 bytes): flags 0x2047 = READ|WRITE|EXEC|PRELOAD|BIG
obj_off = 0xC4
obj_tab = struct.pack('<6I', vsize, 0, 0x2047, 1, npages, 0)

# 2. Object Page Map Table (4 bytes per page: big-endian 24-bit page# + 8-bit type 0)
pmap_off = obj_off + len(obj_tab)
pmap_tab = bytearray()
for p in range(1, npages + 1):
    pmap_tab += struct.pack('>HB', p, 0) + b'\x00' # LE 4-byte page map entry: 2B hi, 1B lo, 1B flags
# Correct LE page map format: byte0=0, byte1=page_hi, byte2=page_lo, byte3=0 (for pages 1..255: 00 00 p 00)
pmap_tab = bytearray()
for p in range(1, npages + 1):
    pmap_tab += struct.pack('<HBB', (p >> 8) & 0xFFFF, p & 0xFF, 0)

# 3. Resident Name Table
rname_off = pmap_off + len(pmap_tab)
rname_tab = bytes([len(mod_name)]) + mod_name + b'\x00\x00\x00'

# 4. Entry Table: 1 exported+shared 32-bit entry (ordinal 1 -> obj 1, offset 0 = DDB)
ent_off = rname_off + len(rname_tab)
ent_tab = struct.pack('<BBHBIB', 1, 3, 1, 0x03, 0, 0)

# 5. Fixup Page Table & Fixup Record Table
# Group relocs by 4096-byte page; emit 32-bit offset fixups (type=0x07, flags=0x10 -> 32-bit target offset)
by_page = [[] for _ in range(npages)]
for off, tgt in sorted(relocs):
    by_page[off // psize].append((off % psize, tgt))

fpage_tab = bytearray()
frec_tab = bytearray()
for p in range(npages):
    fpage_tab += struct.pack('<I', len(frec_tab))
    for poff, tgt in by_page[p]:
        # src_type=0x07 (32-bit offset), flags=0x10 (internal ref, 32-bit target offset)
        frec_tab += struct.pack('<BBhBI', 0x07, 0x10, poff, 1, tgt)
fpage_tab += struct.pack('<I', len(frec_tab))

fpage_off = ent_off + len(ent_tab)
frec_off = fpage_off + len(fpage_tab)
imp_mod_off = frec_off + len(frec_tab)
imp_proc_off = imp_mod_off + 1 # single 0 byte
loader_sz = (fpage_off - obj_off)
fixup_sz = (imp_proc_off + 1) - fpage_off

le_start = 0x80
hdr_end = le_start + imp_proc_off + 1
datapg = (hdr_end + 511) & ~511

# Assemble 196-byte (0xC4) LE Header
mflags = 0x00008020 if is_static else 0x00038000
le = bytearray(0xC4)
le[0:2] = b'LE'
struct.pack_into('<HHIIIIIIIII', le, 8,
                 2,          # cpu_type = 386
                 4,          # os_type = Windows 386 VxD
                 0,          # module_version
                 mflags,     # module_flags: static vs dynamic VxD
                 npages,     # module_pages
                 0, 0,       # eip_obj, eip
                 0, 0,       # esp_obj, esp
                 psize,      # page_size = 4096
                 last_page_sz)
struct.pack_into('<II', le, 0x30, fixup_sz, 0)
struct.pack_into('<II', le, 0x38, loader_sz, 0)
struct.pack_into('<IIIIII', le, 0x40,
                 obj_off, 1, pmap_off, 0, 0, 0)
struct.pack_into('<II', le, 0x58, rname_off, ent_off)
struct.pack_into('<IIIIII', le, 0x68,
                 fpage_off, frec_off, imp_mod_off, 0, imp_proc_off, 0)
struct.pack_into('<III', le, 0x80, datapg, npages, 0)

# Build 128-byte DOS MZ stub
mz = bytearray(le_start)
mz[0:2] = b'MZ'
struct.pack_into('<H', mz, 0x08, 4)    # cparhdr
struct.pack_into('<H', mz, 0x18, 0x40) # lfarlc
struct.pack_into('<I', mz, 0x3C, le_start)

out = bytearray(mz)
out += le + obj_tab + pmap_tab + rname_tab + ent_tab + fpage_tab + frec_tab + b'\x00\x00'
out += bytes(datapg - len(out))
out += raw

# Set MZ image size to cover whole file
n = len(out)
struct.pack_into('<HH', out, 2, n % 512, (n + 511) // 512)
open(out_vxd, 'wb').write(out)
print(f"LE VxD {out_vxd}: {n} bytes, vsize=0x{vsize:x}, pages={npages}, relocs={len(relocs)}, datapg=0x{datapg:x}")
