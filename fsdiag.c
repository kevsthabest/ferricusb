/* fsdiag.c - Read-only Win98 SE console tool to query live Ring-0 telemetry
 * from FERRICFS.VXD (and FERRICUS.PDR via VMM Get_DDB) over \\.\FERRICFS.
 * Independent of FERRICUS.SYS; zero MSVCRT imports, OS/Subsys 4.0. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ferricusb_proto.h"

static HANDLE g_out;
static FerricDiag g_d;
static FerricDcbList g_dcbs;

static void putsOut(const char *s) {
  DWORD n = 0, w = 0;
  while (s[n])
    n++;
  WriteFile(g_out, s, n, &w, NULL);
}

static char drv_char(u32 drv) {
  return (drv < 26u) ? (char)('A' + drv) : '-';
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
  fu_zero(&g_d, sizeof(g_d));
  DWORD got = 0;
  if (!DeviceIoControl(h, 1, NULL, 0, &g_d, sizeof(g_d), &got, NULL)) {
    wsprintfA(buf, "FSDIAG: DeviceIoControl(1) failed (err=%lu)\r\n",
              (unsigned long)GetLastError());
    putsOut(buf);
    CloseHandle(h);
    ExitProcess(1);
  }

  wsprintfA(buf,
            "FSD: found=%lu init=%lu ifsVer=0x%lX iosReg=%lu ilbSvc=0x%08lX mntReg=%lu mntCalls=%lu volNewFail=%lu (err=%lu) iosReads=%lu lastIorStat=0x%lX\r\n",
            (unsigned long)g_d.fsFound, (unsigned long)g_d.fs.initReached,
            (unsigned long)g_d.fs.ifsVer, (unsigned long)g_d.fs.iosRegResult,
            (unsigned long)g_d.fs.ilbServiceRtn,
            (unsigned long)g_d.fs.mountRegRet, (unsigned long)g_d.fs.mountCalls,
            (unsigned long)g_d.fs.volNewFails, (unsigned long)g_d.fs.lastVolNewErr,
            (unsigned long)g_d.fs.iosReadCalls, (unsigned long)g_d.fs.lastIorStatus);
  putsOut(buf);

  wsprintfA(buf,
            "FSD-LAST: drv=%lu bs=%lu partOff=%lu vrp=0x%08lX vrpDev=0x%08lX maxReqDelta=0x%08lX ret=%lu fsType=%lu vbr0=0x%08lX\r\n",
            (unsigned long)g_d.fs.lastDrive, (unsigned long)g_d.fs.lastBlockSize,
            (unsigned long)g_d.fs.lastPartOff, (unsigned long)g_d.fs.lastVrp,
            (unsigned long)g_d.fs.lastVrpDev, (unsigned long)g_d.fs.lastVrpMaxReq,
            (unsigned long)g_d.fs.lastMountRet, (unsigned long)g_d.fs.lastFsType,
            (unsigned long)g_d.fs.lastVbrSig);
  putsOut(buf);

  wsprintfA(buf,
            "PDR: found=%lu reg=%lu AEP=%lu aepMask=0x%08lX init=%lu inq=%lu cfg=%lu cfgRes=0x%lX req=%lu lastIorFn=0x%lX att=%lu totBlk=%lu sub=%lu cmp=%lu cStat=0x%lX rFl=0x%08lX\r\n",
            (unsigned long)g_d.pdrFound, (unsigned long)g_d.pdrRegResult,
            (unsigned long)g_d.pdrAepCount, (unsigned long)g_d.pdrAepMask,
            (unsigned long)g_d.pdrInitCount, (unsigned long)g_d.pdrInqCount,
            (unsigned long)g_d.pdrCfgCount, (unsigned long)g_d.pdrCfgCalldownRes,
            (unsigned long)g_d.pdrReqCount, (unsigned long)g_d.pdrLastIorFunc,
            (unsigned long)g_d.pdrAttached, (unsigned long)g_d.pdrTotalBlocks,
            (unsigned long)g_d.pdrAsyncSubmits, (unsigned long)g_d.pdrAsyncCompletes,
            (unsigned long)g_d.pdrLastCompStatus, (unsigned long)g_d.pdrLastReadFlags);
  putsOut(buf);

  char drvTag[12];
  if (g_d.pdrDcbDriveLttr < 26u) {
    wsprintfA(drvTag, " (%c:)", (char)('A' + g_d.pdrDcbDriveLttr));
  } else {
    wsprintfA(drvTag, " (none)");
  }
  wsprintfA(buf,
            "PDR-DCB: phys=0x%08lX log=0x%08lX drv=%lu%s vrp=0x%08lX physCd=0x%08lX logCd=0x%08lX physFl=0x%08lX logFl=0x%08lX logTsd=0x%04lX uDrv=0x%04lX (orig=0x%lX) appSec=%lu\r\n",
            (unsigned long)g_d.pdrDcbAddr, (unsigned long)g_d.pdrLogDcb,
            (unsigned long)g_d.pdrDcbDriveLttr, drvTag,
            (unsigned long)g_d.pdrDcbVrp,
            (unsigned long)g_d.pdrPhysPtrCd, (unsigned long)g_d.pdrLogPtrCd,
            (unsigned long)g_d.pdrPhysDevFlags, (unsigned long)g_d.pdrLogDevFlags,
            (unsigned long)g_d.pdrLogTsdFlags,
            (unsigned long)g_d.pdrPhysUserDrvlet,
            (unsigned long)g_d.pdrOrigUserDrvlet,
            (unsigned long)g_d.pdrPhysAppSec);
  putsOut(buf);

  fu_zero(&g_dcbs, sizeof(g_dcbs));
  got = 0;
  if (!DeviceIoControl(h, 2, NULL, 0, &g_dcbs, sizeof(g_dcbs), &got, NULL)) {
    wsprintfA(buf, "IOS-DCBS: DeviceIoControl(2) failed (err=%lu)\r\n",
              (unsigned long)GetLastError());
    putsOut(buf);
  } else {
    u32 count = g_dcbs.count;
    if (count > FERRIC_MAX_DCBS)
      count = FERRIC_MAX_DCBS;
    wsprintfA(buf, "IOS-DCBS: count=%lu\r\n", (unsigned long)count);
    putsOut(buf);
    for (u32 i = 0; i < count; i++) {
      FerricDcbEntry *e = &g_dcbs.entries[i];
      e->portName[8] = 0;
      const char *kind = (e->devFlags & 0x8000u) ? "P" : "L";
      char dc = drv_char(e->driveLttr);
      char dstr[8];
      if (dc != '-') {
        dstr[0] = dc;
        dstr[1] = ':';
        dstr[2] = 0;
      } else {
        dstr[0] = '-';
        dstr[1] = 0;
      }
      wsprintfA(buf,
                "  [%lu] addr=0x%08lX %s phys=0x%08lX nextLog=0x%08lX cd=0x%08lX type=%lu drv=%lu(%s) vrp=0x%08lX devFl=0x%08lX dmd=0x%08lX tsd=0x%04lX uDrv=0x%04lX sec/pStart=%lu appSec=%lu port=[%s]\r\n",
                (unsigned long)i, (unsigned long)e->addr, kind,
                (unsigned long)e->physDcb, (unsigned long)e->nextLog,
                (unsigned long)e->ptrCd, (unsigned long)e->devType,
                (unsigned long)e->driveLttr, dstr,
                (unsigned long)e->vrp, (unsigned long)e->devFlags,
                (unsigned long)e->dmdFlags, (unsigned long)e->tsdFlags,
                (unsigned long)e->userDrvlet,
                (unsigned long)e->partStartOrActualSec,
                (unsigned long)e->appSec, e->portName);
      putsOut(buf);
    }
  }

  CloseHandle(h);
  ExitProcess(0);
}
