set -eu
# 1. Build FERRICUS.SYS (Win98 SE WDM 1.0 kernel driver, Pentium-safe, with .reloc)
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -I/usr/i686-w64-mingw32/include/ddk \
  -shared -Wl,--entry,_DriverEntry@8 -Wl,--subsystem,native \
  -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
  -s ferricus.c -lntoskrnl -o FERRICUS.SYS

# 2. Build FERRICUS.PDR (Win98 SE IOS Port Driver LE VxD)
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -c ferricpd_entry.S -o ferricpd_entry.o
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -c ferricpd.c -o ferricpd.o
i686-w64-mingw32-gcc -nostdlib -shared -T ferricpd.ld \
  -Wl,--entry,_ferr_control -Wl,--image-base,0x10000 \
  -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
  ferricpd_entry.o ferricpd.o -o ferricpd.pe
python3 pe2vxd.py ferricpd.pe FERRICUS.PDR FERRICPD

# 2b. Build FERRICFS.VXD (Win98 SE static IFSMGR RO FSD for NTFS + exFAT)
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra -Wno-unused-function \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -c ferricfs_entry.S -o ferricfs_entry.o
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra -Wno-unused-function \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -c ferricfs.c -o ferricfs.o
i686-w64-mingw32-ld -T ferricfs.ld --image-base 0x10000 --dynamicbase --nxcompat \
  -e _ferricfs_control ferricfs_entry.o ferricfs.o -o ferricfs.pe
python3 pe2vxd.py --static ferricfs.pe FERRICFS.VXD FERRICFS

# 3. Build USBTEST.EXE and FEXFAT.EXE (Win98 console tools, 0 MSVCRT, OS/Subsys 4.0)
i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -Wl,--entry,_start@0 -Wl,--subsystem,console \
  -s usbtest.c -lkernel32 -luser32 -o USBTEST.EXE

i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -Wl,--entry,_start@0 -Wl,--subsystem,console \
  -s fexfat.c -lkernel32 -luser32 -o FEXFAT.EXE

i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -Wl,--entry,_start@0 -Wl,--subsystem,console \
  -s fntfs.c -lkernel32 -luser32 -o FNTFS.EXE

i686-w64-mingw32-gcc -march=pentium -Os -Wall -Wextra -Wno-unused-function \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
  -nostdlib -Wl,--entry,_start@0 -Wl,--subsystem,console \
  -s fsdiag.c -lkernel32 -luser32 -o FSDIAG.EXE

# 4. Normalize PE headers (Win98 OS/Subsys 4.0, clear IMAGE_FILE_DLL on .SYS, compute PE checksum)
python3 - <<'PY'
import struct

def pe_checksum(data, csum_off):
    s = 0
    for i in range(0, len(data), 2):
        if i == csum_off or i == csum_off + 2:
            continue
        w = data[i] | ((data[i + 1] if i + 1 < len(data) else 0) << 8)
        s += w
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return s + len(data)

b = bytearray(open('FERRICUS.SYS', 'rb').read())
pe = struct.unpack_from('<I', b, 60)[0]
ch = struct.unpack_from('<H', b, pe + 22)[0]
struct.pack_into('<H', b, pe + 22, (ch & ~0x2000) | 0x0002)
opt = pe + 24
assert b[opt:opt+2] == b'\x0b\x01'
for off in (40, 48):
    struct.pack_into('<HH', b, opt + off, 4, 0)
struct.pack_into('<H', b, opt + 70, 0)
struct.pack_into('<I', b, opt + 64, pe_checksum(b, opt + 64))
open('FERRICUS.SYS', 'wb').write(b)

for exe in ('USBTEST.EXE', 'FEXFAT.EXE', 'FNTFS.EXE', 'FSDIAG.EXE'):
    b = bytearray(open(exe, 'rb').read())
    pe = struct.unpack_from('<I', b, 60)[0]
    opt = pe + 24
    assert b[opt:opt+2] == b'\x0b\x01'
    for off in (40, 48):
        struct.pack_into('<HH', b, opt + off, 4, 0)
    struct.pack_into('<H', b, opt + 70, 0)
    struct.pack_into('<II', b, opt + 72, 262144, 4096)
    open(exe, 'wb').write(b)
PY
