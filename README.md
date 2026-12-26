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
- **`FERRICUS.INF`** — Win98 SE INF matching `USB\CLASS_08&SUBCLASS_06&PROT_50`.
- **`USBTEST.EXE`** (`usbtest.c`) — 100% read-only Win98 console validator that probes USB/SCSI info and reads LBA 0 (MBR).

## Building from Source (Linux)

Requires `gcc-mingw-w64-i686` (`i686-w64-mingw32-gcc`) and `python3`:

```bash
bash build.sh
gcc -fsanitize=address,undefined -Wall -Wextra -O1 proto_test.c -o proto_test && ./proto_test
```

All Win98 binaries are built with `-march=pentium -nostdlib` (0 SSE/CMOV instructions, 0 `MSVCRT.DLL`, PE `OS=4.0` / `Subsys=4.0`).

## Installation on Windows 98 SE

1. Extract `FERRICUS.SYS`, `FERRICUS.PDR`, `FERRICUS.INF`, and `USBTEST.EXE` to a folder (e.g. `C:\FUSB`).
2. Plug in a test FAT16/FAT32 USB flash drive.
3. In Device Manager, choose **Update Driver → Have Disk** and select `C:\FUSB\FERRICUS.INF`.
4. Reboot once so `IOS.VXD` loads `C:\WINDOWS\SYSTEM\IOSUBSYS\FERRICUS.PDR` at boot and assigns the removable drive letter.
5. Run `C:\FUSB\USBTEST.EXE` to verify USB/SCSI probe and LBA 0 MBR, then access the removable drive letter in Explorer.

**Safe uninstall:** delete `C:\WINDOWS\SYSTEM\IOSUBSYS\FERRICUS.PDR` and remove the device in Device Manager.
