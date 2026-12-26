/* Freestanding, OS-independent read-only NTFS filesystem engine.
 * Zero libc dependencies — usable from Win98 user-mode (FNTFS.EXE)
 * and future Ring-0 Win98 IFSMGR (NTFS.VXD).
 * Supports MBR/superfloppy discovery, USA fixups, fragmented $MFT,
 * resident & non-resident $DATA (multi-run + sparse), $INDEX_ROOT (0x90)
 * and $INDEX_ALLOCATION (0xA0) INDX blocks. */
#ifndef FERRIC_NTFS_CORE_H
#define FERRIC_NTFS_CORE_H

#include "ferricusb_proto.h"

typedef unsigned long long u64;
typedef long long s64;

typedef int (*NtfsReadFn)(void *ctx, u32 lba, u32 count, u8 *buf);
typedef int (*NtfsOutFn)(void *ctx, const u8 *data, u32 len);

#define NTFS_MAX_RUNS 64

typedef struct {
  u64 vcnStart;
  u64 lcnStart; /* 0 with isSparse=1 means sparse/zero run */
  u64 length;   /* in clusters */
  int isSparse;
} NtfsRun;

typedef struct {
  NtfsReadFn readSectors;
  void *ctx;
  u32 partLba;
  u32 bytesPerSector;
  u32 sectorsPerCluster;
  u32 bytesPerCluster;
  u32 clusterShift;
  u32 mftRecSize;
  u32 indexBlockSize;
  u32 indexBlockShift;
  u64 totalSectors;
  u64 mftCluster;
  u64 volumeSerial;
  int mftRunCount;
  NtfsRun mftRuns[NTFS_MAX_RUNS];
  char label[32];
} NtfsVol;

typedef struct {
  char name[256];
  u64 mftRef; /* lower 48 bits = MFT record number */
  u64 dataSize;
  int isDir;
} NtfsEntry;

typedef int (*NtfsDirCb)(void *ctx, const NtfsEntry *e);

static u16 nt_le16(const u8 *p) { return (u16)p[0] | ((u16)p[1] << 8); }

static u32 nt_le32(const u8 *p) {
  return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 nt_le64(const u8 *p) {
  return (u64)nt_le32(p) | ((u64)nt_le32(p + 4) << 32);
}

static char nt_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int nt_eq_ci(const char *a, const char *b) {
  while (*a && *b) {
    if (nt_lower(*a) != nt_lower(*b))
      return 0;
    a++;
    b++;
  }
  return *a == 0 && *b == 0;
}

static int nt_is_ntfs_vbr(const u8 sec[512]) {
  static const char sig[8] = {'N', 'T', 'F', 'S', ' ', ' ', ' ', ' '};
  if (sec[510] != 0x55 || sec[511] != 0xAA)
    return 0;
  for (int i = 0; i < 8; i++)
    if ((char)sec[3 + i] != sig[i])
      return 0;
  return 1;
}

static int ntfs_find_partition(NtfsReadFn readFn, void *ctx, u32 *partLbaOut) {
  u8 sec[512];
  if (!readFn(ctx, 0, 1, sec))
    return 0;
  if (nt_is_ntfs_vbr(sec)) {
    *partLbaOut = 0;
    return 1;
  }
  if (sec[510] != 0x55 || sec[511] != 0xAA)
    return 0;
  for (int p = 0; p < 4; p++) {
    const u8 *e = sec + 446 + p * 16;
    u8 ptype = e[4];
    u32 startLba = nt_le32(e + 8);
    if (!ptype || !startLba)
      continue;
    u8 vbr[512];
    if (readFn(ctx, startLba, 1, vbr) && nt_is_ntfs_vbr(vbr)) {
      *partLbaOut = startLba;
      return 1;
    }
  }
  return 0;
}

/* Apply NTFS Update Sequence Array (USA) fixups to a FILE or INDX block. */
static int ntfs_apply_fixup(u8 *buf, u32 bufLen) {
  if (bufLen < 512)
    return 0;
  u16 usaOff = nt_le16(buf + 4);
  u16 usaCnt = nt_le16(buf + 6);
  if (usaCnt < 2 || (u32)usaOff + (u32)usaCnt * 2u > bufLen)
    return 0;
  u16 seq = nt_le16(buf + usaOff);
  u32 sectors = bufLen / 512u;
  if ((u32)(usaCnt - 1u) < sectors)
    sectors = (u32)(usaCnt - 1u);
  for (u32 s = 0; s < sectors; s++) {
    u32 endOff = (s + 1u) * 512u - 2u;
    if (nt_le16(buf + endOff) != seq)
      return 0;
    buf[endOff] = buf[usaOff + 2u + s * 2u];
    buf[endOff + 1u] = buf[usaOff + 2u + s * 2u + 1u];
  }
  return 1;
}

/* Decode NTFS compressed data runlist into `runs[]`. Returns number of runs. */
static int ntfs_parse_runs(const u8 *p, u32 maxLen, NtfsRun *runs,
                           int maxRuns) {
  u32 pos = 0;
  int count = 0;
  u64 curVcn = 0;
  s64 curLcn = 0;

  while (pos < maxLen && count < maxRuns) {
    u8 hdr = p[pos++];
    if (hdr == 0)
      break;
    u32 lenSz = hdr & 0x0Fu;
    u32 offSz = (hdr >> 4) & 0x0Fu;
    if (lenSz == 0 || lenSz > 8 || offSz > 8 || pos + lenSz + offSz > maxLen)
      break;

    u64 rlen = 0;
    for (u32 i = 0; i < lenSz; i++)
      rlen |= (u64)p[pos + i] << (i * 8u);
    pos += lenSz;

    s64 roff = 0;
    if (offSz > 0) {
      for (u32 i = 0; i < offSz; i++)
        roff |= (s64)((u64)p[pos + i] << (i * 8u));
      if (p[pos + offSz - 1] & 0x80u) {
        for (u32 i = offSz; i < 8; i++)
          roff |= (s64)((u64)0xFFu << (i * 8u));
      }
      pos += offSz;
    }

    runs[count].vcnStart = curVcn;
    runs[count].length = rlen;
    if (offSz == 0) {
      runs[count].isSparse = 1;
      runs[count].lcnStart = 0;
    } else {
      curLcn += roff;
      if (curLcn < 0)
        return count;
      runs[count].isSparse = 0;
      runs[count].lcnStart = (u64)curLcn;
    }
    curVcn += rlen;
    count++;
  }
  return count;
}

/* Find an attribute of `attrType` (and unnamed if `unnamedOnly`) inside a fixed-up MFT record. */
static const u8 *ntfs_find_attr(const u8 *rec, u32 recLen, u32 attrType,
                                int unnamedOnly) {
  if (recLen < 48 || rec[0] != 'F' || rec[1] != 'I' || rec[2] != 'L' ||
      rec[3] != 'E')
    return 0;
  u32 off = nt_le16(rec + 20);
  while (off + 16 <= recLen) {
    u32 type = nt_le32(rec + off);
    if (type == 0xFFFFFFFFu)
      break;
    u32 alen = nt_le32(rec + off + 4);
    if (alen < 16 || off + alen > recLen)
      break;
    u8 nameLen = rec[off + 9];
    if (type == attrType && (!unnamedOnly || nameLen == 0))
      return rec + off;
    off += alen;
  }
  return 0;
}

/* Read `byteLen` bytes (multiple of 512) at byte offset `byteOff` from a runlist. */
static int ntfs_read_from_runs(const NtfsVol *v, const NtfsRun *runs,
                               int runCount, u64 byteOff, u8 *out,
                               u32 byteLen) {
  while (byteLen > 0) {
    u64 vcn = byteOff >> v->clusterShift;
    u32 offInClus = (u32)(byteOff & (v->bytesPerCluster - 1u));
    int found = 0;
    for (int i = 0; i < runCount; i++) {
      if (vcn >= runs[i].vcnStart && vcn < runs[i].vcnStart + runs[i].length) {
        u64 clusIdx = vcn - runs[i].vcnStart;
        u32 availInClus = v->bytesPerCluster - offInClus;
        u32 todo = (byteLen < availInClus) ? byteLen : availInClus;
        if (runs[i].isSparse) {
          fu_zero(out, todo);
        } else {
          u64 lcn = runs[i].lcnStart + clusIdx;
          u64 secOff = lcn * v->sectorsPerCluster + (offInClus / 512u);
          u32 lba = v->partLba + (u32)secOff;
          u32 secCnt = (todo + 511u) / 512u;
          if (!v->readSectors(v->ctx, lba, secCnt, out))
            return 0;
        }
        byteOff += todo;
        out += todo;
        byteLen -= todo;
        found = 1;
        break;
      }
    }
    if (!found)
      return 0;
  }
  return 1;
}

static int ntfs_read_mft_record(const NtfsVol *v, u64 recNum, u8 *recBuf) {
  if (v->mftRecSize > 4096 || (v->mftRecSize & 511u) != 0)
    return 0;
  if (!ntfs_read_from_runs(v, v->mftRuns, v->mftRunCount,
                           recNum * v->mftRecSize, recBuf, v->mftRecSize))
    return 0;
  if (recBuf[0] != 'F' || recBuf[1] != 'I' || recBuf[2] != 'L' ||
      recBuf[3] != 'E')
    return 0;
  return ntfs_apply_fixup(recBuf, v->mftRecSize);
}

static void ntfs_utf16_to_ascii(char *dst, u32 dstCap, const u8 *src,
                                u32 charCount) {
  u32 n = 0;
  for (u32 i = 0; i < charCount && n + 1 < dstCap; i++) {
    u16 ch = nt_le16(src + i * 2u);
    dst[n++] = (ch >= 32 && ch < 127) ? (char)ch : '_';
  }
  dst[n] = 0;
}

static int nt_log2_pow2(u32 v, u32 *shiftOut) {
  if (v == 0 || (v & (v - 1u)) != 0)
    return 0;
  u32 s = 0;
  while (v > 1u) {
    v >>= 1;
    s++;
  }
  *shiftOut = s;
  return 1;
}

static int ntfs_mount(NtfsVol *v, NtfsReadFn readFn, void *ctx, u32 partLba) {
  fu_zero(v, sizeof(*v));
  v->readSectors = readFn;
  v->ctx = ctx;
  v->partLba = partLba;

  u8 vbr[512];
  if (!readFn(ctx, partLba, 1, vbr) || !nt_is_ntfs_vbr(vbr))
    return 0;

  v->bytesPerSector = nt_le16(vbr + 0x0B);
  v->sectorsPerCluster = vbr[0x0D];
  if (v->bytesPerSector != 512 || v->sectorsPerCluster == 0)
    return 0;
  v->bytesPerCluster = v->bytesPerSector * v->sectorsPerCluster;
  v->totalSectors = nt_le64(vbr + 0x28);
  v->mftCluster = nt_le64(vbr + 0x30);
  v->volumeSerial = nt_le64(vbr + 0x48);

  signed char cpm = (signed char)vbr[0x40];
  v->mftRecSize = (cpm < 0) ? (1u << (unsigned)(-cpm))
                            : ((u32)cpm * v->bytesPerCluster);
  signed char cpi = (signed char)vbr[0x44];
  v->indexBlockSize = (cpi < 0) ? (1u << (unsigned)(-cpi))
                                : ((u32)cpi * v->bytesPerCluster);

  if (v->mftRecSize < 512 || v->mftRecSize > 4096 || v->indexBlockSize < 512 ||
      v->indexBlockSize > 4096 ||
      !nt_log2_pow2(v->bytesPerCluster, &v->clusterShift) ||
      !nt_log2_pow2(v->indexBlockSize, &v->indexBlockShift))
    return 0;

  /* Bootstrap MFT run #0 to read MFT record 0 ($MFT) directly from mftCluster */
  v->mftRunCount = 1;
  v->mftRuns[0].vcnStart = 0;
  v->mftRuns[0].lcnStart = v->mftCluster;
  v->mftRuns[0].length = 16;
  v->mftRuns[0].isSparse = 0;

  static u8 rec0[4096];
  if (!ntfs_read_mft_record(v, 0, rec0))
    return 0;
  const u8 *dataAttr = ntfs_find_attr(rec0, v->mftRecSize, 0x80, 1);
  if (dataAttr && dataAttr[8] == 1) { /* non-resident $MFT $DATA */
    u32 alen = nt_le32(dataAttr + 4);
    u16 runOff = nt_le16(dataAttr + 32);
    if (runOff < alen) {
      int rc = ntfs_parse_runs(dataAttr + runOff, alen - runOff, v->mftRuns,
                               NTFS_MAX_RUNS);
      if (rc > 0)
        v->mftRunCount = rc;
    }
  }

  /* Best-effort: read $Volume (MFT record 3) $VOLUME_NAME (0x60) */
  if (ntfs_read_mft_record(v, 3, rec0)) {
    const u8 *vn = ntfs_find_attr(rec0, v->mftRecSize, 0x60, 1);
    if (vn && vn[8] == 0) {
      u32 vlen = nt_le32(vn + 16);
      u16 voff = nt_le16(vn + 20);
      if (voff + vlen <= nt_le32(vn + 4))
        ntfs_utf16_to_ascii(v->label, sizeof(v->label), vn + voff, vlen / 2u);
    }
  }
  return 1;
}

/* Walk an array of NTFS Index Entries starting at `p` (length `maxLen`). */
static int ntfs_walk_index_entries(const u8 *p, u32 maxLen, NtfsDirCb cb,
                                   void *cbCtx) {
  u32 pos = 0;
  while (pos + 16 <= maxLen) {
    u64 mftRef = nt_le64(p + pos) & 0x0000FFFFFFFFFFFFULL;
    u16 elen = nt_le16(p + pos + 8);
    u16 keyLen = nt_le16(p + pos + 10);
    u32 flags = nt_le32(p + pos + 12);
    if (elen < 16 || pos + elen > maxLen)
      break;
    if (flags & 2u) /* Last entry marker */
      break;
    if (keyLen >= 66 && pos + 16u + keyLen <= maxLen) {
      const u8 *fn = p + pos + 16; /* $FILE_NAME attribute body */
      u8 nameLen = fn[64];
      u8 nameSpace = fn[65];
      /* Skip DOS-only 8.3 alias entries (namespace == 2) and metafiles (< 16) */
      if (nameSpace != 2 && mftRef >= 16 && nameLen > 0 &&
          66u + (u32)nameLen * 2u <= keyLen) {
        NtfsEntry e;
        fu_zero(&e, sizeof(e));
        e.mftRef = mftRef;
        e.dataSize = nt_le64(fn + 48);
        u32 fileFlags = nt_le32(fn + 56);
        e.isDir = (fileFlags & 0x10000000u) ? 1 : 0;
        ntfs_utf16_to_ascii(e.name, sizeof(e.name), fn + 66, nameLen);
        if (cb && !cb(cbCtx, &e))
          return 0; /* caller requested stop */
      }
    }
    pos += elen;
  }
  return 1;
}

/* List all entries in directory MFT record `dirMft` (both $INDEX_ROOT and $INDEX_ALLOCATION).
 * Caller provides a 4096-byte `workBuf` for INDX block reads. */
static int ntfs_walk_dir(const NtfsVol *v, u64 dirMft, u8 *workBuf,
                         NtfsDirCb cb, void *cbCtx) {
  static u8 rec[4096];
  if (!ntfs_read_mft_record(v, dirMft, rec))
    return 0;

  /* 1. Resident $INDEX_ROOT (0x90) */
  const u8 *ir = ntfs_find_attr(rec, v->mftRecSize, 0x90, 0);
  if (ir && ir[8] == 0) {
    u32 vlen = nt_le32(ir + 16);
    u16 voff = nt_le16(ir + 20);
    if (voff + vlen <= nt_le32(ir + 4) && vlen >= 32) {
      const u8 *body = ir + voff;
      /* Index Root header is 16 bytes, followed by Index Node Header (16 bytes) */
      u32 entOff = nt_le32(body + 16);
      u32 entTotal = nt_le32(body + 20);
      if (16u + entOff < vlen) {
        u32 avail = vlen - (16u + entOff);
        if (entTotal > entOff && entTotal - entOff < avail)
          avail = entTotal - entOff;
        if (!ntfs_walk_index_entries(body + 16u + entOff, avail, cb, cbCtx))
          return 1;
      }
    }
  }

  /* 2. Non-resident $INDEX_ALLOCATION (0xA0) INDX blocks */
  const u8 *ia = ntfs_find_attr(rec, v->mftRecSize, 0xA0, 0);
  if (ia && ia[8] == 1) {
    u32 alen = nt_le32(ia + 4);
    u16 runOff = nt_le16(ia + 32);
    u64 allocSize = nt_le64(ia + 48); /* DataSize */
    if (runOff < alen && allocSize > 0) {
      static NtfsRun runs[NTFS_MAX_RUNS];
      int rc = ntfs_parse_runs(ia + runOff, alen - runOff, runs, NTFS_MAX_RUNS);
      u64 numBlocks = allocSize >> v->indexBlockShift;
      for (u64 b = 0; b < numBlocks; b++) {
        if (!ntfs_read_from_runs(v, runs, rc, b * v->indexBlockSize, workBuf,
                                 v->indexBlockSize))
          break;
        if (workBuf[0] != 'I' || workBuf[1] != 'N' || workBuf[2] != 'D' ||
            workBuf[3] != 'X')
          continue;
        if (!ntfs_apply_fixup(workBuf, v->indexBlockSize))
          continue;
        /* INDX header is 24 bytes, followed by Index Node Header at +24 */
        u32 entOff = nt_le32(workBuf + 24);
        u32 entTotal = nt_le32(workBuf + 28);
        if (24u + entOff < v->indexBlockSize) {
          u32 avail = v->indexBlockSize - (24u + entOff);
          if (entTotal > entOff && entTotal - entOff < avail)
            avail = entTotal - entOff;
          if (!ntfs_walk_index_entries(workBuf + 24u + entOff, avail, cb, cbCtx))
            return 1;
        }
      }
    }
  }
  return 1;
}

typedef struct {
  const char *target;
  int found;
  NtfsEntry result;
} NtFindCtx;

static int nt_find_cb(void *ctx, const NtfsEntry *e) {
  NtFindCtx *fc = (NtFindCtx *)ctx;
  if (nt_eq_ci(e->name, fc->target)) {
    fc->result = *e;
    fc->found = 1;
    return 0;
  }
  return 1;
}

static int ntfs_resolve_path(const NtfsVol *v, const char *path, u8 *workBuf,
                             NtfsEntry *out) {
  fu_zero(out, sizeof(*out));
  out->mftRef = 5; /* NTFS root directory is always MFT record 5 */
  out->isDir = 1;
  out->name[0] = '\\';
  out->name[1] = 0;

  if (!path)
    return 1;
  while (*path == '/' || *path == '\\')
    path++;
  if (!*path)
    return 1;

  u64 curMft = 5;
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

    NtFindCtx fc;
    fu_zero(&fc, sizeof(fc));
    fc.target = comp;
    if (!ntfs_walk_dir(v, curMft, workBuf, nt_find_cb, &fc) || !fc.found)
      return 0;

    *out = fc.result;
    if (*path) {
      if (!fc.result.isDir)
        return 0;
      curMft = fc.result.mftRef;
    }
  }
  return 1;
}

/* Stream file contents (resident or non-resident $DATA) in 4 KiB chunks.
 * Caller provides a 4096-byte `chunkBuf`. */
static int ntfs_read_file(const NtfsVol *v, const NtfsEntry *e, u8 *chunkBuf,
                          NtfsOutFn outFn, void *outCtx) {
  if (!e || e->isDir || !chunkBuf)
    return 0;
  static u8 rec[4096];
  if (!ntfs_read_mft_record(v, e->mftRef, rec))
    return 0;
  const u8 *da = ntfs_find_attr(rec, v->mftRecSize, 0x80, 1);
  if (!da)
    return 0;

  /* Reject compressed/encrypted attributes cleanly rather than returning garbage */
  u16 attrFlags = nt_le16(da + 12);
  if (attrFlags & 0x4001u)
    return 0;

  if (da[8] == 0) { /* Resident $DATA */
    u32 vlen = nt_le32(da + 16);
    u16 voff = nt_le16(da + 20);
    if (voff + vlen > nt_le32(da + 4))
      return 0;
    if (vlen == 0)
      return 1;
    return outFn(outCtx, da + voff, vlen);
  }

  /* Non-resident $DATA */
  u32 alen = nt_le32(da + 4);
  u16 runOff = nt_le16(da + 32);
  u64 dataSize = nt_le64(da + 48);
  if (runOff >= alen)
    return 0;
  if (dataSize == 0)
    return 1;

  NtfsRun runs[NTFS_MAX_RUNS];
  int rc = ntfs_parse_runs(da + runOff, alen - runOff, runs, NTFS_MAX_RUNS);
  if (rc <= 0)
    return 0;

  u64 rem = dataSize;
  for (int r = 0; r < rc && rem > 0; r++) {
    u64 runBytes = runs[r].length * v->bytesPerCluster;
    u64 clusDone = 0;
    while (clusDone < runs[r].length && rem > 0) {
      u32 secOff = 0;
      while (secOff < v->sectorsPerCluster && rem > 0) {
        u32 todoSec = v->sectorsPerCluster - secOff;
        if (todoSec > FERRICUSB_MAX_SECTORS_PER_IO)
          todoSec = FERRICUSB_MAX_SECTORS_PER_IO;
        u64 needSec = (rem + 511u) >> 9;
        if ((u64)todoSec > needSec)
          todoSec = (u32)needSec;
        u32 bytes = todoSec * 512u;
        if ((u64)bytes > rem)
          bytes = (u32)rem;

        if (runs[r].isSparse) {
          fu_zero(chunkBuf, bytes);
        } else {
          u64 lba64 = (u64)v->partLba +
                      (runs[r].lcnStart + clusDone) * v->sectorsPerCluster +
                      secOff;
          if (!v->readSectors(v->ctx, (u32)lba64, todoSec, chunkBuf))
            return 0;
        }
        if (!outFn(outCtx, chunkBuf, bytes))
          return 0;
        rem -= bytes;
        secOff += todoSec;
      }
      clusDone++;
    }
    (void)runBytes;
  }
  return rem == 0;
}

/* Random-access read of up to `len` bytes at `offset` into `out`.
 * Caller provides a 4096-byte `workBuf` (for MFT record + sector bounce).
 * Returns bytes read (>= 0, 0 at/past EOF), or -1 on I/O or format error. */
static int ntfs_read_range(const NtfsVol *v, const NtfsEntry *e, u64 offset,
                           u32 len, u8 *out, u8 *workBuf) {
  if (!e || e->isDir || !workBuf)
    return -1;
  if (len == 0)
    return 0;
  if (!ntfs_read_mft_record(v, e->mftRef, workBuf))
    return -1;
  const u8 *da = ntfs_find_attr(workBuf, v->mftRecSize, 0x80, 1);
  if (!da)
    return -1;

  u16 attrFlags = nt_le16(da + 12);
  if (attrFlags & 0x4001u)
    return -1;

  if (da[8] == 0) { /* Resident $DATA */
    u32 vlen = nt_le32(da + 16);
    u16 voff = nt_le16(da + 20);
    if (voff + vlen > nt_le32(da + 4))
      return -1;
    if (offset >= (u64)vlen)
      return 0;
    u32 avail = vlen - (u32)offset;
    if (len > avail)
      len = avail;
    fu_copy(out, da + voff + (u32)offset, len);
    return (int)len;
  }

  /* Non-resident $DATA */
  u32 alen = nt_le32(da + 4);
  u16 runOff = nt_le16(da + 32);
  u64 dataSize = nt_le64(da + 48);
  if (runOff >= alen)
    return -1;
  if (offset >= dataSize)
    return 0;
  if ((u64)len > dataSize - offset)
    len = (u32)(dataSize - offset);

  static NtfsRun runs[NTFS_MAX_RUNS];
  int rc = ntfs_parse_runs(da + runOff, alen - runOff, runs, NTFS_MAX_RUNS);
  if (rc <= 0)
    return -1;

  u32 done = 0;
  while (done < len) {
    u64 pos = offset + (u64)done;
    u64 vcn = pos >> v->clusterShift;
    u32 offInClus = (u32)(pos & (v->bytesPerCluster - 1u));
    int found = -1;
    for (int i = 0; i < rc; i++) {
      if (vcn >= runs[i].vcnStart && vcn < runs[i].vcnStart + runs[i].length) {
        found = i;
        break;
      }
    }
    if (found < 0)
      return -1;

    u32 availInClus = v->bytesPerCluster - offInClus;
    u32 todo = len - done;
    if (todo > availInClus)
      todo = availInClus;

    if (runs[found].isSparse) {
      fu_zero(out + done, todo);
      done += todo;
      continue;
    }

    u32 secInClus = offInClus >> 9;
    u32 offInSec = offInClus & 511u;
    u64 lba64 = (u64)v->partLba +
                (runs[found].lcnStart + (vcn - runs[found].vcnStart)) *
                    v->sectorsPerCluster +
                secInClus;

    if (offInSec != 0 || todo < 512u) {
      if (!v->readSectors(v->ctx, (u32)lba64, 1, workBuf))
        return -1;
      u32 take = 512u - offInSec;
      if (take > todo)
        take = todo;
      fu_copy(out + done, workBuf + offInSec, take);
      done += take;
    } else {
      u32 secCnt = todo >> 9;
      if (secCnt > FERRICUSB_MAX_SECTORS_PER_IO)
        secCnt = FERRICUSB_MAX_SECTORS_PER_IO;
      if (!v->readSectors(v->ctx, (u32)lba64, secCnt, workBuf))
        return -1;
      u32 take = secCnt * 512u;
      fu_copy(out + done, workBuf, take);
      done += take;
    }
  }
  return (int)done;
}

#endif /* FERRIC_NTFS_CORE_H */
