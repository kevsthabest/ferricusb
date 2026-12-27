/* USBTEST.EXE - Read-only Win98 user-mode validator for FERRICUS.SYS (Stage 1).
 * Compiles with -march=pentium -nostdlib (0 MSVCRT, OS/Subsys 4.0). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ferricusb_proto.h"

static HANDLE hOut;
static char lineBuf[512];

static void putsOut(const char *s) {
  DWORD n = 0;
  WriteFile(hOut, s, (DWORD)lstrlenA(s), &n, 0);
}

static u32 le32(const u8 *p) {
  return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static const char *partTypeName(u8 t) {
  switch (t) {
  case 0x01: return "FAT12";
  case 0x04: case 0x06: case 0x0E: return "FAT16";
  case 0x0B: case 0x0C: return "FAT32";
  case 0x07: return "NTFS/exFAT";
  case 0x05: case 0x0F: return "Extended";
  case 0x83: return "Linux";
  case 0xEE: return "GPT";
  default: return "Other";
  }
}

void WINAPI start(void) {
  hOut = GetStdHandle(STD_OUTPUT_HANDLE);
  putsOut("FerricUSB 0.1.0 Stage 1 Validator (read-only)\r\n");
  putsOut("=============================================\r\n");

  int foundAny = 0;
  for (int slot = 0; slot < 4; slot++) {
    char path[32];
    wsprintfA(path, "\\\\.\\FerricUSB%d", slot);
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING,
                           0, 0);
    if (h == INVALID_HANDLE_VALUE)
      continue;
    foundAny++;
    wsprintfA(lineBuf, "\r\nOpened %s\r\n", path);
    putsOut(lineBuf);

    FerricUsbInfo info;
    fu_zero(&info, sizeof(info));
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_FERRICUSB_PROBE, 0, 0, &info, sizeof(info),
                         &got, 0)) {
      wsprintfA(lineBuf, "  PROBE IOCTL failed (Win32 error %lu)\r\n",
                GetLastError());
      putsOut(lineBuf);
      CloseHandle(h);
      continue;
    }

    wsprintfA(lineBuf,
              "  USB:    VID=%04X PID=%04X bcdDev=%04X  IF=%u Sub=%02X Proto=%02X\r\n",
              info.vid, info.pid, info.bcdDevice, info.ifaceNum, info.subClass,
              info.protocol);
    putsOut(lineBuf);
    wsprintfA(lineBuf,
              "  Pipes:  IN=0x%02X (MaxPkt %u)  OUT=0x%02X (MaxPkt %u)  [%s]\r\n",
              info.bulkInEp, info.maxPktIn, info.bulkOutEp, info.maxPktOut,
              info.maxPktIn >= 512 ? "USB 2.0 High-Speed" : "USB 1.1 Full-Speed");
    putsOut(lineBuf);
    wsprintfA(lineBuf,
              "  Status: Ready=%lu  LastNT=0x%08X  LastURB=0x%08X  Sense=%02X/%02X/%02X\r\n",
              (unsigned long)info.ready, info.lastNtStatus, info.lastUrbStatus,
              info.senseKey, info.asc, info.ascq);
    putsOut(lineBuf);
    wsprintfA(lineBuf, "  SCSI:   Vendor=[%s]  Product=[%s]  Rev=[%s]\r\n",
              info.vendor, info.product, info.rev);
    putsOut(lineBuf);

    if (!info.ready) {
      putsOut("  Device not ready yet (try running USBTEST again).\r\n");
      CloseHandle(h);
      continue;
    }

    u32 mb = (info.blockSize == 512) ? (info.totalBlocks / 2048u) : 0;
    wsprintfA(lineBuf, "  Media:  %lu sectors x %lu bytes (~%lu MB)\r\n",
              (unsigned long)info.totalBlocks, (unsigned long)info.blockSize,
              (unsigned long)mb);
    putsOut(lineBuf);

    /* Read LBA 0 (MBR / VBR) */
    FerricUsbReadReq req;
    req.lba = 0;
    req.count = 1;
    static u8 sec[512];
    fu_zero(sec, sizeof(sec));
    got = 0;
    if (!DeviceIoControl(h, IOCTL_FERRICUSB_READ_SECTORS, &req, sizeof(req),
                         sec, sizeof(sec), &got, 0) ||
        got != 512) {
      wsprintfA(lineBuf, "  LBA 0 READ failed (err=%lu, got=%lu)\r\n",
                GetLastError(), got);
      putsOut(lineBuf);
    } else {
      int sigOk = (sec[510] == 0x55 && sec[511] == 0xAA);
      wsprintfA(lineBuf, "  LBA 0:  512 bytes read OK  (Signature %02X %02X %s)\r\n",
                sec[510], sec[511], sigOk ? "VALID" : "non-MBR");
      putsOut(lineBuf);
      if (sigOk) {
        for (int p = 0; p < 4; p++) {
          const u8 *e = sec + 446 + p * 16;
          u8 ptype = e[4];
          if (!ptype)
            continue;
          u32 lbaStart = le32(e + 8);
          u32 lbaLen = le32(e + 12);
          wsprintfA(lineBuf,
                    "    Part %d: type=0x%02X (%s)  LBA=%lu  sectors=%lu (~%lu MB)\r\n",
                    p + 1, ptype, partTypeName(ptype), (unsigned long)lbaStart,
                    (unsigned long)lbaLen, (unsigned long)(lbaLen / 2048u));
          putsOut(lineBuf);
        }
      }
    }
    FerricDiag diag;
    fu_zero(&diag, sizeof(diag));
    if (DeviceIoControl(h, IOCTL_FERRICUSB_DIAG, NULL, 0, &diag, sizeof(diag),
                        &got, NULL) &&
        got >= sizeof(diag)) {
      wsprintfA(lineBuf,
                "  PDR: found=%lu sysBridge=%lu reg=%lu AEP=%lu init=%lu inq=%lu cfg=%lu req=%lu att=%lu dcb=0x%08lX drv=%lu vrp=0x%08lX\r\n",
                (unsigned long)diag.pdrFound, (unsigned long)diag.sysBridgeAttached,
                (unsigned long)diag.pdrRegResult, (unsigned long)diag.pdrAepCount,
                (unsigned long)diag.pdrInitCount, (unsigned long)diag.pdrInqCount,
                (unsigned long)diag.pdrCfgCount, (unsigned long)diag.pdrReqCount,
                (unsigned long)diag.pdrAttached, (unsigned long)diag.pdrDcbAddr,
                (unsigned long)diag.pdrDcbDriveLttr, (unsigned long)diag.pdrDcbVrp);
      putsOut(lineBuf);
      wsprintfA(lineBuf,
                "  FSD: found=%lu init=%lu ifsVer=0x%lX iosReg=%lu mntReg=%lu mntCalls=%lu lastDrv=%lu bs=%lu partOff=%lu lastRet=%lu fsType=%lu\r\n",
                (unsigned long)diag.fsFound, (unsigned long)diag.fs.initReached,
                (unsigned long)diag.fs.ifsVer, (unsigned long)diag.fs.iosRegResult,
                (unsigned long)diag.fs.mountRegRet, (unsigned long)diag.fs.mountCalls,
                (unsigned long)diag.fs.lastDrive, (unsigned long)diag.fs.lastBlockSize,
                (unsigned long)diag.fs.lastPartOff, (unsigned long)diag.fs.lastMountRet,
                (unsigned long)diag.fs.lastFsType);
      putsOut(lineBuf);
    }
    CloseHandle(h);
  }

  if (!foundAny) {
    putsOut("\r\nNo \\\\.\\FerricUSB0..3 device found.\r\n");
    putsOut("Plug in a USB flash drive and install FERRICUS.INF via Device Manager.\r\n");
  }
  ExitProcess(foundAny ? 0 : 1);
}
