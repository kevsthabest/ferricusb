/* Host ASan/UBSan unit tests for ntfs_core.h:
 * - MBR + NTFS VBR discovery & mount
 * - USA fixup verification on FILE and INDX records
 * - Compressed data runlist decoding (positive/negative signed deltas + sparse)
 * - $Volume label, $INDEX_ROOT + $INDEX_ALLOCATION directory walk, DOS-8.3 skip
 * - Resident $DATA and multi-run non-resident $DATA streaming */
#include "ntfs_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 256 sectors (128 KiB), Partition at LBA 16, 4096-byte clusters (8 sectors/cluster) */
static u8 g_disk[256 * 512];

static int mem_read(void *ctx, u32 lba, u32 count, u8 *buf) {
  (void)ctx;
  if (lba + count > 256)
    return 0;
  memcpy(buf, g_disk + lba * 512, count * 512);
  return 1;
}

static void put16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void put32(u8 *p, u32 v) {
  p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void put64(u8 *p, u64 v) { put32(p, (u32)v); put32(p + 4, (u32)(v >> 32)); }

static void init_file_rec(u8 *rec, u16 usaSeq) {
  memset(rec, 0, 1024);
  memcpy(rec, "FILE", 4);
  put16(rec + 4, 48); /* usaOff = 48 */
  put16(rec + 6, 3);  /* usaCnt = 3 (seq + 2 sectors) */
  put16(rec + 20, 56); /* firstAttrOff = 56 */
  put16(rec + 22, 1);  /* in-use */
  put16(rec + 48, usaSeq);
  put32(rec + 56, 0xFFFFFFFFu);
}

static void seal_fixup(u8 *buf, u32 len) {
  u16 usaOff = nt_le16(buf + 4);
  u16 seq = nt_le16(buf + usaOff);
  u32 secs = len / 512u;
  for (u32 s = 0; s < secs; s++) {
    u32 endOff = (s + 1u) * 512u - 2u;
    buf[usaOff + 2 + s * 2] = buf[endOff];
    buf[usaOff + 2 + s * 2 + 1] = buf[endOff + 1];
    put16(buf + endOff, seq);
  }
}

static u8 *append_res_attr(u8 *rec, u32 type, const u8 *val, u32 vlen) {
  u32 off = nt_le16(rec + 20);
  while (nt_le32(rec + off) != 0xFFFFFFFFu)
    off += nt_le32(rec + off + 4);
  u32 alen = (24 + vlen + 7u) & ~7u;
  u8 *a = rec + off;
  memset(a, 0, alen);
  put32(a, type);
  put32(a + 4, alen);
  a[8] = 0; /* resident */
  put32(a + 16, vlen);
  put16(a + 20, 24);
  if (vlen)
    memcpy(a + 24, val, vlen);
  put32(rec + off + alen, 0xFFFFFFFFu);
  return a;
}

static u8 *append_nonres_attr(u8 *rec, u32 type, u64 dataSize, const u8 *runs,
                              u32 runLen) {
  u32 off = nt_le16(rec + 20);
  while (nt_le32(rec + off) != 0xFFFFFFFFu)
    off += nt_le32(rec + off + 4);
  u32 alen = (64 + runLen + 7u) & ~7u;
  u8 *a = rec + off;
  memset(a, 0, alen);
  put32(a, type);
  put32(a + 4, alen);
  a[8] = 1; /* non-resident */
  put16(a + 32, 64); /* runOff */
  put64(a + 48, dataSize);
  memcpy(a + 64, runs, runLen);
  put32(rec + off + alen, 0xFFFFFFFFu);
  return a;
}

static u32 write_idx_entry(u8 *p, u64 mftRef, const char *name, u8 ns,
                           u64 size, int isDir) {
  u32 nlen = (u32)strlen(name);
  u32 keyLen = 66 + nlen * 2;
  u32 elen = (16 + keyLen + 7u) & ~7u;
  memset(p, 0, elen);
  put64(p, mftRef);
  put16(p + 8, (u16)elen);
  put16(p + 10, (u16)keyLen);
  put32(p + 12, 0); /* flags */
  u8 *fn = p + 16;
  put64(fn + 48, size);
  put32(fn + 56, isDir ? 0x10000000u : 0x20u);
  fn[64] = (u8)nlen;
  fn[65] = ns;
  for (u32 i = 0; i < nlen; i++)
    put16(fn + 66 + i * 2, (u16)(u8)name[i]);
  return elen;
}

typedef struct {
  u8 buf[16384];
  u32 len;
} OutBuf;

static int collect(void *ctx, const u8 *d, u32 n) {
  OutBuf *o = (OutBuf *)ctx;
  assert(o->len + n <= sizeof(o->buf));
  memcpy(o->buf + o->len, d, n);
  o->len += n;
  return 1;
}

int main(void) {
  /* 1. Unit-test runlist decoder directly (normal, negative delta, sparse) */
  /* Run0: len=2, lcn=+10; Run1: len=1, sparse; Run2: len=3, lcn delta=-4 (->6) */
  u8 rtest[] = {0x11, 0x02, 0x0A, 0x01, 0x01, 0x11, 0x03, 0xFC, 0x00};
  NtfsRun runs[8];
  int rc = ntfs_parse_runs(rtest, sizeof(rtest), runs, 8);
  assert(rc == 3);
  assert(runs[0].vcnStart == 0 && runs[0].lcnStart == 10 && runs[0].length == 2 && !runs[0].isSparse);
  assert(runs[1].vcnStart == 2 && runs[1].isSparse && runs[1].length == 1);
  assert(runs[2].vcnStart == 3 && runs[2].lcnStart == 6 && runs[2].length == 3 && !runs[2].isSparse);

  /* 2. Build full synthetic MBR + NTFS volume */
  memset(g_disk, 0, sizeof(g_disk));
  g_disk[510] = 0x55;
  g_disk[511] = 0xAA;
  g_disk[446 + 4] = 0x07;
  put32(g_disk + 446 + 8, 16);
  put32(g_disk + 446 + 12, 240);

  /* NTFS VBR at LBA 16 (cluster 0 = LBA 16, cluster size = 4096 = 8 sectors) */
  u8 *vbr = g_disk + 16 * 512;
  memcpy(vbr + 3, "NTFS    ", 8);
  put16(vbr + 0x0B, 512);
  vbr[0x0D] = 8; /* 8 sectors/cluster = 4096 B */
  put64(vbr + 0x28, 240);
  put64(vbr + 0x30, 2); /* $MFT at cluster 2 (LBA 32) */
  vbr[0x40] = (u8)(-10); /* 1024-byte MFT records */
  vbr[0x44] = 1;         /* 1 cluster (4096-byte) INDX blocks */
  put64(vbr + 0x48, 0xAABBCCDD11223344ULL);
  vbr[510] = 0x55;
  vbr[511] = 0xAA;

  /* $MFT starts at cluster 2 (LBA 32..63, 4 clusters = 16 MFT records? Let's use 6 clusters = 24 records!) */
  u8 *mft = g_disk + (16 + 2 * 8) * 512;

  /* MFT 0 ($MFT): non-resident $DATA at cluster 2, length 6 clusters */
  u8 *r0 = mft + 0 * 1024;
  init_file_rec(r0, 1);
  u8 mftRun[] = {0x11, 0x06, 0x02, 0x00};
  append_nonres_attr(r0, 0x80, 6 * 4096, mftRun, sizeof(mftRun));
  seal_fixup(r0, 1024);

  /* MFT 3 ($Volume): $VOLUME_NAME "VENTOY" */
  u8 *r3 = mft + 3 * 1024;
  init_file_rec(r3, 2);
  u8 vname[12] = {'V', 0, 'E', 0, 'N', 0, 'T', 0, 'O', 0, 'Y', 0};
  append_res_attr(r3, 0x60, vname, sizeof(vname));
  seal_fixup(r3, 1024);

  /* MFT 5 (Root Dir): $INDEX_ROOT with "readme.txt" (MFT 16) + $INDEX_ALLOCATION at cluster 10 with "big.bin" (MFT 17) */
  u8 *r5 = mft + 5 * 1024;
  init_file_rec(r5, 3);
  u8 irBody[512];
  memset(irBody, 0, sizeof(irBody));
  put32(irBody + 16, 16); /* entOff = 16 from node header (+16) */
  u32 p = 32;
  /* DOS-only 8.3 entry (ns=2) should be skipped */
  p += write_idx_entry(irBody + p, 16, "README~1.TXT", 2, 11, 0);
  /* Win32 entry (ns=1) */
  p += write_idx_entry(irBody + p, 16, "readme.txt", 1, 11, 0);
  /* Last entry */
  put16(irBody + p + 8, 16);
  put32(irBody + p + 12, 2);
  p += 16;
  put32(irBody + 20, p - 16); /* entTotal */
  append_res_attr(r5, 0x90, irBody, p);

  u8 iaRun[] = {0x11, 0x01, 0x0A, 0x00}; /* cluster 10, len 1 */
  append_nonres_attr(r5, 0xA0, 4096, iaRun, sizeof(iaRun));
  seal_fixup(r5, 1024);

  /* INDX block at cluster 10 (LBA 16 + 80 = 96) */
  u8 *indx = g_disk + (16 + 10 * 8) * 512;
  memset(indx, 0, 4096);
  memcpy(indx, "INDX", 4);
  put16(indx + 4, 40);  /* usaOff */
  put16(indx + 6, 9);   /* usaCnt = 1 + 8 sectors */
  put16(indx + 40, 7);  /* seq = 7 */
  put32(indx + 24, 40); /* entOff relative to +24 -> offset 64 */
  u32 ip = 64;
  ip += write_idx_entry(indx + ip, 17, "big_multi_run.bin", 1, 5000, 0);
  put16(indx + ip + 8, 16);
  put32(indx + ip + 12, 2);
  ip += 16;
  put32(indx + 28, ip - 24);
  seal_fixup(indx, 4096);

  /* MFT 16: resident file "readme.txt" ("Hello NTFS!") */
  u8 *r16 = mft + 16 * 1024;
  init_file_rec(r16, 4);
  append_res_attr(r16, 0x80, (const u8 *)"Hello NTFS!", 11);
  seal_fixup(r16, 1024);

  /* MFT 17: non-resident 5000-byte file spanning cluster 12 (4096 'M') + cluster 15 (904 'N') */
  u8 *r17 = mft + 17 * 1024;
  init_file_rec(r17, 5);
  u8 f17Run[] = {0x11, 0x01, 0x0C, 0x11, 0x01, 0x03, 0x00}; /* clus 12 (len 1), clus 12+3=15 (len 1) */
  append_nonres_attr(r17, 0x80, 5000, f17Run, sizeof(f17Run));
  seal_fixup(r17, 1024);

  memset(g_disk + (16 + 12 * 8) * 512, 'M', 4096);
  memset(g_disk + (16 + 15 * 8) * 512, 'N', 4096);

  /* Mount & verify */
  u32 partLba = 0;
  assert(ntfs_find_partition(mem_read, 0, &partLba) == 1 && partLba == 16);
  NtfsVol vol;
  assert(ntfs_mount(&vol, mem_read, 0, partLba) == 1);
  assert(!strcmp(vol.label, "VENTOY") && vol.mftRecSize == 1024 &&
         vol.bytesPerCluster == 4096);

  /* Read resident file from $INDEX_ROOT */
  u8 workBuf[4096];
  NtfsEntry e;
  assert(ntfs_resolve_path(&vol, "\\README.TXT", workBuf, &e) == 1);
  assert(!e.isDir && e.mftRef == 16);
  OutBuf out;
  memset(&out, 0, sizeof(out));
  assert(ntfs_read_file(&vol, &e, workBuf, collect, &out) == 1);
  assert(out.len == 11 && !memcmp(out.buf, "Hello NTFS!", 11));

  /* Read non-resident multi-run file from $INDEX_ALLOCATION INDX block */
  assert(ntfs_resolve_path(&vol, "/big_multi_run.bin", workBuf, &e) == 1);
  assert(!e.isDir && e.mftRef == 17);
  memset(&out, 0, sizeof(out));
  assert(ntfs_read_file(&vol, &e, workBuf, collect, &out) == 1);
  assert(out.len == 5000);
  for (u32 i = 0; i < 4096; i++) assert(out.buf[i] == 'M');
  for (u32 i = 4096; i < 5000; i++) assert(out.buf[i] == 'N');

  /* Random-access reads (ntfs_read_range): cross-cluster unaligned, EOF clamp, resident */
  u8 rng[32];
  int got = ntfs_read_range(&vol, &e, 4090, 16, rng, workBuf);
  assert(got == 16);
  for (int i = 0; i < 6; i++) assert(rng[i] == 'M');
  for (int i = 6; i < 16; i++) assert(rng[i] == 'N');
  assert(ntfs_read_range(&vol, &e, 4995, 20, rng, workBuf) == 5);
  assert(ntfs_read_range(&vol, &e, 5000, 10, rng, workBuf) == 0);

  assert(ntfs_resolve_path(&vol, "\\readme.txt", workBuf, &e) == 1);
  got = ntfs_read_range(&vol, &e, 6, 10, rng, workBuf);
  assert(got == 5 && !memcmp(rng, "NTFS!", 5));

  printf("ALL NTFS CORE TESTS PASS\n");
  return 0;
}
