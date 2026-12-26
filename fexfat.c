/* FEXFAT.EXE - Win98 SE read-only exFAT browser & file copier over FERRICUS.SYS.
 * Usage:
 *   FEXFAT                      - list root directory of \\.\FerricUSB0
 *   FEXFAT ls [path]            - list directory (e.g. FEXFAT ls \ISOS)
 *   FEXFAT get <path> <dest>    - copy file from exFAT stick to local disk
 *   FEXFAT info                 - show exFAT volume details
 * Compiles with -march=pentium -nostdlib (0 MSVCRT, OS/Subsys 4.0). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "exfat_core.h"

static HANDLE hOut;
static char lineBuf[512];
static u8 g_chunkBuf[FERRICUSB_MAX_SECTORS_PER_IO * 512u];
static ExfatVol g_vol;

static void putsOut(const char *s) {
  DWORD n = 0;
  WriteFile(hOut, s, (DWORD)lstrlenA(s), &n, 0);
}

static int usbReadSectors(void *ctx, u32 lba, u32 count, u8 *buf) {
  HANDLE h = (HANDLE)ctx;
  while (count > 0) {
    u32 chunk = (count > FERRICUSB_MAX_SECTORS_PER_IO)
                    ? FERRICUSB_MAX_SECTORS_PER_IO
                    : count;
    FerricUsbReadReq req;
    req.lba = lba;
    req.count = chunk;
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_FERRICUSB_READ_SECTORS, &req, sizeof(req),
                         buf, chunk * 512u, &got, 0) ||
        got != chunk * 512u)
      return 0;
    lba += chunk;
    buf += chunk * 512u;
    count -= chunk;
  }
  return 1;
}

/* Simple Win98 command-line tokenizer (supports quoted paths with spaces). */
static int parseArgs(const char *cmd, char argv[4][260]) {
  int argc = 0;
  const char *p = cmd;
  while (*p && argc < 4) {
    while (*p == ' ' || *p == '\t')
      p++;
    if (!*p)
      break;
    int quoted = (*p == '"');
    if (quoted)
      p++;
    int n = 0;
    while (*p) {
      if (quoted && *p == '"') {
        p++;
        break;
      }
      if (!quoted && (*p == ' ' || *p == '\t'))
        break;
      if (n < 259)
        argv[argc][n++] = *p;
      p++;
    }
    argv[argc][n] = 0;
    argc++;
  }
  return argc;
}

typedef struct {
  int dirs;
  int files;
} ListStats;

static int printDirEntry(void *ctx, const ExfatEntry *e) {
  ListStats *st = (ListStats *)ctx;
  if (e->isDir) {
    st->dirs++;
    wsprintfA(lineBuf, "  <DIR>           %s\r\n", e->name);
  } else {
    st->files++;
    u32 szLo = (u32)e->dataLength;
    if (e->dataLength >= 1000000000ULL)
      wsprintfA(lineBuf, "  %9lu MB    %s\r\n",
                (unsigned long)(e->dataLength >> 20), e->name);
    else
      wsprintfA(lineBuf, "  %12lu    %s\r\n", (unsigned long)szLo, e->name);
  }
  putsOut(lineBuf);
  return 1;
}

typedef struct {
  HANDLE hFile;
  u64 written;
} CopyCtx;

static int writeOutChunk(void *ctx, const u8 *data, u32 len) {
  CopyCtx *cc = (CopyCtx *)ctx;
  DWORD n = 0;
  if (!WriteFile(cc->hFile, data, len, &n, 0) || n != len)
    return 0;
  cc->written += len;
  return 1;
}

static int usbReadOneDiag(HANDLE h, u32 lba, u8 sec[512], DWORD *errOut,
                          DWORD *gotOut) {
  FerricUsbReadReq req;
  req.lba = lba;
  req.count = 1;
  *gotOut = 0;
  *errOut = 0;
  SetLastError(0);
  if (!DeviceIoControl(h, IOCTL_FERRICUSB_READ_SECTORS, &req, sizeof(req),
                       sec, 512, gotOut, 0)) {
    *errOut = GetLastError();
    return 0;
  }
  return *gotOut == 512;
}

static void printHexAscii16(const char *prefix, const u8 *b) {
  char hex[56], asc[17];
  static const char *hd = "0123456789ABCDEF";
  for (int i = 0; i < 16; i++) {
    hex[i * 3] = hd[b[i] >> 4];
    hex[i * 3 + 1] = hd[b[i] & 15];
    hex[i * 3 + 2] = ' ';
    asc[i] = (b[i] >= 32 && b[i] < 127) ? (char)b[i] : '.';
  }
  hex[48] = 0;
  asc[16] = 0;
  wsprintfA(lineBuf, "%s%s |%s|\r\n", prefix, hex, asc);
  putsOut(lineBuf);
}

static void printDriverStatus(HANDLE h) {
  FerricUsbInfo info;
  fu_zero(&info, sizeof(info));
  DWORD got = 0;
  if (DeviceIoControl(h, IOCTL_FERRICUSB_GET_INFO, 0, 0, &info, sizeof(info),
                      &got, 0)) {
    wsprintfA(lineBuf,
              "  Driver: Ready=%lu LastNT=0x%08X LastURB=0x%08X Sense=%02X/%02X/%02X\r\n",
              (unsigned long)info.ready, info.lastNtStatus, info.lastUrbStatus,
              info.senseKey, info.asc, info.ascq);
    putsOut(lineBuf);
  }
}

static void runDiag(HANDLE h) {
  static u8 mbr[512], vbr[512];
  DWORD err = 0, got = 0;
  putsOut("=== FEXFAT Diagnostic Dump ===\r\n");
  int ok0 = usbReadOneDiag(h, 0, mbr, &err, &got);
  wsprintfA(lineBuf, "LBA 0: ok=%d got=%lu err=%lu sig=%02X %02X\r\n", ok0,
            (unsigned long)got, (unsigned long)err, ok0 ? mbr[510] : 0,
            ok0 ? mbr[511] : 0);
  putsOut(lineBuf);
  if (!ok0) {
    printDriverStatus(h);
    return;
  }
  printHexAscii16("  LBA 0 [0..15]: ", mbr);

  for (int p = 0; p < 4; p++) {
    const u8 *e = mbr + 446 + p * 16;
    u8 ptype = e[4];
    u32 startLba = ef_le32(e + 8);
    u32 sectors = ef_le32(e + 12);
    if (!ptype && !startLba)
      continue;
    wsprintfA(lineBuf, "\r\nPart %d: type=0x%02X startLBA=%lu sectors=%lu\r\n",
              p + 1, ptype, (unsigned long)startLba, (unsigned long)sectors);
    putsOut(lineBuf);
    if (!startLba)
      continue;
    int okv = usbReadOneDiag(h, startLba, vbr, &err, &got);
    wsprintfA(lineBuf, "  Read LBA %lu: ok=%d got=%lu err=%lu sig=%02X %02X\r\n",
              (unsigned long)startLba, okv, (unsigned long)got,
              (unsigned long)err, okv ? vbr[510] : 0, okv ? vbr[511] : 0);
    putsOut(lineBuf);
    if (!okv) {
      printDriverStatus(h);
      continue;
    }
    printHexAscii16("  VBR [0..15]: ", vbr);
    int isEx = ef_is_exfat_vbr(vbr);
    wsprintfA(lineBuf, "  ef_is_exfat_vbr=%d\r\n", isEx);
    putsOut(lineBuf);
    if (isEx) {
      u8 bps = vbr[0x6C], spc = vbr[0x6D];
      u32 fatOff = ef_le32(vbr + 0x50), fatLen = ef_le32(vbr + 0x54);
      u32 heapOff = ef_le32(vbr + 0x58), clusCnt = ef_le32(vbr + 0x5C);
      u32 rootCl = ef_le32(vbr + 0x60);
      wsprintfA(lineBuf,
                "  VBR fields: bpsShift=%u spcShift=%u fatOff=%lu fatLen=%lu\r\n"
                "              heapOff=%lu clusCnt=%lu rootClus=%lu\r\n",
                bps, spc, (unsigned long)fatOff, (unsigned long)fatLen,
                (unsigned long)heapOff, (unsigned long)clusCnt,
                (unsigned long)rootCl);
      putsOut(lineBuf);
      if (bps != 9)
        putsOut("  REJECT: bytesPerSectorShift != 9\r\n");
      else if (spc > 25)
        putsOut("  REJECT: sectorsPerClusterShift > 25\r\n");
      else if (clusCnt == 0 || rootCl < 2 || rootCl >= clusCnt + 2)
        putsOut("  REJECT: invalid clusterCount or rootCluster\r\n");
      else
        putsOut("  VBR mount checks: PASS\r\n");
    }
  }
}

void WINAPI start(void) {
  hOut = GetStdHandle(STD_OUTPUT_HANDLE);
  static char argv[4][260];
  int argc = parseArgs(GetCommandLineA(), argv);

  const char *cmd = (argc >= 2) ? argv[1] : "ls";
  const char *arg1 = (argc >= 3) ? argv[2] : "\\";
  const char *arg2 = (argc >= 4) ? argv[3] : "";

  /* Open first available \\.\FerricUSB0..3 */
  HANDLE h = INVALID_HANDLE_VALUE;
  for (int slot = 0; slot < 4; slot++) {
    char path[32];
    wsprintfA(path, "\\\\.\\FerricUSB%d", slot);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (h != INVALID_HANDLE_VALUE)
      break;
  }
  if (h == INVALID_HANDLE_VALUE) {
    putsOut("FEXFAT: No \\\\.\\FerricUSB0..3 device found. Plug in USB stick first.\r\n");
    ExitProcess(1);
  }

  /* Ensure device is probed and ready */
  FerricUsbInfo info;
  fu_zero(&info, sizeof(info));
  DWORD got = 0;
  if (!DeviceIoControl(h, IOCTL_FERRICUSB_PROBE, 0, 0, &info, sizeof(info),
                       &got, 0) ||
      !info.ready) {
    putsOut("FEXFAT: USB device not ready.\r\n");
    CloseHandle(h);
    ExitProcess(1);
  }

  if (ef_eq_ci(cmd, "diag")) {
    runDiag(h);
    CloseHandle(h);
    ExitProcess(0);
  }

  u32 partLba = 0;
  if (!exfat_find_partition(usbReadSectors, h, &partLba) ||
      !exfat_mount(&g_vol, usbReadSectors, h, partLba)) {
    putsOut("FEXFAT: No exFAT volume found on USB drive.\r\n");
    runDiag(h);
    CloseHandle(h);
    ExitProcess(1);
  }

  if (ef_eq_ci(cmd, "info")) {
    wsprintfA(lineBuf,
              "exFAT Volume:  [%s]  Serial=%08X\r\n"
              "  Partition:   LBA %lu  (%lu MB)\r\n"
              "  Clusters:    %lu x %lu bytes (%lu sectors/cluster)\r\n"
              "  Root Dir:    Cluster %lu\r\n",
              g_vol.label[0] ? g_vol.label : "(none)", g_vol.volumeSerial,
              (unsigned long)g_vol.partLba,
              (unsigned long)(g_vol.volumeSectors >> 11),
              (unsigned long)g_vol.clusterCount,
              (unsigned long)g_vol.bytesPerCluster,
              (unsigned long)g_vol.sectorsPerCluster,
              (unsigned long)g_vol.rootCluster);
    putsOut(lineBuf);
    CloseHandle(h);
    ExitProcess(0);
  }

  if (ef_eq_ci(cmd, "ls") || ef_eq_ci(cmd, "dir")) {
    ExfatEntry dir;
    if (!exfat_resolve_path(&g_vol, arg1, &dir) || !dir.isDir) {
      wsprintfA(lineBuf, "FEXFAT: Directory not found: %s\r\n", arg1);
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    wsprintfA(lineBuf, "Volume [%s] (%lu MB)   Directory: %s\r\n",
              g_vol.label[0] ? g_vol.label : "(none)",
              (unsigned long)(g_vol.volumeSectors >> 11), arg1);
    putsOut(lineBuf);
    putsOut("------------------------------------------------------------\r\n");
    ListStats st = {0, 0};
    exfat_walk_dir(&g_vol, dir.firstCluster, dir.noFatChain, dir.dataLength,
                   printDirEntry, &st, 0);
    wsprintfA(lineBuf, "------------------------------------------------------------\r\n"
                       "  %d file(s), %d dir(s)\r\n",
              st.files, st.dirs);
    putsOut(lineBuf);
    CloseHandle(h);
    ExitProcess(0);
  }

  if (ef_eq_ci(cmd, "get")) {
    if (!arg1[0] || !arg2[0]) {
      putsOut("Usage: FEXFAT get <exfat_path> <local_file>\r\n");
      CloseHandle(h);
      ExitProcess(1);
    }
    ExfatEntry file;
    if (!exfat_resolve_path(&g_vol, arg1, &file) || file.isDir) {
      wsprintfA(lineBuf, "FEXFAT: File not found: %s\r\n", arg1);
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    HANDLE hf = CreateFileA(arg2, GENERIC_WRITE, 0, 0, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, 0);
    if (hf == INVALID_HANDLE_VALUE) {
      wsprintfA(lineBuf, "FEXFAT: Cannot create %s (Win32 error %lu)\r\n", arg2,
                GetLastError());
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    CopyCtx cc = {hf, 0};
    wsprintfA(lineBuf, "Copying %s -> %s ...\r\n", arg1, arg2);
    putsOut(lineBuf);
    int ok = exfat_read_file(&g_vol, &file, g_chunkBuf, writeOutChunk, &cc);
    CloseHandle(hf);
    CloseHandle(h);
    if (!ok) {
      putsOut("FEXFAT: Read/write error during copy.\r\n");
      ExitProcess(1);
    }
    wsprintfA(lineBuf, "Copied %lu bytes OK.\r\n", (unsigned long)cc.written);
    putsOut(lineBuf);
    ExitProcess(0);
  }

  putsOut("FerricUSB exFAT Utility (read-only)\r\n");
  putsOut("  FEXFAT [ls <path>]          List directory\r\n");
  putsOut("  FEXFAT info                 Show exFAT volume info\r\n");
  putsOut("  FEXFAT get <src> <dest>     Copy file from exFAT USB to local disk\r\n");
  CloseHandle(h);
  ExitProcess(0);
}
