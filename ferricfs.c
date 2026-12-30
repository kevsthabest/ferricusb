/* ferricfs.c - FERRICFS.VXD: Read-only Win98 SE IFSMGR Installable File System
 * Driver for NTFS and exFAT volumes on any IOS block device (USB sticks via
 * FERRICUS.PDR, fixed/removable disks, etc.).
 *
 * Loaded statically via SYSTEM.INI [386Enh] device=FERRICFS.VXD.
 * Registers with IFSMGR after VFAT so FAT12/16/32 drives are untouched and
 * NTFS/exFAT volumes mount automatically as native Explorer drive letters.
 * All write/modify operations return E_WRPROT (19) for zero data-loss risk. */

#include "ferricusb_proto.h"
#include "exfat_core.h"
#include "ntfs_core.h"

typedef signed int s32;
typedef signed short s16;

/* ========================= Win98 IFSMGR & IOS ABI ========================= */

#pragma pack(push, 4)
struct ioreq {
  u32 length;          /* ir_length / ir_attr */
  u8 flags;
  u8 user;
  u16 sfn;
  u32 pid;
  struct ppath *ppath;
  u32 aux1;            /* ir_vfunc / ir_hfunc / ir_ppath2 / ir_volh */
  u8 *data;
  u16 options;
  s16 error;
  void *rh;
  void *fh;
  u32 pos;             /* ir_pos / ir_size / ir_attr2 */
  u32 aux2;            /* ir_mntdrv / ir_dostime / ir_numfree / ir_cregptr */
  u32 aux3;
  void *pev;
  u32 fsd[16];
};
#pragma pack(pop)

struct ppath {
  u16 total;
  u16 prefix;
  u16 el[1];
};

typedef int (__cdecl *fsfn)(struct ioreq *);

struct hfunc {
  fsfn read, write;
  const void *misc;
};

#pragma pack(push, 1)
struct volfunc {
  u16 version;
  u8 revision, size;
  fsfn fn[15];
};

struct hndlmisc {
  u16 version;
  u8 revision, size;
  fsfn fn[8];
};

struct srch_entry {
  u8 drive;
  char pattern[11];
  u8 sattr;
  u8 local[4];
  u8 rsv[4];
  u8 attr;
  u16 time;
  u16 date;
  u32 size;
  char name[13];
};

struct mid {
  u16 level;
  u32 serial;
  char label[11];
  char fstype[8];
};

struct ilb {
  u32 service_rtn, dprintf_rtn, wait_10th_sec, internal_request, io_criteria_rtn;
  u32 int_io_criteria_rtn, dvt, ios_mem_virt, enqueue_iop, dequeue_iop, rsv1, rsv2;
  u16 flags;
  u8 driver_numb, rsv3;
};

struct drp {
  char eyecatch[8];
  u32 lgn, aer, ilb;
  char name[16];
  u8 revision;
  u32 feature_code;
  u16 if_requirements;
  u8 bus_type;
  u16 reg_result;
  u32 reference_data;
  u8 rsv1[2];
  u32 rsv2;
};

struct isp_iop {
  u16 func, result;
  u16 size;
  u32 delta;
  u32 iop;
  u8 flags, pad;
};

struct isp_free {
  u16 func, result;
  u32 ptr;
};

struct isp_gfnd {
  u16 func, result;
  u32 offset, found;
  u8 type, pad[3];
};

struct vrp {
  u32 demand_flags, event_flags;
  u16 max_sgd, max_req_size;
  u32 delta_to_ior, block_size, fsd_hvol, fsd_entry, device_handle, partition_offset;
  u32 next_vrp, logical_handle, rsv;
};

struct ior {
  u32 next;
  u16 func, status;
  u32 flags, callback, start[2], xfer_count, buffer, private_client, private_ios;
  u32 private_port;
  u32 usage[5];
  u32 req_req_handle, req_vol_handle, sgd_lin_phys;
  u8 num_sgds, vol_designtr;
  u16 ios_private_1;
  u32 rsv[2];
};

struct aep {
  u16 func, result;
};
#pragma pack(pop)

_Static_assert(sizeof(struct isp_gfnd) == 16, "isp_gfnd must be 16 bytes");

#define IFS_VERSION       0x030A
#define IFS_REVISION      0x10
#define IFSMGRVERSION     0x22

#define IR_FSD_MOUNT      0
#define IR_FSD_VERIFY     2
#define IR_FSD_UNLOAD     3

#define ACCESS_MODE       0x0007
#define ACT_EXISTS_OPEN   0x01
#define ACT_TRUNCATE      0x02
#define ACT_CREATE        0x10
#define R0_SWAPPER_CALL   0x1000
#define R0_MM_READ_WRITE  0x8000

#define FA_RDONLY         0x01
#define FA_HIDDEN         0x02
#define FA_SYSTEM         0x04
#define FA_LABEL          0x08
#define FA_DIR            0x10
#define FA_ARCH           0x20
#define FF_WILDCARDS      0x80000000UL

#define UFLG_META         0x01
#define UFLG_NT           0x02
#define UFLG_NT_DOS       0x04

#define E_INVFUNC         1
#define E_NOTFOUND        2
#define E_NOPATH          3
#define E_ACCESS          5
#define E_NOMEM           8
#define E_BADFORMAT       11
#define E_NOTSAME         17
#define E_NOMORE          18
#define E_WRPROT          19
#define E_NOTREADY        21
#define E_GENFAIL         31
#define E_NOTSUPP         50
#define E_EXISTS          80
#define E_VOLEXISTS       284

#define DRP_FSD                   0x00000004UL
#define ISP_CREATE_IOP            2
#define ISP_DEALLOC_MEM           4
#define ISP_GET_FIRST_NEXT_DCB    8
#define ISP_MUST_SUCCEED          0x02
#define IOR_READ                  0
#define IOR_GEN_IOCTL             0x0D
#define IORF_HIGH_PRIORITY        0x0001
#define IORF_BYPASS_VOLTRK        0x0008
#define IORF_16BIT_IOCTL          0x0010
#define IORF_DOUBLE_BUFFER        0x0040
#define IORF_VERSION_002          0x0400
#define IORF_LOGICAL_START_SECTOR 0x80000UL
#define IORS_ERROR                0x10
#define DCB_DEV_REMOVABLE         0x04
#define DCB_DEV_PHYSICAL          0x8000u
#define IOR_PENDING(r) (*(volatile u32 *)((u8 *)(r) + 0x58))

/* ========================= Assembly Thunks ========================= */

extern u32 __cdecl vx_ifs_version(void);
extern u32 __cdecl vx_get_ddb(const char *name8);
extern u32 __cdecl vx_sem_create(void);
extern void __cdecl vx_sem_wait(u32 sem);
extern void __cdecl vx_sem_signal(u32 sem);
extern u32 __cdecl vx_thread(void);
extern void *__cdecl vx_heap_alloc(u32 size, u32 flags);
extern void __cdecl vx_heap_free(void *p, u32 flags);
extern void __cdecl vx_block(u32 id, u32 flags);
extern u32 __cdecl vx_pagelock(u32 page, u32 pages, u32 flags);
extern u32 __cdecl vx_pageunlock(u32 page, u32 pages, u32 flags);
extern u32 __cdecl vx_map_flat(void *client_regs, u32 segofs);
extern u32 __cdecl vx_dostime(void);
extern int __cdecl vx_metamatch(const u16 *pat, const u16 *name, u32 flags);
extern int __cdecl vx_register_mount(fsfn fn, u32 version, u32 def);
extern void __cdecl vx_ios_register(struct drp *d);
extern void __cdecl vx_ios_send(struct ior *r, u32 dcb);
extern u32 __cdecl vx_call1(u32 fn, void *arg);
extern void __cdecl vx_iorcb(void);
extern void __cdecl vx_cli(void);
extern void __cdecl vx_sti(void);

/* ========================= Driver State ========================= */

#define FS_NONE  0
#define FS_NTFS  1
#define FS_EXFAT 2

typedef struct FsVol {
  struct FsVol *next;
  struct vrp *vrp;
  u32 dcb;
  struct ior *ior;
  u8 drive;
  u8 probe;
  u8 dead;
  u8 fsType;
  u32 refs;
  u32 serial;
  char label[32];
  u32 clusterBytes;
  u32 clusterShift;
  u32 totalClusters;
  union {
    NtfsVol ntfs;
    ExfatVol exfat;
  } u;
} FsVol;

typedef struct {
  u8 fsType;
  u8 isDir;
  u8 attr;
  u8 pad;
  u64 size;
  NtfsEntry nt;
  ExfatEntry ef;
} FsNode;

typedef struct {
  FsVol *vol;
  FsNode node;
} FsHandle;

typedef struct FsItem {
  struct FsItem *next;
  u8 isDir;
  u8 attr;
  u64 size;
  char name[256];
} FsItem;

typedef struct {
  FsVol *vol;
  FsItem *head;
  u8 labelOnly;
} FsFind;

#define NSRCH 16
typedef struct {
  FsVol *vol;
  u32 gen;
  u32 used;
  u8 sattr;
  char pat[11];
  FsItem *head;
} FsSrch;

static u32 g_sem = 0;
static u32 g_semOwner = 0;
static u32 g_semDepth = 0;
static u8 *g_ioBuf = 0;    /* 4 KiB bounce buffer for IOS sector reads */
static u8 *g_workBuf = 0;  /* 4 KiB work buffer for NTFS/exFAT engines */
static FsVol *g_vols = 0;
static FsSrch g_srch[NSRCH];
static u32 g_srchGen = 0;
static u32 g_srchClock = 0;
static struct ilb g_ilb;
/* Path scratch buffers guarded by g_sem (keeps Win98 Ring-0 stack frames tiny) */
static char g_fullPath[260];
static char g_parentPath[260];
static char g_lastAscii[260];
static u16 g_lastPat[260];
static u16 g_tmpU16[260];
static FerricDiag g_diagSnap;
static FerricDcbList g_dcbSnap;
extern FerricFsDiag g_fsdiag;

static void __cdecl ferr_aer(struct aep *a) { a->result = 0; }

static struct drp g_drp = {
  {'X', 'X', 'X', 'X', 'X', 'X', 'X', 'X'}, DRP_FSD, 0, 0,
  "FerricFS RO FSD ", 1, 0, 0xFF, 0, 0, 0, {0, 0}, 0
};

static void *zalloc(u32 n) {
  void *p = vx_heap_alloc(n, 0);
  if (p)
    fu_zero(p, n);
  return p;
}

static void enter(void) {
  if (!g_sem)
    return;
  u32 t = vx_thread();
  if (g_semDepth && g_semOwner == t) {
    g_semDepth++;
    return;
  }
  vx_sem_wait(g_sem);
  g_semOwner = t;
  g_semDepth = 1;
}

static void leave(void) {
  if (!g_sem)
    return;
  if (g_semDepth && --g_semDepth == 0) {
    g_semOwner = 0;
    vx_sem_signal(g_sem);
  }
}

static int ret_ir(struct ioreq *ir, int e) {
  ir->error = (s16)e;
  return e;
}

/* ========================= IOS Block I/O ========================= */

static int ios_read_sectors(FsVol *w, u32 lba, u32 count, u8 *buf) {
  struct ior *r = w->ior;
  while (count > 0) {
    u32 chunk = (count > FERRICUSB_MAX_SECTORS_PER_IO)
                    ? FERRICUSB_MAX_SECTORS_PER_IO
                    : count;
    r->next = 0;
    r->func = IOR_READ;
    r->status = 0;
    r->flags = IORF_VERSION_002 | IORF_HIGH_PRIORITY | IORF_LOGICAL_START_SECTOR;
    if (w->probe)
      r->flags |= IORF_BYPASS_VOLTRK;
    r->callback = (u32)vx_iorcb;
    r->start[0] = lba;
    r->start[1] = 0;
    r->xfer_count = chunk;
    r->buffer = (u32)g_ioBuf;
    r->req_req_handle = (u32)r;
    r->req_vol_handle = (u32)w->vrp;
    r->sgd_lin_phys = (u32)r + 0x60;
    r->num_sgds = 0;
    r->vol_designtr = w->drive;
    if (g_ilb.io_criteria_rtn && vx_call1(g_ilb.io_criteria_rtn, r))
      r->flags |= IORF_DOUBLE_BUFFER;
    IOR_PENDING(r) = 1;
    g_fsdiag.iosReadCalls++;
    vx_ios_send(r, w->dcb);
    vx_cli();
    while (IOR_PENDING(r))
      vx_block((u32)r, 1);
    vx_sti();
    g_fsdiag.lastIorStatus = r->status;
    if (r->status >= IORS_ERROR)
      return 0;
    if (lba == 0)
      g_fsdiag.lastVbrSig = *(const u32 *)g_ioBuf;
    fu_copy(buf, g_ioBuf, chunk * 512u);
    lba += chunk;
    count -= chunk;
    buf += chunk * 512u;
  }
  return 1;
}

static int dev_read_cb(void *ctx, u32 lba, u32 count, u8 *buf) {
  return ios_read_sectors((FsVol *)ctx, lba, count, buf);
}

/* ========================= Name & Helper Utilities ========================= */

static char ascii_upper(char c) {
  return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static void str_copy(char *dst, u32 cap, const char *src) {
  u32 i = 0;
  while (src[i] && i + 1 < cap) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = 0;
}

static int is_valid_83_char(char c) {
  if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
    return 1;
  switch (c) {
  case '$': case '%': case '\'': case '-': case '_': case '@':
  case '~': case '`': case '!':  case '(': case ')': case '{':
  case '}': case '^': case '#':  case '&':
    return 1;
  default:
    return 0;
  }
}

/* Build a deterministic 8.3 short name (e.g. "WIN11_~1.ISO") into `out` (13 B). */
static void make_83_name(const char *src, char out[13]) {
  if (src[0] == '.' && (src[1] == 0 || (src[1] == '.' && src[2] == 0))) {
    str_copy(out, 13, src);
    return;
  }
  const char *lastDot = 0;
  for (const char *p = src; *p; p++)
    if (*p == '.')
      lastDot = p;
  if (lastDot == src)
    lastDot = 0;

  char base[9], ext[4];
  u32 bi = 0, ei = 0;
  int lossy = 0;
  for (const char *p = src; *p && p != lastDot; p++) {
    if (*p == ' ' || *p == '.') {
      lossy = 1;
      continue;
    }
    char c = ascii_upper(*p);
    if (!is_valid_83_char(c)) {
      c = '_';
      lossy = 1;
    }
    if (bi < 8)
      base[bi++] = c;
    else
      lossy = 1;
  }
  if (lastDot) {
    for (const char *p = lastDot + 1; *p; p++) {
      if (*p == ' ') {
        lossy = 1;
        continue;
      }
      char c = ascii_upper(*p);
      if (!is_valid_83_char(c)) {
        c = '_';
        lossy = 1;
      }
      if (ei < 3)
        ext[ei++] = c;
      else
        lossy = 1;
    }
  }
  if (bi == 0) {
    base[0] = '_';
    bi = 1;
    lossy = 1;
  }
  if (lossy) {
    u32 h = 0;
    for (const char *p = src; *p; p++)
      h = h * 33u + (u8)ascii_upper(*p);
    u32 keep = (bi > 5) ? 5 : bi;
    base[keep] = '~';
    base[keep + 1] = (char)('1' + (h % 9u));
    bi = keep + 2;
  }
  u32 o = 0;
  for (u32 i = 0; i < bi; i++)
    out[o++] = base[i];
  if (ei > 0) {
    out[o++] = '.';
    for (u32 i = 0; i < ei; i++)
      out[o++] = ext[i];
  }
  out[o] = 0;
}

static void ascii_to_u16(const char *src, u16 *dst, u32 cap) {
  u32 i = 0;
  while (src[i] && i + 1 < cap) {
    dst[i] = (u8)src[i];
    i++;
  }
  dst[i] = 0;
}

/* Convert IFSMGR ppath into ASCII path string `fullPath` (e.g. "\dir\file"),
 * `parentPath` (e.g. "\dir"), and `lastPat` (UTF-16 last element). */
static void parse_ppath(const struct ppath *pp, char *fullPath, u32 fullCap,
                        char *parentPath, u32 parCap, u16 *lastPat,
                        u32 lastCap, int *isRootOut) {
  fullPath[0] = '\\';
  fullPath[1] = 0;
  parentPath[0] = '\\';
  parentPath[1] = 0;
  lastPat[0] = 0;
  if (isRootOut)
    *isRootOut = 1;
  if (!pp || pp->total <= 4)
    return;

  const u8 *p = (const u8 *)pp->el;
  const u8 *end = (const u8 *)pp + pp->total;
  u32 fo = 0, po = 0;
  int count = 0;

  /* First count elements */
  const u8 *q = p;
  while (q + 2 <= end) {
    u16 el = *(const u16 *)q;
    if (el < 2 || q + el > end)
      break;
    count++;
    q += el;
  }
  if (count == 0)
    return;
  if (isRootOut)
    *isRootOut = 0;

  int idx = 0;
  while (p + 2 <= end) {
    u16 el = *(const u16 *)p;
    if (el < 2 || p + el > end)
      break;
    u16 nch = (u16)((el - 2) >> 1);
    const u16 *u = (const u16 *)(p + 2);
    int isLast = (idx == count - 1);

    if (fo + 1 < fullCap)
      fullPath[fo++] = '\\';
    if (!isLast && po + 1 < parCap)
      parentPath[po++] = '\\';

    for (u16 i = 0; i < nch; i++) {
      u16 ch = u[i];
      char ac = (ch >= 32 && ch < 127) ? (char)ch : '_';
      if (fo + 1 < fullCap)
        fullPath[fo++] = ac;
      if (!isLast && po + 1 < parCap)
        parentPath[po++] = ac;
      if (isLast && (u32)i + 1 < lastCap)
        lastPat[i] = ch;
    }
    if (isLast)
      lastPat[nch < lastCap ? nch : lastCap - 1] = 0;

    idx++;
    p += el;
  }
  fullPath[fo] = 0;
  if (po == 0) {
    parentPath[0] = '\\';
    parentPath[1] = 0;
  } else {
    parentPath[po] = 0;
  }
}

/* Convert UTF-16 pattern into 11-byte FCB pattern (space-padded, '*' expanded). */
static void make_fcb_pat(const u16 *pat, char fcb[11]) {
  for (int i = 0; i < 11; i++)
    fcb[i] = ' ';
  int i = 0, out = 0;
  while (pat[i] && out < 8) {
    u16 c = pat[i++];
    if (c == '.')
      break;
    if (c == '*') {
      while (out < 8)
        fcb[out++] = '?';
      while (pat[i] && pat[i] != '.')
        i++;
      if (pat[i] == '.')
        i++;
      break;
    }
    fcb[out++] = ascii_upper((c >= 32 && c < 127) ? (char)c : '_');
  }
  if (pat[i] == '.')
    i++;
  else {
    while (pat[i] && pat[i] != '.')
      i++;
    if (pat[i] == '.')
      i++;
  }
  out = 8;
  while (pat[i] && out < 11) {
    u16 c = pat[i++];
    if (c == '*') {
      while (out < 11)
        fcb[out++] = '?';
      break;
    }
    fcb[out++] = ascii_upper((c >= 32 && c < 127) ? (char)c : '_');
  }
}

static int fcb_match(const char *name83, const char pat[11]) {
  char n[11];
  for (int i = 0; i < 11; i++)
    n[i] = ' ';
  int i = 0, o = 0;
  while (name83[i] && name83[i] != '.' && o < 8)
    n[o++] = ascii_upper(name83[i++]);
  if (name83[i] == '.') {
    i++;
    o = 8;
    while (name83[i] && o < 11)
      n[o++] = ascii_upper(name83[i++]);
  }
  for (i = 0; i < 11; i++) {
    if (pat[i] != '?' && pat[i] != n[i])
      return 0;
  }
  return 1;
}

/* ========================= Unified FS Engine Glue ========================= */

static int fs_resolve(FsVol *w, const char *path, FsNode *out) {
  fu_zero(out, sizeof(*out));
  out->fsType = w->fsType;
  if (w->fsType == FS_NTFS) {
    if (!ntfs_resolve_path(&w->u.ntfs, path, g_workBuf, &out->nt))
      return 0;
    out->isDir = (u8)(out->nt.isDir ? 1 : 0);
    out->size = out->nt.isDir ? 0 : out->nt.dataSize;
    out->attr = (u8)(out->isDir ? FA_DIR : FA_RDONLY);
    return 1;
  }
  if (w->fsType == FS_EXFAT) {
    if (!exfat_resolve_path(&w->u.exfat, path, &out->ef))
      return 0;
    out->isDir = (u8)(out->ef.isDir ? 1 : 0);
    out->size = out->ef.isDir ? 0 : out->ef.dataLength;
    out->attr = (u8)(out->isDir ? FA_DIR : FA_RDONLY);
    return 1;
  }
  return 0;
}

/* 8.3 fallback lookup inside a parent directory when exact LFN lookup fails. */
typedef struct {
  const char *target;
  int found;
  NtfsEntry nt;
  ExfatEntry ef;
} ShortLookupCtx;

static int nt_short_cb(void *ctx, const NtfsEntry *e) {
  ShortLookupCtx *sc = (ShortLookupCtx *)ctx;
  char n83[13];
  make_83_name(e->name, n83);
  if (nt_eq_ci(n83, sc->target)) {
    sc->nt = *e;
    sc->found = 1;
    return 0;
  }
  return 1;
}

static int ef_short_cb(void *ctx, const ExfatEntry *e) {
  ShortLookupCtx *sc = (ShortLookupCtx *)ctx;
  char n83[13];
  make_83_name(e->name, n83);
  if (ef_eq_ci(n83, sc->target)) {
    sc->ef = *e;
    sc->found = 1;
    return 0;
  }
  return 1;
}

static int fs_resolve_any(FsVol *w, const char *fullPath,
                          const char *parentPath, const char *lastComp,
                          FsNode *out) {
  if (fs_resolve(w, fullPath, out))
    return 1;
  if (!lastComp || !lastComp[0])
    return 0;
  FsNode par;
  if (!fs_resolve(w, parentPath, &par) || !par.isDir)
    return 0;
  ShortLookupCtx sc;
  fu_zero(&sc, sizeof(sc));
  sc.target = lastComp;
  if (w->fsType == FS_NTFS) {
    ntfs_walk_dir(&w->u.ntfs, par.nt.mftRef, g_workBuf, nt_short_cb, &sc);
    if (!sc.found)
      return 0;
    fu_zero(out, sizeof(*out));
    out->fsType = FS_NTFS;
    out->nt = sc.nt;
    out->isDir = (u8)(sc.nt.isDir ? 1 : 0);
    out->size = sc.nt.isDir ? 0 : sc.nt.dataSize;
    out->attr = (u8)(out->isDir ? FA_DIR : FA_RDONLY);
    return 1;
  }
  if (w->fsType == FS_EXFAT) {
    exfat_walk_dir(&w->u.exfat, par.ef.firstCluster, par.ef.noFatChain,
                   par.ef.dataLength, ef_short_cb, &sc, 0);
    if (!sc.found)
      return 0;
    fu_zero(out, sizeof(*out));
    out->fsType = FS_EXFAT;
    out->ef = sc.ef;
    out->isDir = (u8)(sc.ef.isDir ? 1 : 0);
    out->size = sc.ef.isDir ? 0 : sc.ef.dataLength;
    out->attr = (u8)(out->isDir ? FA_DIR : FA_RDONLY);
    return 1;
  }
  return 0;
}

static void free_items(FsItem *p) {
  while (p) {
    FsItem *nx = p->next;
    vx_heap_free(p, 0);
    p = nx;
  }
}

/* ========================= Volume Lifecycle ========================= */

static FsVol *vol_of(struct ioreq *ir) { return (FsVol *)ir->rh; }

static void srch_drop(FsVol *w) {
  for (int i = 0; i < NSRCH; i++) {
    if (g_srch[i].vol == w) {
      free_items(g_srch[i].head);
      g_srch[i].head = 0;
      g_srch[i].vol = 0;
    }
  }
}

static void vol_free(FsVol *w) {
  FsVol **pp;
  for (pp = &g_vols; *pp; pp = &(*pp)->next) {
    if (*pp == w) {
      *pp = w->next;
      break;
    }
  }
  srch_drop(w);
  if (w->ior) {
    struct isp_free f;
    f.func = ISP_DEALLOC_MEM;
    f.result = 0;
    f.ptr = (u32)w->ior - w->ior->private_client;
    vx_call1(g_ilb.service_rtn, &f);
  }
  vx_heap_free(w, 0);
}

static void vol_unref(FsVol *w) {
  if (w->refs)
    w->refs--;
  if (!w->refs && w->dead)
    vol_free(w);
}

static FsVol *vol_new(struct vrp *vrp, u8 drive) {
  if (!vrp || vrp->block_size != 512) {
    g_fsdiag.lastVolNewErr = 1;
    return 0;
  }
  FsVol *w = (FsVol *)zalloc(sizeof(*w));
  if (!w) {
    g_fsdiag.lastVolNewErr = 2;
    return 0;
  }
  if (!g_ilb.service_rtn) {
    vx_heap_free(w, 0);
    g_fsdiag.lastVolNewErr = 4;
    return 0;
  }
  w->vrp = vrp;
  w->dcb = vrp->device_handle;
  w->drive = drive;

  u16 sgd = vrp->max_sgd < 8 ? 8 : vrp->max_sgd;
  struct isp_iop c;
  c.func = ISP_CREATE_IOP;
  c.result = 0;
  c.size = (u16)(vrp->max_req_size + sgd * 8 + 0x18);
  c.delta = vrp->delta_to_ior;
  c.iop = 0;
  c.flags = ISP_MUST_SUCCEED;
  c.pad = 0;
  vx_call1(g_ilb.service_rtn, &c);
  if (!c.iop) {
    vx_heap_free(w, 0);
    g_fsdiag.lastVolNewErr = 3;
    return 0;
  }
  w->ior = (struct ior *)(c.iop + c.delta);
  w->ior->private_client = c.delta;
  g_fsdiag.lastVolNewErr = 0;
  return w;
}

static int vol_probe_mount(FsVol *w) {
  w->probe = 1;
  u32 partLba = 0;

  /* Try direct VBR at LBA 0 first (normal partitioned VRP with logical sectors) */
  if (ntfs_mount(&w->u.ntfs, dev_read_cb, w, 0)) {
    w->fsType = FS_NTFS;
  } else if (exfat_mount(&w->u.exfat, dev_read_cb, w, 0)) {
    w->fsType = FS_EXFAT;
  } else if (w->vrp->partition_offset == 0) {
    /* Whole-disk VRP fallback: check MBR partition table */
    if (ntfs_find_partition(dev_read_cb, w, &partLba) &&
        ntfs_mount(&w->u.ntfs, dev_read_cb, w, partLba)) {
      w->fsType = FS_NTFS;
    } else if (exfat_find_partition(dev_read_cb, w, &partLba) &&
               exfat_mount(&w->u.exfat, dev_read_cb, w, partLba)) {
      w->fsType = FS_EXFAT;
    }
  }
  w->probe = 0;

  if (w->fsType == FS_NTFS) {
    w->serial = (u32)(w->u.ntfs.volumeSerial & 0xFFFFFFFFULL);
    str_copy(w->label, sizeof(w->label), w->u.ntfs.label);
    w->clusterBytes = w->u.ntfs.bytesPerCluster;
    w->clusterShift = w->u.ntfs.clusterShift;
    u64 tc = w->u.ntfs.totalSectors >> (w->clusterShift - 9u);
    w->totalClusters = (tc > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)tc;
    return 1;
  }
  if (w->fsType == FS_EXFAT) {
    w->serial = w->u.exfat.volumeSerial;
    str_copy(w->label, sizeof(w->label), w->u.exfat.label);
    w->clusterBytes = w->u.exfat.bytesPerCluster;
    w->clusterShift = w->u.exfat.clusterShift;
    w->totalClusters = w->u.exfat.clusterCount;
    return 1;
  }
  return 0;
}

static int vol_same(const FsVol *a, const FsVol *b) {
  return a->fsType == b->fsType && a->serial == b->serial &&
         a->totalClusters == b->totalClusters &&
         a->clusterBytes == b->clusterBytes;
}

static const struct volfunc g_volfunc;
static const struct hndlmisc g_hmisc;
static const struct hndlmisc g_fmisc;
static int __cdecl fs_mount(struct ioreq *ir);

FerricFsDiag g_fsdiag = {
  .magic = FERRIC_FS_DIAG_MAGIC,
  .version = FERRIC_FS_DIAG_VER,
};

static int do_mount(struct ioreq *ir) {
  struct vrp *vrp = (struct vrp *)ir->aux1;
  u8 drive = (u8)ir->aux2;
  g_fsdiag.mountCalls++;
  g_fsdiag.lastDrive = drive;
  g_fsdiag.lastBlockSize = vrp ? vrp->block_size : 0;
  g_fsdiag.lastPartOff = vrp ? vrp->partition_offset : 0;
  g_fsdiag.lastVrp = (u32)vrp;
  g_fsdiag.lastVrpDev = vrp ? vrp->device_handle : 0;
  g_fsdiag.lastVrpMaxReq =
      vrp ? (((u32)vrp->max_req_size << 16) | (vrp->delta_to_ior & 0xFFFFu)) : 0;
  if (!vrp || vrp->block_size != 512) {
    g_fsdiag.lastMountRet = E_BADFORMAT;
    return E_BADFORMAT;
  }
  FsVol *w = vol_new(vrp, drive);
  if (!w) {
    g_fsdiag.volNewFails++;
    g_fsdiag.lastMountRet = E_NOMEM;
    return E_NOMEM;
  }
  if (!vol_probe_mount(w)) {
    vol_free(w);
    g_fsdiag.lastMountRet = E_BADFORMAT;
    return E_BADFORMAT;
  }
  g_fsdiag.lastFsType = w->fsType;
  g_fsdiag.lastMountRet = 0;
  for (FsVol *o = g_vols; o; o = o->next) {
    if (o->vrp == vrp && vol_same(o, w)) {
      vol_free(w);
      o->dead = 0;
      ir->rh = o;
      return E_VOLEXISTS;
    }
  }
  w->next = g_vols;
  g_vols = w;
  ir->rh = w;
  ir->aux1 = (u32)&g_volfunc;
  vrp->fsd_hvol = (u32)w;
  vrp->fsd_entry = (u32)fs_mount;
  return 0;
}

static int do_verify(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  if (!w)
    return E_NOTSAME;
  FsVol *t = vol_new(w->vrp, w->drive);
  if (!t)
    return E_NOMEM;
  int same = vol_probe_mount(t) && vol_same(t, w);
  vol_free(t);
  if (same)
    return 0;
  if (ir->data) {
    u32 i;
    for (i = 0; i < 11 && w->label[i]; i++)
      ir->data[i] = (u8)w->label[i];
    ir->data[i] = 0;
  }
  ir->aux2 = w->serial;
  return E_NOTSAME;
}

static int __cdecl fs_mount(struct ioreq *ir) {
  int r;
  enter();
  switch (ir->flags) {
  case IR_FSD_MOUNT:
    r = do_mount(ir);
    break;
  case IR_FSD_VERIFY:
    r = do_verify(ir);
    break;
  case IR_FSD_UNLOAD:
    r = 0;
    if (vol_of(ir)) {
      FsVol *w = vol_of(ir);
      w->dead = 1;
      if (!w->refs)
        vol_free(w);
    }
    break;
  default:
    r = E_NOTSUPP;
  }
  leave();
  return ret_ir(ir, r);
}

/* ========================= File Handle Operations ========================= */

static u32 buf_lock(struct ioreq *ir) {
  u32 a = (u32)ir->data;
  if (!ir->length || (ir->options & (R0_SWAPPER_CALL | R0_MM_READ_WRITE)))
    return 0;
  u32 first = a >> 12;
  u32 n = ((a + ir->length - 1u) >> 12) - first + 1u;
  if (!vx_pagelock(first, n, 0))
    return 0;
  return n;
}

static void buf_unlock(struct ioreq *ir, u32 n) {
  if (n)
    vx_pageunlock((u32)ir->data >> 12, n, 0);
}

static int __cdecl fs_read(struct ioreq *ir) {
  FsHandle *h = (FsHandle *)ir->fh;
  int r = 0;
  u32 lk = buf_lock(ir);
  enter();
  if (!h || !h->vol || h->vol->dead) {
    r = E_NOTREADY;
    ir->length = 0;
  } else if (ir->length) {
    int got = -1;
    if (h->node.fsType == FS_NTFS) {
      got = ntfs_read_range(&h->vol->u.ntfs, &h->node.nt, (u64)ir->pos,
                            ir->length, ir->data, g_workBuf);
    } else if (h->node.fsType == FS_EXFAT) {
      got = exfat_read_range(&h->vol->u.exfat, &h->node.ef, (u64)ir->pos,
                             ir->length, ir->data, g_workBuf);
    }
    if (got < 0) {
      r = E_GENFAIL;
      ir->length = 0;
    } else {
      ir->length = (u32)got;
      ir->pos += (u32)got;
    }
  }
  leave();
  buf_unlock(ir, lk);
  return ret_ir(ir, r);
}

static int __cdecl fs_write(struct ioreq *ir) { return ret_ir(ir, E_WRPROT); }

static int __cdecl fs_seek(struct ioreq *ir) {
  FsHandle *h = (FsHandle *)ir->fh;
  int r = 0;
  enter();
  if (!h) {
    r = E_ACCESS;
  } else if (ir->flags == 2) { /* FILE_END */
    u32 sz = (h->node.size > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)h->node.size;
    s32 p = (s32)sz + (s32)ir->pos;
    if (p < 0)
      r = 131;
    else
      ir->pos = (u32)p;
  } else if (ir->flags != 0) {
    r = E_INVFUNC;
  }
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_close(struct ioreq *ir) {
  FsHandle *h = (FsHandle *)ir->fh;
  enter();
  if (ir->flags == 2 && h) { /* CLOSE_FINAL */
    FsVol *w = h->vol;
    vx_heap_free(h, 0);
    if (w)
      vol_unref(w);
  }
  leave();
  return ret_ir(ir, 0);
}

static int __cdecl fs_commit(struct ioreq *ir) { return ret_ir(ir, 0); }
static int __cdecl fs_locks(struct ioreq *ir) { return ret_ir(ir, 0); }

static int __cdecl fs_filetimes(struct ioreq *ir) {
  if (ir->flags & 1) /* set */
    return ret_ir(ir, E_WRPROT);
  ir->aux2 = 0x00210000u; /* 1980-01-01 00:00 */
  return ret_ir(ir, 0);
}

static int __cdecl fs_enumhandle(struct ioreq *ir) {
  FsHandle *h = (FsHandle *)ir->fh;
  int r = 0;
  enter();
  if (ir->flags == 0 && h && ir->data) { /* ENUMH_GETFILEINFO */
    u8 *b = ir->data;
    fu_zero(b, 0x34);
    *(u32 *)b = h->node.attr;
    *(u32 *)(b + 0x1C) = h->vol->serial;
    *(u32 *)(b + 0x20) = (u32)(h->node.size >> 32);
    *(u32 *)(b + 0x24) = (u32)h->node.size;
    *(u32 *)(b + 0x28) = 1;
    *(u32 *)(b + 0x30) = (h->node.fsType == FS_NTFS)
                             ? (u32)h->node.nt.mftRef
                             : h->node.ef.firstCluster;
  } else {
    r = E_NOTSUPP;
  }
  leave();
  return ret_ir(ir, r);
}

static void extract_last_ascii(void) {
  u32 i = 0;
  while (g_lastPat[i] && i + 1 < sizeof(g_lastAscii)) {
    g_lastAscii[i] =
        (g_lastPat[i] >= 32 && g_lastPat[i] < 127) ? (char)g_lastPat[i] : '_';
    i++;
  }
  g_lastAscii[i] = 0;
}

static int __cdecl fs_open(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  u8 act = (u8)ir->options;
  u8 acc = (u8)(ir->flags & ACCESS_MODE);
  int wr = (acc == 1 || acc == 2);
  int r = 0;
  int isRoot = 0;

  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
    goto out;
  }
  if (ir->length & FF_WILDCARDS) {
    r = E_NOTFOUND;
    goto out;
  }
  parse_ppath(ir->ppath, g_fullPath, sizeof(g_fullPath), g_parentPath,
              sizeof(g_parentPath), g_lastPat, 260, &isRoot);
  extract_last_ascii();

  FsNode node;
  if (!fs_resolve_any(w, g_fullPath, g_parentPath, g_lastAscii, &node)) {
    r = (act & ACT_CREATE) ? E_WRPROT : E_NOTFOUND;
    goto out;
  }
  if (node.isDir) {
    r = E_ACCESS;
    goto out;
  }
  if (!(act & ACT_EXISTS_OPEN) && !(act & ACT_TRUNCATE)) {
    r = E_EXISTS;
    goto out;
  }
  if (wr || (act & ACT_TRUNCATE)) {
    r = E_WRPROT;
    goto out;
  }

  FsHandle *h = (FsHandle *)zalloc(sizeof(*h));
  if (!h) {
    r = E_NOMEM;
    goto out;
  }
  h->vol = w;
  h->node = node;
  w->refs++;

  ir->fh = h;
  {
    struct hfunc *hf = (struct hfunc *)ir->aux1;
    hf->read = fs_read;
    hf->write = fs_write;
    hf->misc = &g_hmisc;
  }
  ir->pos = (node.size > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)node.size;
  ir->aux2 = 0x00210000u;
  ir->length = node.attr;
  ir->options = 1; /* ACTION_OPENED */
out:
  leave();
  return ret_ir(ir, r);
}

/* ========================= Directory Enumeration ========================= */

typedef struct {
  FsItem *head;
  FsItem *tail;
  const u16 *lfnPat; /* non-NULL for Win32 LFN find */
  const char *fcbPat; /* non-NULL for DOS 8.3 search */
  u8 sattr;
  u8 mustAttr;
} CollectCtx;

static void collect_append(CollectCtx *cc, const char *name, u8 isDir,
                           u64 size) {
  u8 attr = isDir ? FA_DIR : FA_RDONLY;
  if (attr & ~cc->sattr & 0x1E)
    return;
  if (cc->mustAttr & ~attr & 0x3F)
    return;

  if (cc->lfnPat) {
    u16 uShort[16];
    char n83[13];
    ascii_to_u16(name, g_tmpU16, 260);
    if (!vx_metamatch(cc->lfnPat, g_tmpU16, UFLG_META | UFLG_NT)) {
      make_83_name(name, n83);
      ascii_to_u16(n83, uShort, 16);
      if (!vx_metamatch(cc->lfnPat, uShort, UFLG_META | UFLG_NT_DOS))
        return;
    }
  } else if (cc->fcbPat) {
    char n83[13];
    make_83_name(name, n83);
    if (!fcb_match(n83, cc->fcbPat))
      return;
  }

  FsItem *it = (FsItem *)zalloc(sizeof(*it));
  if (!it)
    return;
  it->isDir = isDir;
  it->attr = attr;
  it->size = isDir ? 0 : size;
  str_copy(it->name, sizeof(it->name), name);
  if (cc->tail)
    cc->tail->next = it;
  else
    cc->head = it;
  cc->tail = it;
}

static int nt_collect_cb(void *ctx, const NtfsEntry *e) {
  collect_append((CollectCtx *)ctx, e->name, (u8)(e->isDir ? 1 : 0),
                 e->dataSize);
  return 1;
}

static int ef_collect_cb(void *ctx, const ExfatEntry *e) {
  collect_append((CollectCtx *)ctx, e->name, (u8)(e->isDir ? 1 : 0),
                 e->dataLength);
  return 1;
}

static void collect_dir(FsVol *w, const FsNode *dirNode, int isRootDir,
                        CollectCtx *cc) {
  if (!isRootDir) {
    collect_append(cc, ".", 1, 0);
    collect_append(cc, "..", 1, 0);
  }
  if (w->fsType == FS_NTFS) {
    ntfs_walk_dir(&w->u.ntfs, dirNode->nt.mftRef, g_workBuf, nt_collect_cb, cc);
  } else if (w->fsType == FS_EXFAT) {
    exfat_walk_dir(&w->u.exfat, dirNode->ef.firstCluster,
                   dirNode->ef.noFatChain, dirNode->ef.dataLength,
                   ef_collect_cb, cc, 0);
  }
}

static void write_win32_find(u8 *out, u8 attr, u64 size, const char *name,
                             int emitShort) {
  fu_zero(out, 0x250);
  *(u32 *)out = attr;
  /* Default Win32 FILETIME: 2026-01-01 00:00 UTC (0x01DC7AD6A76F0000) */
  *(u32 *)(out + 0x04) = 0xA76F0000u;
  *(u32 *)(out + 0x08) = 0x01DC7AD6u;
  *(u32 *)(out + 0x0C) = 0xA76F0000u;
  *(u32 *)(out + 0x10) = 0x01DC7AD6u;
  *(u32 *)(out + 0x14) = 0xA76F0000u;
  *(u32 *)(out + 0x18) = 0x01DC7AD6u;
  if (!(attr & FA_DIR)) {
    *(u32 *)(out + 0x1C) = (u32)(size >> 32);
    *(u32 *)(out + 0x20) = (u32)size;
  }
  u16 *fn = (u16 *)(out + 0x2C);
  u16 *an = (u16 *)(out + 0x234);
  ascii_to_u16(name, fn, 260);
  if (emitShort) {
    char n83[13];
    make_83_name(name, n83);
    if (!nt_eq_ci(name, n83))
      ascii_to_u16(n83, an, 14);
  }
}

static int __cdecl fs_findnone(struct ioreq *ir) {
  return ret_ir(ir, E_NOMORE);
}

static int __cdecl fs_findnext(struct ioreq *ir) {
  FsFind *f = (FsFind *)ir->fh;
  int r = E_NOMORE;
  enter();
  if (f && !f->vol->dead && f->head) {
    FsItem *it = f->head;
    f->head = it->next;
    write_win32_find(ir->data, it->attr, it->size, it->name, 1);
    vx_heap_free(it, 0);
    r = 0;
  }
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_findclose(struct ioreq *ir) {
  FsFind *f = (FsFind *)ir->fh;
  enter();
  if (f) {
    FsVol *w = f->vol;
    free_items(f->head);
    vx_heap_free(f, 0);
    if (w)
      vol_unref(w);
  }
  leave();
  return ret_ir(ir, 0);
}

static int __cdecl fs_findopen(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  int isRoot = 0;
  int r = 0;

  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
    goto out;
  }
  parse_ppath(ir->ppath, g_fullPath, sizeof(g_fullPath), g_parentPath,
              sizeof(g_parentPath), g_lastPat, 260, &isRoot);

  u32 attr = ir->length;
  if ((attr & 0x3F) == FA_LABEL) {
    if (!w->label[0]) {
      r = E_NOTFOUND;
      goto out;
    }
    FsFind *f = (FsFind *)zalloc(sizeof(*f));
    if (!f) {
      r = E_NOMEM;
      goto out;
    }
    f->vol = w;
    f->labelOnly = 1;
    w->refs++;
    write_win32_find(ir->data, FA_LABEL, 0, w->label, 0);
    ir->fh = f;
    {
      struct hfunc *hf = (struct hfunc *)ir->aux1;
      hf->read = fs_findnone;
      hf->write = fs_write;
      hf->misc = &g_fmisc;
    }
    goto out;
  }

  FsNode parNode;
  if (!fs_resolve(w, g_parentPath, &parNode) || !parNode.isDir) {
    r = E_NOPATH;
    goto out;
  }
  if (!g_lastPat[0]) {
    g_lastPat[0] = '*';
    g_lastPat[1] = 0;
  }

  CollectCtx cc;
  fu_zero(&cc, sizeof(cc));
  cc.lfnPat = g_lastPat;
  cc.sattr = (u8)attr;
  cc.mustAttr = (u8)(attr >> 8);
  int parIsRoot = (g_parentPath[0] == '\\' && g_parentPath[1] == 0);
  collect_dir(w, &parNode, parIsRoot, &cc);

  if (!cc.head) {
    r = E_NOTFOUND;
    goto out;
  }
  FsFind *f = (FsFind *)zalloc(sizeof(*f));
  if (!f) {
    free_items(cc.head);
    r = E_NOMEM;
    goto out;
  }
  f->vol = w;
  f->head = cc.head->next;
  write_win32_find(ir->data, cc.head->attr, cc.head->size, cc.head->name, 1);
  vx_heap_free(cc.head, 0);

  w->refs++;
  ir->fh = f;
  {
    struct hfunc *hf = (struct hfunc *)ir->aux1;
    hf->read = fs_findnext;
    hf->write = fs_write;
    hf->misc = &g_fmisc;
  }
out:
  leave();
  return ret_ir(ir, r);
}

/* ========================= DOS 8.3 Search (INT 21h 4E/4F) ========================= */

static void write_dos_srch(struct ioreq *ir, FsSrch *s, u16 slot, u8 attr,
                           u32 size, const char *name83) {
  struct srch_entry e;
  fu_zero(&e, sizeof(e));
  e.drive = (u8)(s->vol->drive + 1);
  fu_copy(e.pattern, s->pat, 11);
  e.sattr = s->sattr;
  e.local[0] = (u8)slot;
  e.local[1] = (u8)s->gen;
  e.local[2] = (u8)(s->gen >> 8);
  e.local[3] = (u8)(s->gen >> 16);
  e.attr = attr;
  e.time = 0;
  e.date = 0x0021;
  e.size = size;
  str_copy(e.name, sizeof(e.name), name83);
  fu_copy(ir->data, &e, sizeof(e));
}

static int __cdecl fs_search(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  int r = E_NOMORE;
  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
    goto out;
  }
  if (ir->flags == 0) { /* SEARCH_FIRST */
    u16 slot = 0, best = 0;
    for (u16 i = 0; i < NSRCH; i++) {
      if (!g_srch[i].vol) {
        slot = i;
        best = i;
        break;
      }
      if (g_srch[i].used < g_srch[best].used)
        best = i;
      slot = best;
    }
    FsSrch *s = &g_srch[slot];
    free_items(s->head);
    fu_zero(s, sizeof(*s));
    s->vol = w;
    s->gen = ++g_srchGen & 0xFFFFFFu;
    s->used = ++g_srchClock;
    s->sattr = (u8)ir->length;

    int isRoot = 0;
    parse_ppath(ir->ppath, g_fullPath, sizeof(g_fullPath), g_parentPath,
                sizeof(g_parentPath), g_lastPat, 260, &isRoot);
    if (g_lastPat[0])
      make_fcb_pat(g_lastPat, s->pat);
    else
      for (int i = 0; i < 11; i++)
        s->pat[i] = '?';

    if ((s->sattr & 0x3F) == FA_LABEL) {
      if (!w->label[0]) {
        s->vol = 0;
        r = E_NOMORE;
        goto out;
      }
      char lbl[13];
      u32 k = 0;
      for (u32 i = 0; i < 11 && w->label[i]; i++) {
        if (i == 8)
          lbl[k++] = '.';
        lbl[k++] = w->label[i];
      }
      lbl[k] = 0;
      write_dos_srch(ir, s, slot, FA_LABEL, 0, lbl);
      s->vol = 0;
      r = 0;
      goto out;
    }

    FsNode parNode;
    if (!fs_resolve(w, g_parentPath, &parNode) || !parNode.isDir) {
      s->vol = 0;
      r = E_NOPATH;
      goto out;
    }
    CollectCtx cc;
    fu_zero(&cc, sizeof(cc));
    cc.fcbPat = s->pat;
    cc.sattr = s->sattr;
    cc.mustAttr = (u8)(ir->length >> 8);
    int parIsRoot = (g_parentPath[0] == '\\' && g_parentPath[1] == 0);
    collect_dir(w, &parNode, parIsRoot, &cc);
    if (!cc.head) {
      s->vol = 0;
      r = E_NOMORE;
      goto out;
    }
    s->head = cc.head->next;
    char n83[13];
    make_83_name(cc.head->name, n83);
    u32 sz = (cc.head->size > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)cc.head->size;
    write_dos_srch(ir, s, slot, cc.head->attr, cc.head->isDir ? 0 : sz, n83);
    vx_heap_free(cc.head, 0);
    r = 0;
  } else { /* SEARCH_NEXT */
    struct srch_entry *e = (struct srch_entry *)ir->data;
    u16 slot = e->local[0];
    u32 gen = (u32)e->local[1] | ((u32)e->local[2] << 8) |
              ((u32)e->local[3] << 16);
    if (slot >= NSRCH || g_srch[slot].vol != w || g_srch[slot].gen != gen ||
        !g_srch[slot].head) {
      r = E_NOMORE;
      goto out;
    }
    FsSrch *s = &g_srch[slot];
    s->used = ++g_srchClock;
    FsItem *it = s->head;
    s->head = it->next;
    char n83[13];
    make_83_name(it->name, n83);
    u32 sz = (it->size > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)it->size;
    write_dos_srch(ir, s, slot, it->attr, it->isDir ? 0 : sz, n83);
    vx_heap_free(it, 0);
    if (!s->head)
      s->vol = 0;
    r = 0;
  }
out:
  leave();
  return ret_ir(ir, r);
}

/* ========================= Volume Info & Metadata ========================= */

static int __cdecl fs_attrib(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  int isRoot = 0, r = 0;

  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
    goto out;
  }
  if (ir->flags == 1) { /* SET_ATTRIBUTES */
    r = E_WRPROT;
    goto out;
  }
  parse_ppath(ir->ppath, g_fullPath, sizeof(g_fullPath), g_parentPath,
              sizeof(g_parentPath), g_lastPat, 260, &isRoot);
  extract_last_ascii();
  FsNode node;
  if (!fs_resolve_any(w, g_fullPath, g_parentPath, g_lastAscii, &node)) {
    r = E_NOTFOUND;
    goto out;
  }
  if (ir->flags == 0) { /* GET_ATTRIBUTES */
    ir->length = node.attr;
    ir->pos = (node.size > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (u32)node.size;
  } else {
    r = E_NOTSUPP;
  }
out:
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_dir(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  int isRoot = 0, r = 0;

  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
    goto out;
  }
  switch (ir->flags) {
  case 0: /* CREATE_DIR */
  case 1: /* DELETE_DIR */
    r = E_WRPROT;
    break;
  case 2: /* CHECK_DIR */
    parse_ppath(ir->ppath, g_fullPath, sizeof(g_fullPath), g_parentPath,
                sizeof(g_parentPath), g_lastPat, 260, &isRoot);
    if (isRoot) {
      r = 0;
    } else {
      extract_last_ascii();
      FsNode node;
      r = (fs_resolve_any(w, g_fullPath, g_parentPath, g_lastAscii, &node) &&
           node.isDir)
              ? 0
              : E_NOPATH;
    }
    break;
  default:
    r = E_INVFUNC;
  }
out:
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_diskinfo(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  enter();
  if (!w || w->dead) {
    leave();
    return ret_ir(ir, E_NOTREADY);
  }
  u32 total = w->totalClusters;
  u32 spc = w->clusterBytes >> 9;
  if (ir->options & 1) { /* Extended free space (INT 21h 7303h) */
    u32 *x = (u32 *)ir->data;
    if (!x || ir->length < 0x2C) {
      leave();
      return ret_ir(ir, E_ACCESS);
    }
    x[0] = 0x2C;
    x[1] = 1;
    x[2] = 512;
    x[3] = 0; /* Read-only: 0 free clusters */
    x[4] = total;
    x[5] = 0;
    x[6] = total * spc;
    x[7] = 0;
    x[8] = total;
    x[9] = 0;
    x[10] = 0;
    ir->options = 0xFFFF;
  } else {
    u32 clusters = total;
    u32 curSpc = spc;
    while (clusters > 0xFFF0u && curSpc < 128u) {
      clusters >>= 1;
      curSpc <<= 1;
    }
    if (clusters > 0xFFF0u)
      clusters = 0xFFF0u;
    ir->length = 512;
    ir->options = (u16)curSpc;
    ir->pos = clusters;
    ir->aux2 = 0;
    ir->flags = 0xF8;
  }
  leave();
  return ret_ir(ir, 0);
}

static int __cdecl fs_query(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  int r = 0;
  enter();
  if (ir->options == 2) {
    if (ir->data && ir->length >= 6) {
      const char *name = (w && w->fsType == FS_EXFAT) ? "EXFAT" : "NTFS";
      str_copy((char *)ir->data, ir->length, name);
    }
    /* 0x4000 = LFN/case-preserving, 0x0004 = Unicode, read-only (no 0x0002) */
    ir->options = 0x4004;
    ir->length = 0x010400FFUL;
    ir->pos = w ? w->clusterBytes : 4096;
  } else if (ir->options != 0) {
    r = E_INVFUNC;
  }
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_ioctl(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  u8 *c = (u8 *)ir->aux2;
  u16 ax = *(u16 *)(c + 0x1C);
  u16 cx = *(u16 *)(c + 0x18);
  u16 bx = *(u16 *)(c + 0x10);
  int r = 0;

  enter();
  if (!w || w->dead) {
    r = E_NOTREADY;
  } else if (ax == 0x440D && (cx == 0x0866 || cx == 0x4866)) {
    struct mid *m = (struct mid *)vx_map_flat(c, 0x3C14);
    m->level = 0;
    m->serial = w->serial;
    u32 i;
    for (i = 0; i < 11 && w->label[i]; i++)
      m->label[i] = w->label[i];
    for (; i < 11; i++)
      m->label[i] = ' ';
    fu_copy(m->fstype, (w->fsType == FS_EXFAT) ? "EXFAT   " : "NTFS    ", 8);
  } else if (ax == 0x440D && (cx == 0x0846 || cx == 0x4846)) {
    r = E_WRPROT;
  } else if (ax == 0x4408) {
    u32 fl = w->dcb ? *(u32 *)(w->dcb + 0x20) : 0;
    *(u16 *)(c + 0x1C) = (u16)((fl & DCB_DEV_REMOVABLE) ? 0 : 1);
  } else if (ax == 0x4409) {
    *(u16 *)(c + 0x14) = 0; /* local drive */
  } else {
    struct ior *q = w->ior;
    fu_zero(q, sizeof(*q));
    q->func = IOR_GEN_IOCTL;
    q->flags = IORF_VERSION_002 | IORF_HIGH_PRIORITY | IORF_16BIT_IOCTL;
    q->callback = (u32)vx_iorcb;
    q->private_client = w->vrp->delta_to_ior;
    q->sgd_lin_phys = (u32)q + 0x60;
    q->vol_designtr = (u8)((u8)bx ? (u8)bx - 1 : w->drive);
    *(u16 *)((u8 *)q + 0x2C) = (u16)((u8)bx ? (u8)bx : w->drive + 1);
    *(u16 *)((u8 *)q + 0x2E) = ax;
    *(u32 *)((u8 *)q + 0x30) = cx;
    *(u32 *)((u8 *)q + 0x34) = vx_map_flat(c, 0x3C14);
    *(u32 *)((u8 *)q + 0x38) = (u32)c;
    *(u32 *)((u8 *)q + 0x3C) = 1;
    q->req_req_handle = (u32)q;
    q->req_vol_handle = 0;
    IOR_PENDING(q) = 1;
    vx_ios_send(q, w->dcb);
    vx_cli();
    while (IOR_PENDING(q))
      vx_block((u32)q, 1);
    vx_sti();
    r = *(u16 *)((u8 *)q + 0x3C);
    *(u16 *)(c + 0x1C) = (u16)r;
    if (q->status < IORS_ERROR)
      r = 0;
    else if (!r)
      r = E_INVFUNC;
  }
  leave();
  return ret_ir(ir, r);
}

static int __cdecl fs_flush(struct ioreq *ir) { return ret_ir(ir, 0); }

static int __cdecl fs_disconnect(struct ioreq *ir) {
  FsVol *w = vol_of(ir);
  enter();
  if (w) {
    srch_drop(w);
    w->dead = 1;
    if (!w->refs)
      vol_free(w);
  }
  leave();
  return ret_ir(ir, 0);
}

static int __cdecl fs_delete(struct ioreq *ir) { return ret_ir(ir, E_WRPROT); }
static int __cdecl fs_rename(struct ioreq *ir) { return ret_ir(ir, E_WRPROT); }
static int __cdecl fs_unsupported(struct ioreq *ir) { return ret_ir(ir, E_NOTSUPP); }
static int __cdecl fs_denied(struct ioreq *ir) { return ret_ir(ir, E_WRPROT); }

/* ========================= Dispatch Tables & Init ========================= */

static const struct volfunc g_volfunc = {
  IFS_VERSION, IFS_REVISION, 15,
  {
    fs_delete, fs_dir, fs_attrib, fs_flush, fs_diskinfo, fs_open, fs_rename,
    fs_search, fs_query, fs_disconnect, fs_unsupported, fs_ioctl, fs_denied,
    fs_findopen, fs_unsupported
  }
};

static const struct hndlmisc g_hmisc = {
  IFS_VERSION, IFS_REVISION, 8,
  {
    fs_seek, fs_close, fs_commit, fs_locks, fs_filetimes, fs_unsupported,
    fs_unsupported, fs_enumhandle
  }
};

static const struct hndlmisc g_fmisc = {
  IFS_VERSION, IFS_REVISION, 8,
  {
    fs_unsupported, fs_findclose, fs_unsupported, fs_unsupported,
    fs_unsupported, fs_unsupported, fs_unsupported, fs_unsupported
  }
};

void __cdecl ferricfs_vxd_init(void) {
  g_fsdiag.initReached = 1;
  u32 ver = vx_ifs_version();
  g_fsdiag.ifsVer = ver;
  if (!ver)
    return;
  g_sem = vx_sem_create();
  if (!g_sem)
    return;
  g_ioBuf = (u8 *)vx_heap_alloc(4096, 0);
  g_workBuf = (u8 *)vx_heap_alloc(4096, 0);
  if (!g_ioBuf || !g_workBuf)
    return;
  g_drp.aer = (u32)ferr_aer;
  g_drp.ilb = (u32)&g_ilb;
  vx_ios_register(&g_drp);
  g_fsdiag.iosRegResult = g_drp.reg_result;
  g_fsdiag.ilbServiceRtn = g_ilb.service_rtn;
  g_fsdiag.mountRegRet = (u32)vx_register_mount(fs_mount, IFSMGRVERSION, 0);
}

#pragma pack(push, 1)
struct dioc_params {
  u32 internal1;
  u32 vmHandle;
  u32 internal2;
  u32 ioctlCode;
  u32 inBuf;
  u32 inLen;
  u32 outBuf;
  u32 outLen;
  u32 bytesRetPtr;
  u32 overlapped;
};
#pragma pack(pop)

u32 __cdecl ferricfs_w32_ioctl(struct dioc_params *p) {
  if (!p)
    return 87; /* ERROR_INVALID_PARAMETER */
  if (p->ioctlCode == 0 || p->ioctlCode == 0xFFFFFFFFu)
    return 0; /* DIOC_OPEN / DIOC_CLOSEHANDLE */
  if (p->ioctlCode == 1) { /* Read-only FSD + PDR Ring-0 telemetry snapshot (lock-free) */
    if (!p->outBuf || p->outLen < sizeof(FerricDiag))
      return 122; /* ERROR_INSUFFICIENT_BUFFER */
    fu_zero(&g_diagSnap, sizeof(g_diagSnap));
    g_diagSnap.fsFound = 1u;
    g_diagSnap.fs = g_fsdiag;
    static const char pdrName[8] = {'F', 'E', 'R', 'R', 'I', 'C', 'P', 'D'};
    u32 ddb = vx_get_ddb(pdrName);
    if (ddb) {
      u32 drpAddr = *(const u32 *)(ddb + 0x2C);
      if (drpAddr) {
        const FerricPdrBridge *pb = (const FerricPdrBridge *)(drpAddr + 56);
        if (pb->magic == FERRIC_PDR_BRIDGE_MAGIC &&
            pb->version == FERRIC_PDR_BRIDGE_VER) {
          g_diagSnap.pdrFound = 1u;
          g_diagSnap.pdrRegResult = pb->regResult;
          g_diagSnap.pdrAepCount = pb->aepCount;
          g_diagSnap.pdrInitCount = pb->initCount;
          g_diagSnap.pdrInqCount = pb->inqCount;
          g_diagSnap.pdrCfgCount = pb->cfgCount;
          g_diagSnap.pdrReqCount = pb->reqCount;
          g_diagSnap.pdrDcbAddr = pb->dcbAddr;
          g_diagSnap.pdrAttached = pb->attached;
          if (pb->extraMagic == FERRIC_PDR_EXTRA_MAGIC) {
            g_diagSnap.pdrAepMask = pb->aepMask;
            g_diagSnap.pdrCfgCalldownRes = pb->cfgCalldownRes;
            g_diagSnap.pdrLastIorFunc = pb->lastIorFunc;
            g_diagSnap.pdrTotalBlocks = pb->totalBlocks;
            g_diagSnap.pdrOrigUserDrvlet = pb->origUserDrvlet;
            g_diagSnap.pdrAsyncSubmits = pb->asyncSubmits;
            g_diagSnap.pdrAsyncCompletes = pb->asyncCompletes;
            g_diagSnap.pdrLastCompStatus = pb->lastCompStatus;
            g_diagSnap.pdrLastReadFlags = pb->lastReadFlags;
          }
          if (pb->dcbAddr) {
            const u8 *dcb = (const u8 *)pb->dcbAddr;
            u32 logDcb = *(const u32 *)(dcb + 0x10);
            g_diagSnap.pdrLogDcb = logDcb;
            g_diagSnap.pdrPhysPtrCd = *(const u32 *)(dcb + 0x08);
            g_diagSnap.pdrPhysDevFlags = *(const u32 *)(dcb + 0x20);
            g_diagSnap.pdrPhysUserDrvlet = *(const u16 *)(dcb + 0x48);
            g_diagSnap.pdrPhysAppSec = *(const u32 *)(dcb + 0xD3);
            if (logDcb) {
              const u8 *ld = (const u8 *)logDcb;
              g_diagSnap.pdrDcbDriveLttr = ld[0x14];
              g_diagSnap.pdrDcbVrp = *(const u32 *)(ld + 0x18);
              g_diagSnap.pdrLogPtrCd = *(const u32 *)(ld + 0x08);
              g_diagSnap.pdrLogDevFlags = *(const u32 *)(ld + 0x20);
              g_diagSnap.pdrLogTsdFlags = *(const u16 *)(ld + 0x16);
            } else {
              g_diagSnap.pdrDcbDriveLttr = 0xFFu;
              g_diagSnap.pdrDcbVrp = *(const u32 *)(dcb + 0x18);
            }
          } else {
            g_diagSnap.pdrDcbDriveLttr = 0xFFu;
          }
        }
      }
    }
    fu_copy((void *)p->outBuf, &g_diagSnap, sizeof(g_diagSnap));
    if (p->bytesRetPtr)
      *(u32 *)p->bytesRetPtr = sizeof(g_diagSnap);
    return 0;
  }
  if (p->ioctlCode == 2) { /* Read-only IOS DCB list snapshot (lock-free) */
    if (!p->outBuf || p->outLen < sizeof(FerricDcbList))
      return 122; /* ERROR_INSUFFICIENT_BUFFER */
    fu_zero(&g_dcbSnap, sizeof(g_dcbSnap));
    if (g_ilb.service_rtn) {
      u32 cur = 0;
      for (u32 n = 0; n < FERRIC_MAX_DCBS; n++) {
        struct isp_gfnd g;
        fu_zero(&g, sizeof(g));
        g.func = ISP_GET_FIRST_NEXT_DCB;
        g.offset = cur;
        g.type = 0xFFu;
        vx_call1(g_ilb.service_rtn, &g);
        if (g.result != 0 || !g.found || g.found == cur)
          break;
        cur = g.found;
        const u8 *d = (const u8 *)cur;
        FerricDcbEntry *e = &g_dcbSnap.entries[g_dcbSnap.count++];
        e->addr = cur;
        e->physDcb = *(const u32 *)(d + 0x00);
        e->ptrCd = *(const u32 *)(d + 0x08);
        e->nextLog = *(const u32 *)(d + 0x10);
        e->driveLttr = d[0x14];
        e->unitNum = d[0x15];
        e->tsdFlags = *(const u16 *)(d + 0x16);
        e->vrp = *(const u32 *)(d + 0x18);
        e->dmdFlags = *(const u32 *)(d + 0x1C);
        e->devFlags = *(const u32 *)(d + 0x20);
        e->devType = d[0x40];
        e->userDrvlet = *(const u16 *)(d + 0x48);
        if (e->devFlags & DCB_DEV_PHYSICAL) {
          e->partStartOrActualSec = *(const u32 *)(d + 0x54);
          e->partTypeOrBus = d[0x74];
          e->appSec = *(const u32 *)(d + 0xD3);
          for (u32 i = 0; i < 8; i++) {
            u8 ch = d[0xA6 + i];
            e->portName[i] = (ch >= 32 && ch < 127) ? (char)ch : ' ';
          }
          u32 len = 8;
          while (len > 0 && e->portName[len - 1] == ' ')
            len--;
          e->portName[len] = 0;
        } else {
          e->partStartOrActualSec = *(const u32 *)(d + 0x28);
          e->partTypeOrBus = d[0x3D];
          e->appSec = 0;
          e->portName[0] = 0;
        }
      }
    }
    fu_copy((void *)p->outBuf, &g_dcbSnap, sizeof(g_dcbSnap));
    if (p->bytesRetPtr)
      *(u32 *)p->bytesRetPtr = sizeof(g_dcbSnap);
    return 0;
  }
  return 50; /* ERROR_NOT_SUPPORTED */
}
