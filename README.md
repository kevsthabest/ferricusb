# FerricUSB

Minimal, self-contained native **USB Mass Storage (Bulk-Only Transport)** driver for **Windows 98 SE**.

FerricUSB sits cleanly on top of Windows 98 SE's existing USB stack (works on both Microsoft OHCI `USBD.SYS` / `OPENHCI.SYS` and NEC EHCI `NUSBD.SYS` / `NEHCD.SYS`) and leaves every stock Win98 system file (`VMM32.VXD`, `OPENHCI.SYS`, `USBD.SYS`, `USBHUB.SYS`, `EXPLORER.EXE`, `SYSTRAY.EXE`) completely untouched.

## Components

- **`FERRICUS.SYS`** (`ferricus.c`) — Minimal Win98 SE WDM 1.0 USB Bulk-Only Mass Storage (`USB\CLASS_08&SUBCLASS_06&PROT_50`) driver:
  - Imports **only `ntoskrnl.exe`** (20 verified Win98 WDM 1.0 exports; zero `USBD.SYS`, `NUSBD.SYS`, `HAL.dll`, or `MSVCRT` imports).
  - Parses USB Configuration Descriptors and builds `URB_FUNCTION_SELECT_CONFIGURATION` directly.
  - Implements BOT 1.0 (CBW → Data → CSW), endpoint STALL reset, Bulk-Only Mass Storage Reset recovery, SCSI `INQUIRY` / `TEST UNIT READY` / `REQUEST SENSE` / `READ CAPACITY(10)` / `READ(10)` / `WRITE(10)`, and clean surprise-removal teardown.
  - Executes `IOS` block I/O asynchronously via `ExQueueWorkItem` at `PASSIVE_LEVEL`, supporting both flat buffers and Win9x logical scatter-gather lists (`{sector_count, linear_ptr}`).
- **`FERRICUS.PDR`** (`ferricpd.c`, `ferricpd_entry.S`, `ferricpd.ld`, `pe2vxd.py`) — 2.5 KiB Win98 SE LE VxD IOS Port Driver:
  - Installed into `C:\WINDOWS\SYSTEM\IOSUBSYS\FERRICUS.PDR` so `IOS.VXD` / `DISKTSD.VXD` / `VOLTRACK.VXD` assign a native 32-bit removable Explorer drive letter (FAT16/FAT32).
  - Bridges to `FERRICUS.SYS` in Ring 0 via `VMM Get_DDB("FERRICPD")` (`0x00010146`) → `DDB_Reference_Data`.
- **`FERRICFS.VXD`** (`ferricfs.c`, `ferricfs_entry.S`, `ferricfs.ld`) — Static Win98 SE `IFSMGR` Installable File System Driver (LE VxD) for **read-only NTFS and exFAT**:
  - Mounts NTFS and exFAT volumes on any IOS block device (USB sticks via `FERRICUS.PDR`, fixed/removable disks) directly as native Windows 98 Explorer drive letters (`E:\`, etc.).
  - Registers after `VFAT`, so FAT12/16/32 volumes (`C:\`, etc.) are untouched; strictly read-only (`E_WRPROT` on all writes/deletes/renames).
- **`FERRICUS.INF`** — Win98 SE INF matching `USB\CLASS_08&SUBCLASS_06&PROT_50`.
- **`USBTEST.EXE`** (`usbtest.c`) — 100% read-only Win98 console validator that probes USB/SCSI info and reads LBA 0 (MBR).
- **`FNTFS.EXE`** (`fntfs.c`, `ntfs_core.h`) & **`FEXFAT.EXE`** (`fexfat.c`, `exfat_core.h`) — Standalone read-only NTFS and exFAT CLI tools (`info`, `ls`, `get`, `diag`).

## Building from Source (Linux)

Requires `gcc-mingw-w64-i686` (`i686-w64-mingw32-gcc`) and `python3`:

```bash
bash build.sh
gcc -fsanitize=address,undefined -Wall -Wextra -O1 proto_test.c -o proto_test && ./proto_test
gcc -fsanitize=address,undefined -Wall -Wextra -O1 exfat_test.c -o exfat_test && ./exfat_test
gcc -fsanitize=address,undefined -Wall -Wextra -O1 ntfs_test.c -o ntfs_test && ./ntfs_test
```

All Win98 binaries are built with `-march=pentium -nostdlib` (0 SSE/CMOV instructions, 0 `MSVCRT.DLL`, PE `OS=4.0` / `Subsys=4.0`).

## Installation on Windows 98 SE

### USB Mass Storage (`FERRICUS.SYS` + `FERRICUS.PDR`)
1. Extract `FERRICUS.SYS`, `FERRICUS.PDR`, `FERRICUS.INF`, `USBTEST.EXE`, `FNTFS.EXE`, and `FEXFAT.EXE` to a folder (e.g. `C:\FUSB`).
2. Plug in a USB flash drive. In Device Manager, choose **Update Driver → Have Disk** and select `C:\FUSB\FERRICUS.INF`.
3. Reboot once so `IOS.VXD` loads `C:\WINDOWS\SYSTEM\IOSUBSYS\FERRICUS.PDR` at boot.

### Native NTFS & exFAT Drive Letters (`FERRICFS.VXD`, Read-Only)
1. Copy `FERRICFS.VXD` to `C:\WINDOWS\SYSTEM\FERRICFS.VXD`.
2. Add one line under `[386Enh]` in `C:\WINDOWS\SYSTEM.INI`:
   ```ini
   device=FERRICFS.VXD
   ```
3. Reboot. Any NTFS or exFAT USB stick (or disk) will mount read-only as a native Explorer drive letter.

**Safe uninstall / rollback:** comment out `;device=FERRICFS.VXD` in `C:\WINDOWS\SYSTEM.INI` (works from DOS or Safe Mode), delete `C:\WINDOWS\SYSTEM\FERRICFS.VXD` and `C:\WINDOWS\SYSTEM\IOSUBSYS\FERRICUS.PDR`, and remove the device in Device Manager.
