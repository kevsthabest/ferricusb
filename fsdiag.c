/* fsdiag.c - Read-only Win98 SE console tool to query live Ring-0 telemetry
 * from FERRICFS.VXD (and FERRICUS.PDR via VMM Get_DDB) over \\.\FERRICFS.
 * Independent of FERRICUS.SYS; zero MSVCRT imports, OS/Subsys 4.0. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ferricusb_proto.h"

static HANDLE g_out;

static void putsOut(const char *s) {
  DWORD n = 0, w = 0;
  while (s[n])
    n++;
  WriteFile(g_out, s, n, &w, NULL);
}

void WINAPI start(void) {
  g_out = GetStdHandle(STD_OUTPUT_HANDLE);
  char buf[256];
  HANDLE h = CreateFileA("\\\\.\\FERRICFS", 0, 0, NULL, 0, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    wsprintfA(buf, "FSDIAG: CreateFile(\\\\.\\FERRICFS) failed (err=%lu)\r\n",
              (unsigned long)GetLastError());
    putsOut(buf);
    ExitProcess(1);
  }
  FerricDiag d;
  fu_zero(&d, sizeof(d));
  DWORD got = 0;
  if (!DeviceIoControl(h, 1, NULL, 0, &d, sizeof(d), &got, NULL)) {
    wsprintfA(buf, "FSDIAG: DeviceIoControl(1) failed (err=%lu)\r\n",
              (unsigned long)GetLastError());
    putsOut(buf);
    CloseHandle(h);
    ExitProcess(1);
  }
  CloseHandle(h);

  wsprintfA(buf,
            "FSD: found=%lu init=%lu ifsVer=0x%lX iosReg=%lu mntReg=%lu mntCalls=%lu lastDrv=%lu bs=%lu partOff=%lu lastRet=%lu fsType=%lu\r\n",
            (unsigned long)d.fsFound, (unsigned long)d.fs.initReached,
            (unsigned long)d.fs.ifsVer, (unsigned long)d.fs.iosRegResult,
            (unsigned long)d.fs.mountRegRet, (unsigned long)d.fs.mountCalls,
            (unsigned long)d.fs.lastDrive, (unsigned long)d.fs.lastBlockSize,
            (unsigned long)d.fs.lastPartOff, (unsigned long)d.fs.lastMountRet,
            (unsigned long)d.fs.lastFsType);
  putsOut(buf);
  char drvTag[12];
  if (d.pdrDcbDriveLttr < 26u) {
    wsprintfA(drvTag, " (%c:)", (char)('A' + d.pdrDcbDriveLttr));
  } else {
    wsprintfA(drvTag, " (none)");
  }
  wsprintfA(buf,
            "PDR: found=%lu reg=%lu AEP=%lu init=%lu inq=%lu cfg=%lu req=%lu att=%lu dcb=0x%08lX drv=%lu%s vrp=0x%08lX\r\n",
            (unsigned long)d.pdrFound, (unsigned long)d.pdrRegResult,
            (unsigned long)d.pdrAepCount, (unsigned long)d.pdrInitCount,
            (unsigned long)d.pdrInqCount, (unsigned long)d.pdrCfgCount,
            (unsigned long)d.pdrReqCount, (unsigned long)d.pdrAttached,
            (unsigned long)d.pdrDcbAddr, (unsigned long)d.pdrDcbDriveLttr,
            drvTag, (unsigned long)d.pdrDcbVrp);
  putsOut(buf);
  ExitProcess(0);
}
