/* Host ASan/UBSan unit tests for exfat_core.h against a synthetic MBR + exFAT image
 * exercising volume label, nested dirs, long filenames (>15 chars), NoFatChain=1
 * contiguous reads, NoFatChain=0 fragmented FAT chains, and deleted entries. */
#include "exfat_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 128 sectors (64 KiB) virtual disk:
 *   LBA 0:    MBR (Part 1 = type 0x07 at LBA 16)
 *   LBA 16:   exFAT VBR (FatOffset=4, FatLen=4, ClusterHeapOffset=8, spc=2 (1 KiB clusters))
 *   LBA 20:   FAT (4 sectors)
 *   LBA 24:   Cluster 2 (Root Dir)
 *   LBA 26:   Cluster 3 (Subdir "DOCS")
 *   LBA 28:   Cluster 4 (Fragmented file part 1 -> FAT[4]=6)
 *   LBA 30:   Cluster 5 (Contiguous file part 1, NoFatChain=1)
 *   LBA 32:   Cluster 6 (Fragmented file part 2 -> FAT[6]=0xFFFFFFFF)
 *   LBA 34:   Cluster 7 (Contiguous file part 2? Wait: contiguous uses 5,6 -> put frag on 4->7!)
 */
static u8 g_disk[128 * 512];

static int mem_read(void *ctx, u32 lba, u32 count, u8 *buf) {
  (void)ctx;
  if (lba + count > 128)
    return 0;
  memcpy(buf, g_disk + lba * 512, count * 512);
  return 1;
}

static void put_le16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void put_le32(u8 *p, u32 v) {
  p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void put_le64(u8 *p, u64 v) {
  put_le32(p, (u32)v);
  put_le32(p + 4, (u32)(v >> 32));
}

static void write_utf16(u8 *p, const char *s, int maxChars) {
  for (int i = 0; i < maxChars && s[i]; i++)
    put_le16(p + i * 2, (u16)(u8)s[i]);
}

static void add_entry_set(u8 *dir, int *slot, const char *name, u16 attr,
                          u32 firstCluster, u64 size, int noFatChain) {
  int nlen = (int)strlen(name);
  int fnEntries = (nlen + 14) / 15;
  u8 *e = dir + (*slot) * 32;
  e[0] = 0x85;
  e[1] = (u8)(1 + fnEntries);
  put_le16(e + 4, attr);
  (*slot)++;

  u8 *se = dir + (*slot) * 32;
  se[0] = 0xC0;
  se[1] = noFatChain ? 0x03 : 0x01;
  se[3] = (u8)nlen;
  put_le64(se + 8, size);
  put_le32(se + 20, firstCluster);
  put_le64(se + 24, size);
  (*slot)++;

  for (int f = 0; f < fnEntries; f++) {
    u8 *fe = dir + (*slot) * 32;
    fe[0] = 0xC1;
    write_utf16(fe + 2, name + f * 15, 15);
    (*slot)++;
  }
}

typedef struct {
  u8 buf[4096];
  u32 len;
} OutBuf;

static int collect_out(void *ctx, const u8 *data, u32 len) {
  OutBuf *o = (OutBuf *)ctx;
  assert(o->len + len <= sizeof(o->buf));
  memcpy(o->buf + o->len, data, len);
  o->len += len;
  return 1;
}

int main(void) {
  memset(g_disk, 0, sizeof(g_disk));

  /* MBR at LBA 0 */
  g_disk[510] = 0x55;
  g_disk[511] = 0xAA;
  g_disk[446 + 4] = 0x07;        /* NTFS/exFAT */
  put_le32(g_disk + 446 + 8, 16); /* Start LBA = 16 */
  put_le32(g_disk + 446 + 12, 112);

  /* exFAT VBR at LBA 16 */
  u8 *vbr = g_disk + 16 * 512;
  memcpy(vbr + 3, "EXFAT   ", 8);
  put_le64(vbr + 0x40, 16);
  put_le64(vbr + 0x48, 112);
  put_le32(vbr + 0x50, 4);   /* FatOffset = 4 (LBA 20) */
  put_le32(vbr + 0x54, 4);   /* FatLength = 4 */
  put_le32(vbr + 0x58, 8);   /* ClusterHeapOffset = 8 (LBA 24) */
  put_le32(vbr + 0x5C, 40);  /* ClusterCount = 40 */
  put_le32(vbr + 0x60, 2);   /* RootCluster = 2 */
  put_le32(vbr + 0x64, 0x12345678u);
  vbr[0x6C] = 9;             /* 512 bytes/sector */
  vbr[0x6D] = 1;             /* 2 sectors/cluster = 1024 bytes */
  vbr[0x6E] = 1;
  vbr[510] = 0x55;
  vbr[511] = 0xAA;

  /* FAT at LBA 20: Cluster 2 (root)=EOF, Cluster 3 (subdir)=EOF, Cluster 4 -> 7 -> EOF */
  u8 *fat = g_disk + 20 * 512;
  put_le32(fat + 2 * 4, 0xFFFFFFFFu);
  put_le32(fat + 3 * 4, 0xFFFFFFFFu);
  put_le32(fat + 4 * 4, 7u);
  put_le32(fat + 7 * 4, 0xFFFFFFFFu);

  /* Root dir at Cluster 2 (LBA 24) */
  u8 *root = g_disk + 24 * 512;
  int slot = 0;
  /* Volume label "KINGSTON64" */
  root[0] = 0x83;
  root[1] = 10;
  write_utf16(root + 2, "KINGSTON64", 10);
  slot++;
  /* Deleted entry (0x05) should be skipped */
  root[slot * 32] = 0x05;
  slot++;
  /* Subdirectory "Docs" at Cluster 3 */
  add_entry_set(root, &slot, "Docs", 0x10, 3, 1024, 0);
  /* Contiguous file (NoFatChain=1) across Clusters 5 & 6 (1500 bytes) */
  add_entry_set(root, &slot, "LongFileName_Contiguous_Test.bin", 0x20, 5, 1500, 1);

  /* Subdir "Docs" at Cluster 3 (LBA 26) */
  u8 *sub = g_disk + 26 * 512;
  int sslot = 0;
  /* Fragmented file (NoFatChain=0) across Clusters 4 -> 7 (1200 bytes) */
  add_entry_set(sub, &sslot, "hello_fragmented.txt", 0x20, 4, 1200, 0);

  /* Populate file data */
  /* Cluster 5 (LBA 30) & Cluster 6 (LBA 32) */
  memset(g_disk + 30 * 512, 'A', 1024);
  memset(g_disk + 32 * 512, 'B', 1024);
  /* Cluster 4 (LBA 28) & Cluster 7 (LBA 34) */
  memset(g_disk + 28 * 512, 'X', 1024);
  memset(g_disk + 34 * 512, 'Y', 1024);

  /* Test partition discovery & mount */
  u32 partLba = 0;
  assert(exfat_find_partition(mem_read, 0, &partLba) == 1);
  assert(partLba == 16);

  ExfatVol vol;
  assert(exfat_mount(&vol, mem_read, 0, partLba) == 1);
  assert(!strcmp(vol.label, "KINGSTON64"));
  assert(vol.bytesPerCluster == 1024 && vol.clusterCount == 40);

  /* Test contiguous file with >15 char filename (case-insensitive) */
  ExfatEntry e;
  assert(exfat_resolve_path(&vol, "/longfilename_contiguous_test.bin", &e) == 1);
  assert(!e.isDir && e.noFatChain == 1 && e.dataLength == 1500);
  OutBuf out;
  u8 bounce[4096];
  memset(&out, 0, sizeof(out));
  assert(exfat_read_file(&vol, &e, bounce, collect_out, &out) == 1);
  assert(out.len == 1500);
  for (u32 i = 0; i < 1024; i++) assert(out.buf[i] == 'A');
  for (u32 i = 1024; i < 1500; i++) assert(out.buf[i] == 'B');

  /* Test nested fragmented file (Cluster 4 -> 7) */
  assert(exfat_resolve_path(&vol, "\\DOCS\\HELLO_FRAGMENTED.TXT", &e) == 1);
  assert(!e.isDir && e.noFatChain == 0 && e.dataLength == 1200);
  memset(&out, 0, sizeof(out));
  assert(exfat_read_file(&vol, &e, bounce, collect_out, &out) == 1);
  assert(out.len == 1200);
  for (u32 i = 0; i < 1024; i++) assert(out.buf[i] == 'X');
  for (u32 i = 1024; i < 1200; i++) assert(out.buf[i] == 'Y');

  /* Random-access reads (exfat_read_range): fragmented & contiguous cross-cluster */
  u8 rng[32];
  int got = exfat_read_range(&vol, &e, 1020, 10, rng, bounce);
  assert(got == 10);
  for (int i = 0; i < 4; i++) assert(rng[i] == 'X');
  for (int i = 4; i < 10; i++) assert(rng[i] == 'Y');
  assert(exfat_read_range(&vol, &e, 1196, 16, rng, bounce) == 4);
  assert(exfat_read_range(&vol, &e, 1200, 8, rng, bounce) == 0);

  assert(exfat_resolve_path(&vol, "/longfilename_contiguous_test.bin", &e) == 1);
  got = exfat_read_range(&vol, &e, 1020, 10, rng, bounce);
  assert(got == 10);
  for (int i = 0; i < 4; i++) assert(rng[i] == 'A');
  for (int i = 4; i < 10; i++) assert(rng[i] == 'B');

  /* Non-existent path must fail cleanly */
  assert(exfat_resolve_path(&vol, "\\DOCS\\NOPE.TXT", &e) == 0);

  printf("ALL EXFAT CORE TESTS PASS\n");
  return 0;
}
