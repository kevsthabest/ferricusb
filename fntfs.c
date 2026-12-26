/* FNTFS.EXE - Win98 SE read-only NTFS browser & file copier over FERRICUS.SYS.
 * Usage:
 *   FNTFS                      - list root directory of \\.\FerricUSB0
 *   FNTFS ls [path]            - list directory (e.g. FNTFS ls \ISOS)
 *   FNTFS get <path> <dest>    - copy file from NTFS stick to local disk
 *   FNTFS info                 - show NTFS volume details
 * Compiles with -march=pentium -nostdlib (0 MSVCRT, OS/Subsys 4.0). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ntfs_core.h"

static HANDLE hOut;
static char lineBuf[512];
static u8 g_workBuf[4096];
static NtfsVol g_vol;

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

static int printDirEntry(void *ctx, const NtfsEntry *e) {
  ListStats *st = (ListStats *)ctx;
  if (e->isDir) {
    st->dirs++;
    wsprintfA(lineBuf, "  <DIR>           %s\r\n", e->name);
  } else {
    st->files++;
    if (e->dataSize >= 1000000000ULL)
      wsprintfA(lineBuf, "  %9lu MB    %s\r\n",
                (unsigned long)(e->dataSize >> 20), e->name);
    else
      wsprintfA(lineBuf, "  %12lu    %s\r\n", (unsigned long)(u32)e->dataSize,
                e->name);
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

void WINAPI start(void) {
  hOut = GetStdHandle(STD_OUTPUT_HANDLE);
  static char argv[4][260];
  int argc = parseArgs(GetCommandLineA(), argv);

  const char *cmd = (argc >= 2) ? argv[1] : "ls";
  const char *arg1 = (argc >= 3) ? argv[2] : "\\";
  const char *arg2 = (argc >= 4) ? argv[3] : "";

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
    putsOut("FNTFS: No \\\\.\\FerricUSB0..3 device found. Plug in USB stick first.\r\n");
    ExitProcess(1);
  }

  FerricUsbInfo info;
  fu_zero(&info, sizeof(info));
  DWORD got = 0;
  if (!DeviceIoControl(h, IOCTL_FERRICUSB_PROBE, 0, 0, &info, sizeof(info),
                       &got, 0) ||
      !info.ready) {
    putsOut("FNTFS: USB device not ready.\r\n");
    CloseHandle(h);
    ExitProcess(1);
  }

  u32 partLba = 0;
  if (!ntfs_find_partition(usbReadSectors, h, &partLba) ||
      !ntfs_mount(&g_vol, usbReadSectors, h, partLba)) {
    putsOut("FNTFS: No NTFS volume found on USB drive.\r\n");
    CloseHandle(h);
    ExitProcess(1);
  }

  if (nt_eq_ci(cmd, "info")) {
    wsprintfA(lineBuf,
              "NTFS Volume:   [%s]  Serial=%08X%08X\r\n"
              "  Partition:   LBA %lu  (%lu MB)\r\n"
              "  Cluster:     %lu bytes (%lu sectors)\r\n"
              "  MFT:         LCN %lu  recSize=%lu  idxBlk=%lu  runs=%d\r\n",
              g_vol.label[0] ? g_vol.label : "(none)",
              (u32)(g_vol.volumeSerial >> 32), (u32)g_vol.volumeSerial,
              (unsigned long)g_vol.partLba,
              (unsigned long)(g_vol.totalSectors >> 11),
              (unsigned long)g_vol.bytesPerCluster,
              (unsigned long)g_vol.sectorsPerCluster,
              (unsigned long)(u32)g_vol.mftCluster,
              (unsigned long)g_vol.mftRecSize,
              (unsigned long)g_vol.indexBlockSize, g_vol.mftRunCount);
    putsOut(lineBuf);
    CloseHandle(h);
    ExitProcess(0);
  }

  if (nt_eq_ci(cmd, "ls") || nt_eq_ci(cmd, "dir")) {
    NtfsEntry dir;
    if (!ntfs_resolve_path(&g_vol, arg1, g_workBuf, &dir) || !dir.isDir) {
      wsprintfA(lineBuf, "FNTFS: Directory not found: %s\r\n", arg1);
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    wsprintfA(lineBuf, "NTFS [%s] (%lu MB)   Directory: %s\r\n",
              g_vol.label[0] ? g_vol.label : "(none)",
              (unsigned long)(g_vol.totalSectors >> 11), arg1);
    putsOut(lineBuf);
    putsOut("------------------------------------------------------------\r\n");
    ListStats st = {0, 0};
    ntfs_walk_dir(&g_vol, dir.mftRef, g_workBuf, printDirEntry, &st);
    wsprintfA(lineBuf, "------------------------------------------------------------\r\n"
                       "  %d file(s), %d dir(s)\r\n",
              st.files, st.dirs);
    putsOut(lineBuf);
    CloseHandle(h);
    ExitProcess(0);
  }

  if (nt_eq_ci(cmd, "get")) {
    if (!arg1[0] || !arg2[0]) {
      putsOut("Usage: FNTFS get <ntfs_path> <local_file>\r\n");
      CloseHandle(h);
      ExitProcess(1);
    }
    NtfsEntry file;
    if (!ntfs_resolve_path(&g_vol, arg1, g_workBuf, &file) || file.isDir) {
      wsprintfA(lineBuf, "FNTFS: File not found: %s\r\n", arg1);
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    HANDLE hf = CreateFileA(arg2, GENERIC_WRITE, 0, 0, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, 0);
    if (hf == INVALID_HANDLE_VALUE) {
      wsprintfA(lineBuf, "FNTFS: Cannot create %s (Win32 error %lu)\r\n", arg2,
                GetLastError());
      putsOut(lineBuf);
      CloseHandle(h);
      ExitProcess(1);
    }
    CopyCtx cc = {hf, 0};
    wsprintfA(lineBuf, "Copying %s -> %s ...\r\n", arg1, arg2);
    putsOut(lineBuf);
    int ok = ntfs_read_file(&g_vol, &file, g_workBuf, writeOutChunk, &cc);
    CloseHandle(hf);
    CloseHandle(h);
    if (!ok) {
      putsOut("FNTFS: Read/write error (or compressed/encrypted NTFS file).\r\n");
      ExitProcess(1);
    }
    wsprintfA(lineBuf, "Copied %lu bytes OK.\r\n", (unsigned long)cc.written);
    putsOut(lineBuf);
    ExitProcess(0);
  }

  putsOut("FerricUSB NTFS Utility (read-only)\r\n");
  putsOut("  FNTFS [ls <path>]           List directory\r\n");
  putsOut("  FNTFS info                  Show NTFS volume info\r\n");
  putsOut("  FNTFS get <src> <dest>      Copy file from NTFS USB to local disk\r\n");
  CloseHandle(h);
  ExitProcess(0);
}
