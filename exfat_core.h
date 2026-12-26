/* Freestanding, OS-independent read-only exFAT filesystem engine.
 * Zero libc dependencies — usable from both Win98 user-mode (FEXFAT.EXE)
 * and Ring-0 Win98 IFSMGR (EXFAT.VXD). */
#ifndef FERRIC_EXFAT_CORE_H
#define FERRIC_EXFAT_CORE_H

#include "ferricusb_proto.h"

typedef unsigned long long u64;

/* Block reader callback: reads `count` 512-byte sectors starting at `lba` into `buf`.
 * Returns 1 on success, 0 on I/O error. */
typedef int (*ExfatReadFn)(void *ctx, u32 lba, u32 count, u8 *buf);

/* Stream output callback for exfat_read_file(). Returns 1 to continue, 0 to abort. */
typedef int (*ExfatOutFn)(void *ctx, const u8 *data, u32 len);

typedef struct {
  ExfatReadFn readSectors;
  void *ctx;
  u32 partLba;
  u32 fatOffset;
  u32 fatLength;
  u32 clusterHeapOffset;
  u32 clusterCount;
  u32 rootCluster;
  u32 volumeSerial;
  u32 sectorsPerCluster;
  u32 bytesPerCluster;
  u32 clusterShift;
  u64 volumeSectors;
  char label[16];
  /* 1-sector FAT cache to avoid redundant USB reads during chain walks */
  u32 fatCacheLba;
  int fatCacheValid;
  u8 fatCache[512];
} ExfatVol;

typedef struct {
  char name[256];
  u16 attr;
  u32 firstCluster;
  u64 dataLength;
  int noFatChain;
  int isDir;
} ExfatEntry;

/* Directory listing callback. Return 1 to continue, 0 to stop early. */
typedef int (*ExfatDirCb)(void *ctx, const ExfatEntry *e);

static u16 ef_le16(const u8 *p) { return (u16)p[0] | ((u16)p[1] << 8); }

static u32 ef_le32(const u8 *p) {
  return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 ef_le64(const u8 *p) {
  return (u64)ef_le32(p) | ((u64)ef_le32(p + 4) << 32);
}

static char ef_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int ef_eq_ci(const char *a, const char *b) {
  while (*a && *b) {
    if (ef_lower(*a) != ef_lower(*b))
      return 0;
    a++;
    b++;
  }
  return *a == 0 && *b == 0;
}

static int ef_is_exfat_vbr(const u8 sec[512]) {
  static const char sig[8] = {'E', 'X', 'F', 'A', 'T', ' ', ' ', ' '};
  if (sec[510] != 0x55 || sec[511] != 0xAA)
    return 0;
  for (int i = 0; i < 8; i++)
    if ((char)sec[3 + i] != sig[i])
      return 0;
  return 1;
}

/* Locate an exFAT volume either directly at LBA 0 (superfloppy) or in the MBR
 * partition table (typically type 0x07). Writes partition LBA into *partLbaOut. */
static int exfat_find_partition(ExfatReadFn readFn, void *ctx,
                                u32 *partLbaOut) {
  u8 sec[512];
  if (!readFn(ctx, 0, 1, sec))
    return 0;
  if (ef_is_exfat_vbr(sec)) {
    *partLbaOut = 0;
    return 1;
  }
  if (sec[510] != 0x55 || sec[511] != 0xAA)
    return 0;
  for (int p = 0; p < 4; p++) {
    const u8 *e = sec + 446 + p * 16;
    u8 ptype = e[4];
    u32 startLba = ef_le32(e + 8);
    if (!ptype || !startLba)
      continue;
    u8 vbr[512];
    if (readFn(ctx, startLba, 1, vbr) && ef_is_exfat_vbr(vbr)) {
      *partLbaOut = startLba;
      return 1;
    }
  }
  return 0;
}

static u32 exfat_cluster_lba(const ExfatVol *v, u32 cluster) {
  return v->partLba + v->clusterHeapOffset +
         (cluster - 2u) * v->sectorsPerCluster;
}

static int exfat_next_cluster(ExfatVol *v, u32 cur, int noFatChain, u32 *next) {
  if (cur < 2u || cur >= v->clusterCount + 2u)
    return 0;
  if (noFatChain) {
    u32 n = cur + 1u;
    if (n >= v->clusterCount + 2u)
      return 0;
    *next = n;
    return 1;
  }
  u32 fatByteOff = cur * 4u;
  u32 fatSecOff = fatByteOff >> 9;
  if (fatSecOff >= v->fatLength)
    return 0;
  u32 lba = v->partLba + v->fatOffset + fatSecOff;
  if (!v->fatCacheValid || v->fatCacheLba != lba) {
    if (!v->readSectors(v->ctx, lba, 1, v->fatCache))
      return 0;
    v->fatCacheLba = lba;
    v->fatCacheValid = 1;
  }
  u32 val = ef_le32(v->fatCache + (fatByteOff & 511u));
  if (val < 2u || val >= 0xFFFFFFF8u || val >= v->clusterCount + 2u)
    return 0;
  *next = val;
  return 1;
}

/* Walk an exFAT directory starting at `dirCluster`. Invokes `cb` for every
 * active File/Dir entry set. Also captures volume label if `labelOut` != NULL. */
static int exfat_walk_dir(ExfatVol *v, u32 dirCluster, int dirNoFatChain,
                          u64 dirByteLimit, ExfatDirCb cb, void *cbCtx,
                          char *labelOut) {
  if (dirCluster < 2u || dirCluster >= v->clusterCount + 2u)
    return 0;

  int state = 0; /* 0=idle, 1=expect StreamExt(0xC0), 2=expect FileName(0xC1) */
  int secRem = 0;
  u32 nameLen = 0, namePos = 0;
  ExfatEntry cur;
  fu_zero(&cur, sizeof(cur));

  u8 secBuf[512];
  u32 clus = dirCluster;
  u64 bytesWalked = 0;
  u32 maxClusters = v->clusterCount + 2u;

  for (u32 step = 0; step < maxClusters; step++) {
    u32 baseLba = exfat_cluster_lba(v, clus);
    for (u32 s = 0; s < v->sectorsPerCluster; s++) {
      if (dirByteLimit && bytesWalked >= dirByteLimit)
        return 1;
      if (!v->readSectors(v->ctx, baseLba + s, 1, secBuf))
        return 0;
      for (u32 off = 0; off < 512; off += 32) {
        const u8 *d = secBuf + off;
        u8 etype = d[0];
        if (etype == 0x00)
          return 1; /* End of directory */

        if (etype == 0x83 && labelOut) { /* Volume Label */
          u32 n = d[1];
          if (n > 11)
            n = 11;
          for (u32 i = 0; i < n; i++) {
            u16 ch = ef_le16(d + 2 + i * 2);
            labelOut[i] = (ch >= 32 && ch < 127) ? (char)ch : '_';
          }
          labelOut[n] = 0;
          state = 0;
          continue;
        }

        if (etype == 0x85) { /* File Directory Entry */
          fu_zero(&cur, sizeof(cur));
          secRem = d[1];
          cur.attr = ef_le16(d + 4);
          cur.isDir = (cur.attr & 0x10u) ? 1 : 0;
          nameLen = 0;
          namePos = 0;
          state = (secRem >= 2) ? 1 : 0;
          continue;
        }

        if (state == 1 && etype == 0xC0) { /* Stream Extension */
          cur.noFatChain = (d[1] & 0x02u) ? 1 : 0;
          nameLen = d[3];
          cur.firstCluster = ef_le32(d + 20);
          cur.dataLength = ef_le64(d + 24);
          secRem--;
          state = (secRem > 0 && nameLen > 0) ? 2 : 0;
          continue;
        }

        if (state == 2 && etype == 0xC1) { /* File Name */
          for (u32 i = 0; i < 15 && namePos < nameLen && namePos < 255; i++) {
            u16 ch = ef_le16(d + 2 + i * 2);
            cur.name[namePos++] = (ch >= 32 && ch < 127) ? (char)ch : '_';
          }
          cur.name[namePos] = 0;
          secRem--;
          if (secRem == 0 || namePos >= nameLen) {
            state = 0;
            if (cb && !cb(cbCtx, &cur))
              return 1;
          }
          continue;
        }

        /* Any other entry resets partial state safely */
        state = 0;
      }
      bytesWalked += 512;
    }
    u32 nextC = 0;
    if (!exfat_next_cluster(v, clus, dirNoFatChain, &nextC))
      break;
    clus = nextC;
  }
  return 1;
}

/* Mount an exFAT volume at `partLba` (use exfat_find_partition() first). */
static int exfat_mount(ExfatVol *v, ExfatReadFn readFn, void *ctx,
                       u32 partLba) {
  fu_zero(v, sizeof(*v));
  v->readSectors = readFn;
  v->ctx = ctx;
  v->partLba = partLba;

  u8 vbr[512];
  if (!readFn(ctx, partLba, 1, vbr) || !ef_is_exfat_vbr(vbr))
    return 0;

  u8 bpsShift = vbr[0x6C];
  u8 spcShift = vbr[0x6D];
  if (bpsShift != 9 || spcShift > 25)
    return 0; /* Only 512-byte sectors supported */

  v->volumeSectors = ef_le64(vbr + 0x48);
  v->fatOffset = ef_le32(vbr + 0x50);
  v->fatLength = ef_le32(vbr + 0x54);
  v->clusterHeapOffset = ef_le32(vbr + 0x58);
  v->clusterCount = ef_le32(vbr + 0x5C);
  v->rootCluster = ef_le32(vbr + 0x60);
  v->volumeSerial = ef_le32(vbr + 0x64);
  v->sectorsPerCluster = 1u << spcShift;
  v->bytesPerCluster = v->sectorsPerCluster * 512u;
  v->clusterShift = (u32)bpsShift + (u32)spcShift;

  if (v->clusterCount == 0 || v->rootCluster < 2u ||
      v->rootCluster >= v->clusterCount + 2u)
    return 0;

  /* Read volume label from root directory (best-effort) */
  exfat_walk_dir(v, v->rootCluster, 0, 0, 0, 0, v->label);
  return 1;
}

typedef struct {
  const char *target;
  int found;
  ExfatEntry result;
} EfFindCtx;

static int ef_find_cb(void *ctx, const ExfatEntry *e) {
  EfFindCtx *fc = (EfFindCtx *)ctx;
  if (ef_eq_ci(e->name, fc->target)) {
    fc->result = *e;
    fc->found = 1;
    return 0; /* stop */
  }
  return 1;
}

/* Resolve a path like "\dir\sub\file.txt" or "file.txt" (case-insensitive). */
static int exfat_resolve_path(ExfatVol *v, const char *path, ExfatEntry *out) {
  fu_zero(out, sizeof(*out));
  /* Root directory pseudo-entry */
  out->firstCluster = v->rootCluster;
  out->isDir = 1;
  out->noFatChain = 0;
  out->dataLength = 0;
  out->name[0] = '\\';
  out->name[1] = 0;

  if (!path)
    return 1;
  while (*path == '/' || *path == '\\')
    path++;
  if (!*path)
    return 1;

  u32 curCluster = v->rootCluster;
  int curNoFat = 0;
  u64 curLimit = 0;

  char comp[256];
  while (*path) {
    u32 n = 0;
    while (*path && *path != '/' && *path != '\\') {
      if (n < 255)
        comp[n++] = *path;
      path++;
    }
    comp[n] = 0;
    while (*path == '/' || *path == '\\')
      path++;
    if (!n)
      continue;

    EfFindCtx fc;
    fu_zero(&fc, sizeof(fc));
    fc.target = comp;
    if (!exfat_walk_dir(v, curCluster, curNoFat, curLimit, ef_find_cb, &fc, 0) ||
        !fc.found)
      return 0;

    *out = fc.result;
    if (*path) {
      if (!fc.result.isDir)
        return 0;
      curCluster = fc.result.firstCluster;
      curNoFat = fc.result.noFatChain;
      curLimit = fc.result.dataLength;
    }
  }
  return 1;
}

/* Stream file contents in 4 KiB (8-sector) chunks to `outFn`.
 * Caller provides a 4096-byte `chunkBuf` to keep Win98 stack frames tiny. */
static int exfat_read_file(ExfatVol *v, const ExfatEntry *e, u8 *chunkBuf,
                           ExfatOutFn outFn, void *outCtx) {
  if (!e || e->isDir || !chunkBuf)
    return 0;
  if (e->dataLength == 0)
    return 1;
  if (e->firstCluster < 2u || e->firstCluster >= v->clusterCount + 2u)
    return 0;

  u64 rem = e->dataLength;
  u32 clus = e->firstCluster;

  while (rem > 0) {
    u32 baseLba = exfat_cluster_lba(v, clus);
    u32 secOff = 0;
    while (secOff < v->sectorsPerCluster && rem > 0) {
      u32 todoSec = v->sectorsPerCluster - secOff;
      if (todoSec > FERRICUSB_MAX_SECTORS_PER_IO)
        todoSec = FERRICUSB_MAX_SECTORS_PER_IO;
      u64 neededSec = (rem + 511u) >> 9;
      if ((u64)todoSec > neededSec)
        todoSec = (u32)neededSec;

      if (!v->readSectors(v->ctx, baseLba + secOff, todoSec, chunkBuf))
        return 0;
      u32 bytes = todoSec * 512u;
      if ((u64)bytes > rem)
        bytes = (u32)rem;
      if (!outFn(outCtx, chunkBuf, bytes))
        return 0;
      rem -= bytes;
      secOff += todoSec;
    }
    if (rem > 0) {
      u32 nextC = 0;
      if (!exfat_next_cluster(v, clus, e->noFatChain, &nextC))
        return 0;
      clus = nextC;
    }
  }
  return 1;
}

/* Random-access read of up to `len` bytes at `offset` into `out`.
 * Caller provides a 4096-byte `workBuf` for sector bounce.
 * Returns bytes read (>= 0, 0 at/past EOF), or -1 on I/O or format error. */
static int exfat_read_range(ExfatVol *v, const ExfatEntry *e, u64 offset,
                            u32 len, u8 *out, u8 *workBuf) {
  if (!e || e->isDir || !workBuf)
    return -1;
  if (len == 0 || offset >= e->dataLength)
    return 0;
  if (e->firstCluster < 2u || e->firstCluster >= v->clusterCount + 2u)
    return -1;

  if ((u64)len > e->dataLength - offset)
    len = (u32)(e->dataLength - offset);

  u64 clusSkip = offset >> v->clusterShift;
  u32 offInClus = (u32)(offset & (v->bytesPerCluster - 1u));
  u32 clus = e->firstCluster;

  if (e->noFatChain) {
    if (clusSkip >= (u64)v->clusterCount ||
        clus + (u32)clusSkip >= v->clusterCount + 2u)
      return -1;
    clus += (u32)clusSkip;
  } else {
    for (u64 s = 0; s < clusSkip; s++) {
      u32 nextC = 0;
      if (!exfat_next_cluster(v, clus, 0, &nextC))
        return -1;
      clus = nextC;
    }
  }

  u32 done = 0;
  while (done < len) {
    u32 availInClus = v->bytesPerCluster - offInClus;
    u32 todo = len - done;
    if (todo > availInClus)
      todo = availInClus;

    u32 baseLba = exfat_cluster_lba(v, clus);
    while (todo > 0) {
      u32 secInClus = offInClus >> 9;
      u32 offInSec = offInClus & 511u;
      if (offInSec != 0 || todo < 512u) {
        if (!v->readSectors(v->ctx, baseLba + secInClus, 1, workBuf))
          return -1;
        u32 take = 512u - offInSec;
        if (take > todo)
          take = todo;
        fu_copy(out + done, workBuf + offInSec, take);
        done += take;
        offInClus += take;
        todo -= take;
      } else {
        u32 secCnt = todo >> 9;
        if (secCnt > FERRICUSB_MAX_SECTORS_PER_IO)
          secCnt = FERRICUSB_MAX_SECTORS_PER_IO;
        if (!v->readSectors(v->ctx, baseLba + secInClus, secCnt, workBuf))
          return -1;
        u32 take = secCnt * 512u;
        fu_copy(out + done, workBuf, take);
        done += take;
        offInClus += take;
        todo -= take;
      }
    }

    if (done < len) {
      u32 nextC = 0;
      if (!exfat_next_cluster(v, clus, e->noFatChain, &nextC))
        return -1;
      clus = nextC;
      offInClus = 0;
    }
  }
  return (int)done;
}

#endif /* FERRIC_EXFAT_CORE_H */
