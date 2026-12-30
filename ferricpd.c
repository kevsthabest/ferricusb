/* ferricpd.c - Minimal Win98 SE IOS Port Driver (FERRICUS.PDR) for FerricUSB.
 * Registers one removable disk slot with IOS.VXD at boot so DISKTSD/VOLTRACK
 * assign a native 32-bit Explorer drive letter, and bridges async READ/WRITE
 * IOPs to FERRICUS.SYS via the Ring-0 FerricPdrBridge. */
#include "ferricusb_proto.h"

#pragma pack(push, 1)
struct aep {
  u16 func, result;
  u32 ddb;
  u8 lgn, align[3];
};
struct aep_init {
  struct aep hdr;
  u32 refdata;
  u8 flags, max_target, max_lun;
  u32 dcb, hdevnode, regkey;
  u8 align;
};
struct aep_dcb {
  struct aep hdr;
  u32 dcb;
};
struct isp {
  u16 func, result;
};
struct isp_ddb_create {
  struct isp hdr;
  u16 size;
  u32 ptr;
  u8 flags, pad;
};
struct isp_dcb_create {
  struct isp hdr;
  u16 size;
  u32 ptr;
  u8 pad[2];
};
struct isp_dcb_associate {
  struct isp hdr;
  u32 dcb;
  u8 drive;
  u8 flags;
  u8 pad[2];
};
struct isp_dcb_destroy {
  struct isp hdr;
  u32 dcb;
};
struct isp_calldown {
  struct isp hdr;
  u32 dcb, req, ddb;
  u16 expan_len;
  u32 flags;
  u8 lgn, pad;
};
struct ilb {
  u32 service_rtn, dprintf_rtn, wait_10th_sec, internal_request;
  u32 io_criteria_rtn, int_io_criteria_rtn;
  u32 dvt, ios_mem_virt, enqueue_iop, dequeue_iop, rsv1, rsv2;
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
struct iosddb {
  u32 phys_addr, next, next_init, dcb_ptr;
  u8 number_buses, ios_flags;
  u16 sig;
  u32 dvt, devnode_ptr, rsv;
};
struct dcb {
  u32 physical_dcb, expansion_length, ptr_cd, next_dcb, next_logical_dcb;
  u8 drive_lttr_equiv, unit_number;
  u16 tsd_flags;
  u32 vrp_ptr, dmd_flags, device_flags, device_flags2, partition_start;
  u32 track_table_ptr, bds_ptr, rsv1, rsv2;
  u8 apparent_blk_shift, partition_type;
  u16 sig;
  u8 device_type;
  u32 exclusive_vm;
  u8 disk_bpb_flags, cassoc, sstor_host;
  u16 user_drvlet, rsv3;
  u32 rsv4;
  u32 max_xfer_len;
  u32 actual_sector_cnt[2];
  u32 actual_blk_size, actual_head_cnt, actual_cyl_cnt, actual_spt;
  u32 next_ddb_dcb, dev_node;
  u8 bus_type, bus_number, queue_freeze, max_sg_elements, io_pend_count, lock_count;
  u16 scsi_vsd_flags;
  u8 scsi_target_id, scsi_lun, scsi_hba, max_sense_data_len;
  u16 srb_ext_size;
  u8 inquiry_flags[8];
  char vendor_id[8], product_id[16], rev_level[4], port_name[8];
  u8 current_unit;
  u32 blocked_iop, vol_unlock_timer;
  u8 access_timer, vol_flags, q_algo, unit_on_ctl;
  u32 port_specific, spindown_timer;
  u32 bdd_next;
  u8 bdd_major, bdd_minor, bdd_subtype, bdd_int13;
  u32 bdd_flags;
  u32 bdd_name_ptr;              /* 0xCF */
  u32 apparent_sector_cnt[2];    /* 0xD3 */
  u32 apparent_blk_size;         /* 0xDB */
  u32 apparent_head_cnt;         /* 0xDF */
  u32 apparent_cyl_cnt;          /* 0xE3 */
  u32 apparent_spt;              /* 0xE7 */
};
struct ior {
  u32 next;
  u16 func, status;
  u32 flags, callback, start_addr[2], xfer_count, buffer_ptr;
  u32 private_client, private_ios, private_port;
  u32 requestor_usage[5];
  u32 req_req_handle, req_vol_handle, sgd_lin_phys;
  u8 num_sgds, vol_designtr;
  u16 ios_private_1;
  u32 rsv[2];
};
struct iop {
  u32 physical, physical_dcb, original_dcb;
  u16 timer, timer_orig;
  u32 calldown_ptr, callback_ptr, voltrk_private, thread_handle, srb, rsv[2];
  u32 callback_table[12];
  u8 format_head, format_xfer_rate;
  u16 format_track;
  u32 format_num_sectors;
  struct ior ior;
};
typedef struct {
  struct drp drp;
  FerricPdrBridge bridge;
} FerricDrpBundle;
#pragma pack(pop)

_Static_assert(sizeof(struct drp) == 56, "DRP must be 56 bytes");
_Static_assert(sizeof(struct isp_dcb_create) == 12, "ISP_dcb_create must be 12 bytes");
_Static_assert(sizeof(struct isp_dcb_associate) == 12, "ISP_dcb_associate must be 12 bytes");
_Static_assert(sizeof(struct isp_dcb_destroy) == 8, "ISP_dcb_destroy must be 8 bytes");
_Static_assert(__builtin_offsetof(struct dcb, next_logical_dcb) == 0x10, "DCB next_logical_dcb offset");
_Static_assert(__builtin_offsetof(struct dcb, drive_lttr_equiv) == 0x14, "DCB drive_lttr_equiv offset");
_Static_assert(__builtin_offsetof(struct dcb, vrp_ptr) == 0x18, "DCB vrp_ptr offset");
_Static_assert(__builtin_offsetof(struct dcb, user_drvlet) == 0x48, "DCB user_drvlet offset");
_Static_assert(__builtin_offsetof(struct dcb, actual_sector_cnt) == 0x54, "DCB actual_sector_cnt offset");
_Static_assert(__builtin_offsetof(struct dcb, unit_on_ctl) == 0xBA, "DCB unit_on_ctl offset");
_Static_assert(__builtin_offsetof(struct dcb, apparent_sector_cnt) == 0xD3, "DCB apparent_sector_cnt offset");
_Static_assert(__builtin_offsetof(struct dcb, apparent_blk_size) == 0xDB, "DCB apparent_blk_size offset");

#define AEP_INITIALIZE           0
#define AEP_SYSTEM_CRIT_SHUTDOWN 1
#define AEP_BOOT_COMPLETE        2
#define AEP_CONFIG_DCB           3
#define AEP_UNCONFIG_DCB         4
#define AEP_IOP_TIMEOUT          5
#define AEP_DEVICE_INQUIRY       6
#define AEP_SYSTEM_SHUTDOWN      14
#define AEP_UNINITIALIZE         15
#define AEP_DCB_LOCK             16
#define AEP_MOUNT_NOTIFY         17
#define AEP_CREATE_VRP           18
#define AEP_DESTROY_VRP          19
#define AEP_REFRESH_DRIVE        20
#define AEP_PEND_UNCONFIG_DCB    21
#define AEP_SYSTEM_REBOOT        26
#define AEP_SUCCESS              0
#define AEP_FAILURE              0xFFFF
#define AEP_NO_MORE_DEVICES      2

#define ISP_CREATE_DDB        0
#define ISP_CREATE_DCB        1
#define ISP_INSERT_CALLDOWN   5
#define ISP_ASSOCIATE_DCB     6
#define ISP_DESTROY_DCB       10

#define DRP_MISC_PD           (1u << 0x13)
#define DRP_IF_STD            0xFF
#define DRP_BT_ESDI           0
#define DRP_REMAIN_RESIDENT   1

#define DCB_type_disk         0
#define DCB_BUS_ESDI          0
#define DCB_SIG_VALID         0x4342u /* 'BC' */
#define DCB_DEV_WRITEABLE     0x02u
#define DCB_DEV_REMOVABLE     0x04u
#define DCB_DEV_LOGICAL       0x4000u
#define DCB_DEV_PHYSICAL      0x8000u
#define DCB_DEV_INVALID_GEOM  0x00080000u
#define DCB_dmd_physical      0x08u
#define DCB_dmd_prot_mode     0x00100000u

#define FERRIC_DUMMY_SECTORS      131072u /* 64 MiB dummy geometry before USB attach (avoid 2880 floppy size) */
#define FERRIC_DCB_ALLOC_SIZE     0x150u  /* Full DCB_disk + DCB_BLOCKDEV size */
#define DCB_TSD_INVALID_PARTITION 0x0001u

#define IOR_READ              0
#define IOR_WRITE             1
#define IOR_VERIFY            2
#define IOR_MEDIA_CHECK       5
#define IOR_MEDIA_CHECK_RESET 6
#define IOR_LOAD_MEDIA        7
#define IOR_EJECT_MEDIA       8
#define IOR_LOCK_MEDIA        9
#define IOR_UNLOCK_MEDIA      0x0A
#define IOR_COMPUTE_GEOM      0x0C
#define IOR_CLEAR_QUEUE       0x10
#define IOR_DOS_RESET         0x11
#define IOR_SET_WRITE_STATUS  0x22
#define IOR_FLUSH_DRIVE       0x27
#define IOR_FLUSH_DRIVE_AND_DISCARD 0x28

#define IORF_SCATTER_GATHER   0x02u
#define IORS_SUCCESS          0
#define IORS_MEDIA_ERROR      0x14
#define IORS_INVALID_COMMAND  0x16
#define IORS_NO_DEVICE        0x17
#define IORS_NO_MEDIA         0x18
#define IORS_UNCERTAIN_MEDIA  0x19

extern u32 ios_register(void *drp);
extern void pdr_call1(void *fn, void *arg);
extern void pdr_zero_bss(void);
extern void thk_aer(void);
extern void thk_request(void);

static struct ilb g_ilb;

typedef struct {
  struct dcb *dcb;
  void *sysCtx;
  FerricSubmitAsyncFn submitFn;
  u32 totalBlocks;
  u32 blockSize;
  volatile u32 attached;
  volatile u32 mediaChanged;
} PdrSlot;

static PdrSlot g_slot;

static void pdr_complete_iop(void *iopPtr, u16 iorStatus) {
  struct iop *p = (struct iop *)iopPtr;
  p->ior.status = iorStatus;
  p->callback_ptr -= 8;
  u32 *cb = (u32 *)p->callback_ptr;
  pdr_call1((void *)cb[0], p);
}

static void pdr_update_geom(struct dcb *d, u32 sectors) {
  if (!d)
    return;
  if (sectors < 64)
    sectors = FERRIC_DUMMY_SECTORS;
  u32 cyl = sectors / (255u * 63u);
  if (!cyl)
    cyl = 1u;
  d->actual_blk_size = 512;
  d->actual_sector_cnt[0] = sectors;
  d->actual_sector_cnt[1] = 0;
  d->actual_spt = 63;
  d->actual_head_cnt = 255;
  d->actual_cyl_cnt = cyl;
  d->apparent_blk_shift = 9;
  d->apparent_blk_size = 512;
  d->apparent_sector_cnt[0] = sectors;
  d->apparent_sector_cnt[1] = 0;
  d->apparent_spt = 63;
  d->apparent_head_cnt = 255;
  d->apparent_cyl_cnt = cyl;
}

static u32 g_ddbCreated;
static u32 g_inqDone;
static struct dcb *g_logDcb;
static u8 g_aepLgn;
extern FerricDrpBundle g_bundle;

static void pdr_on_attach(u32 slot, void *sysCtx, u32 totalBlocks, u32 blockSize,
                          const char *vendor, const char *product,
                          FerricSubmitAsyncFn submitFn) {
  (void)vendor;
  (void)product;
  if (slot != 0 || blockSize != 512u || totalBlocks == 0)
    return;
  g_slot.sysCtx = sysCtx;
  g_slot.submitFn = submitFn;
  g_slot.totalBlocks = totalBlocks;
  g_slot.blockSize = blockSize;
  if (g_slot.dcb) {
    pdr_update_geom(g_slot.dcb, totalBlocks);
    g_slot.dcb->device_flags &= ~DCB_DEV_INVALID_GEOM;
  }
  if (g_logDcb) {
    pdr_update_geom(g_logDcb, totalBlocks);
    g_logDcb->tsd_flags &= (u16)~DCB_TSD_INVALID_PARTITION;
  } else if (g_slot.dcb && g_slot.dcb->next_logical_dcb) {
    /* Unknown TSD logical DCB may be DCB_COMMON only (80 B); stay within 0x4F. */
    u8 *ld = (u8 *)g_slot.dcb->next_logical_dcb;
    *(u16 *)(ld + 0x16) &= (u16)~DCB_TSD_INVALID_PARTITION;
    ld[0x3C] = 9;
  }
  g_slot.mediaChanged = 1;
  g_slot.attached = 1;
  g_bundle.bridge.totalBlocks = totalBlocks;
  g_bundle.bridge.attached = 1;
}

static void pdr_on_detach(u32 slot, void *sysCtx) {
  if (slot != 0 || g_slot.sysCtx != sysCtx)
    return;
  g_slot.attached = 0;
  g_slot.mediaChanged = 1;
  g_slot.submitFn = 0;
  g_slot.sysCtx = 0;
  g_slot.totalBlocks = 0;
  g_bundle.bridge.totalBlocks = 0;
  g_bundle.bridge.attached = 0;
}

/* DISKTSD does not create a logical DCB for standalone IOSUBSYS port drivers
 * without a PnP disk devnode. Create one whole-disk removable logical DCB and
 * associate it with the first free drive letter from E: (4) upward so IFSMGR
 * and FERRICFS receive a live VRP. */
static void pdr_create_logical_vol(void) {
  if (!g_slot.dcb || g_slot.dcb->next_logical_dcb || g_logDcb ||
      !g_ddbCreated || !g_ilb.service_rtn)
    return;

  struct isp_dcb_create dc;
  fu_zero(&dc, sizeof(dc));
  dc.hdr.func = ISP_CREATE_DCB;
  dc.size = FERRIC_DCB_ALLOC_SIZE;
  pdr_call1((void *)g_ilb.service_rtn, &dc);
  if (dc.hdr.result != 0 || !dc.ptr) {
    g_bundle.bridge.cfgCalldownRes = 0x1000u | (dc.hdr.result & 0xFFFu);
    return;
  }

  struct dcb *ld = (struct dcb *)dc.ptr;
  ld->physical_dcb = (u32)g_slot.dcb;
  g_slot.dcb->next_logical_dcb = (u32)ld;

  /* Give the logical DCB its own calldown node (never alias physical ptr_cd). */
  struct isp_calldown ic;
  fu_zero(&ic, sizeof(ic));
  ic.hdr.func = ISP_INSERT_CALLDOWN;
  ic.dcb = (u32)ld;
  ic.req = (u32)&thk_request;
  ic.ddb = g_ddbCreated;
  ic.flags = DCB_dmd_prot_mode;
  ic.lgn = g_aepLgn;
  pdr_call1((void *)g_ilb.service_rtn, &ic);
  if (ic.hdr.result != 0) {
    g_slot.dcb->next_logical_dcb = 0;
    struct isp_dcb_destroy dd;
    fu_zero(&dd, sizeof(dd));
    dd.hdr.func = ISP_DESTROY_DCB;
    dd.dcb = (u32)ld;
    pdr_call1((void *)g_ilb.service_rtn, &dd);
    g_bundle.bridge.cfgCalldownRes = 0x2000u | (ic.hdr.result & 0xFFFu);
    return;
  }

  ld->dmd_flags = DCB_dmd_prot_mode;
  ld->device_flags = DCB_DEV_LOGICAL | DCB_DEV_WRITEABLE | DCB_DEV_REMOVABLE;
  ld->partition_start = 0;
  ld->apparent_blk_shift = 9;
  ld->sig = DCB_SIG_VALID;
  ld->device_type = DCB_type_disk;
  ld->user_drvlet = 0xFFFFu;
  ld->max_xfer_len = 65536;
  ld->max_sg_elements = 16;
  pdr_update_geom(ld, g_slot.attached ? g_slot.totalBlocks : FERRIC_DUMMY_SECTORS);

  u16 lastRes = 0xFFFFu;
  for (u8 drv = 4; drv < 26; drv++) {
    struct isp_dcb_associate ia;
    fu_zero(&ia, sizeof(ia));
    ia.hdr.func = ISP_ASSOCIATE_DCB;
    ia.dcb = (u32)ld;
    ia.drive = drv;
    ia.flags = 0;
    pdr_call1((void *)g_ilb.service_rtn, &ia);
    lastRes = ia.hdr.result;
    if (lastRes == 0) {
      g_logDcb = ld;
      g_slot.dcb->device_flags &= ~DCB_DEV_INVALID_GEOM;
      return;
    }
  }

  g_slot.dcb->next_logical_dcb = 0;
  struct isp_dcb_destroy dd;
  fu_zero(&dd, sizeof(dd));
  dd.hdr.func = ISP_DESTROY_DCB;
  dd.dcb = (u32)ld;
  pdr_call1((void *)g_ilb.service_rtn, &dd);
  g_bundle.bridge.cfgCalldownRes = 0x3000u | (lastRes & 0xFFFu);
}

static void pdr_async_complete_iop(void *iopPtr, u16 iorStatus) {
  g_bundle.bridge.asyncCompletes++;
  g_bundle.bridge.lastCompStatus = iorStatus;
  pdr_complete_iop(iopPtr, iorStatus);
}

FerricDrpBundle g_bundle = {
    .drp = {
        .eyecatch = {'F', 'E', 'R', 'R', 'I', 'C', 'P', 'D'},
        .lgn = DRP_MISC_PD,
        .aer = (u32)&thk_aer,
        .ilb = (u32)&g_ilb,
        .name = "FerricUSB PDR   ",
        .revision = 1,
        .feature_code = 0,
        .if_requirements = DRP_IF_STD,
        .bus_type = DRP_BT_ESDI,
        .reg_result = 0,
        .reference_data = 0,
    },
    .bridge = {
        .magic = FERRIC_PDR_BRIDGE_MAGIC,
        .version = FERRIC_PDR_BRIDGE_VER,
        .onAttach = pdr_on_attach,
        .onDetach = pdr_on_detach,
        .completeIop = pdr_async_complete_iop,
        .extraMagic = FERRIC_PDR_EXTRA_MAGIC,
        .cfgCalldownRes = 0xFFFFu,
        .lastIorFunc = 0xFFFFu,
        .origUserDrvlet = 0xFFFFFFFFu,
        .lastCompStatus = 0xFFFFu,
    },
};

static void copy_pad(char *dst, const char *src, u32 n) {
  u32 i = 0;
  for (; i < n && src[i]; i++)
    dst[i] = src[i];
  for (; i < n; i++)
    dst[i] = ' ';
}

void pdr_aer(struct aep *a) {
  g_bundle.bridge.aepCount++;
  if (a->func < 32u)
    g_bundle.bridge.aepMask |= (1u << a->func);
  switch (a->func) {
  case AEP_INITIALIZE: {
    g_bundle.bridge.initCount++;
    g_aepLgn = a->lgn;
    /* IOS loops asking for additional adapters until we return AEP_FAILURE. */
    if (g_ddbCreated) {
      a->result = AEP_FAILURE;
      return;
    }
    struct aep_init *ai = (struct aep_init *)a;
    struct isp_ddb_create isp;
    fu_zero(&isp, sizeof(isp));
    isp.hdr.func = ISP_CREATE_DDB;
    isp.size = sizeof(struct iosddb);
    pdr_call1((void *)g_ilb.service_rtn, &isp);
    if (isp.hdr.result != 0 || !isp.ptr) {
      a->result = AEP_FAILURE;
      return;
    }
    ((struct iosddb *)isp.ptr)->devnode_ptr = ai->hdevnode;
    g_ddbCreated = isp.ptr;
    a->ddb = isp.ptr;
    ai->max_target = 0;
    ai->max_lun = 0;
    a->result = AEP_SUCCESS;
    return;
  }
  case AEP_DEVICE_INQUIRY: {
    g_bundle.bridge.inqCount++;
    struct aep_dcb *ad = (struct aep_dcb *)a;
    struct dcb *d = (struct dcb *)ad->dcb;
    if (!d || g_inqDone || d->unit_on_ctl != 0 || d->scsi_target_id != 0 ||
        d->scsi_lun != 0) {
      a->result = AEP_NO_MORE_DEVICES;
      return;
    }
    g_bundle.bridge.origUserDrvlet = d->user_drvlet;
    /* A zeroed user_drvlet can be misread by DISKTSD as forcing A:..A:. */
    if (d->user_drvlet == 0)
      d->user_drvlet = 0xFFFFu;
    d->device_type = DCB_type_disk;
    d->bus_type = DCB_BUS_ESDI;
    d->scsi_target_id = d->unit_on_ctl;
    d->device_flags |= DCB_DEV_REMOVABLE | DCB_DEV_WRITEABLE | DCB_DEV_PHYSICAL;
    d->dmd_flags |= DCB_dmd_physical | DCB_dmd_prot_mode;
    d->inquiry_flags[0] = 0;
    d->inquiry_flags[1] = 0x80; /* SCSI RMB removable media bit */
    d->max_xfer_len = 65536;
    d->max_sg_elements = 16;
    pdr_update_geom(d, g_slot.attached ? g_slot.totalBlocks : FERRIC_DUMMY_SECTORS);
    copy_pad(d->vendor_id, "FERRIC", 8);
    copy_pad(d->product_id, "USB MASS STORAGE", 16);
    copy_pad(d->rev_level, "0.38", 4);
    copy_pad(d->port_name, "FERRICPD", 8);
    /* IOS passes a temporary scratch DCB here and copies it into the permanent
     * physical DCB handed to AEP_CONFIG_DCB; wait to bind g_slot.dcb there. */
    g_inqDone = 1;
    a->result = AEP_SUCCESS;
    return;
  }
  case AEP_CONFIG_DCB: {
    g_bundle.bridge.cfgCount++;
    g_aepLgn = a->lgn;
    struct aep_dcb *ad = (struct aep_dcb *)a;
    struct dcb *d = (struct dcb *)ad->dcb;
    if (!d || (g_ddbCreated && a->ddb != g_ddbCreated) ||
        !(d->device_flags & DCB_DEV_PHYSICAL)) {
      a->result = AEP_FAILURE;
      return;
    }
    if (g_slot.dcb == d) {
      a->result = AEP_SUCCESS;
      return;
    }
    if (g_slot.dcb) {
      a->result = AEP_FAILURE;
      return;
    }
    struct isp_calldown ic;
    fu_zero(&ic, sizeof(ic));
    ic.hdr.func = ISP_INSERT_CALLDOWN;
    ic.dcb = ad->dcb;
    ic.req = (u32)&thk_request;
    ic.ddb = a->ddb;
    ic.flags = DCB_dmd_physical | DCB_dmd_prot_mode;
    ic.lgn = a->lgn;
    pdr_call1((void *)g_ilb.service_rtn, &ic);
    g_bundle.bridge.cfgCalldownRes = ic.hdr.result;
    if (ic.hdr.result == 0) {
      g_slot.dcb = d;
      g_bundle.bridge.dcbAddr = (u32)d;
      if (g_slot.attached && g_slot.totalBlocks)
        pdr_update_geom(d, g_slot.totalBlocks);
      a->result = AEP_SUCCESS;
    } else {
      a->result = AEP_FAILURE;
    }
    return;
  }
  case AEP_BOOT_COMPLETE:
    pdr_create_logical_vol();
    a->result = AEP_SUCCESS;
    return;
  case AEP_DCB_LOCK:
  case AEP_MOUNT_NOTIFY:
  case AEP_CREATE_VRP:
  case AEP_DESTROY_VRP:
  case AEP_REFRESH_DRIVE:
  case AEP_UNCONFIG_DCB:
  case AEP_PEND_UNCONFIG_DCB:
  case AEP_UNINITIALIZE:
  case AEP_SYSTEM_CRIT_SHUTDOWN:
  case AEP_SYSTEM_SHUTDOWN:
  case AEP_SYSTEM_REBOOT:
  case AEP_IOP_TIMEOUT:
    a->result = AEP_SUCCESS;
    return;
  default:
    /* Let TSDs/VSDs (e.g. DISKTSD AEP_ASSOCIATE_DCB) claim non-PDR AEPs. */
    a->result = AEP_FAILURE;
    return;
  }
}

void pdr_request(struct iop *p) {
  g_bundle.bridge.reqCount++;
  struct ior *r = &p->ior;
  u16 fn = r->func;
  g_bundle.bridge.lastIorFunc = fn;
  if (fn == IOR_READ || fn == IOR_WRITE) {
    if (!g_slot.attached || !g_slot.submitFn) {
      pdr_complete_iop(p, IORS_NO_MEDIA);
      return;
    }
    u32 lba = r->start_addr[0];
    u32 cnt = r->xfer_count;
    if (cnt == 0) {
      pdr_complete_iop(p, IORS_SUCCESS);
      return;
    }
    u32 isWrite = (fn == IOR_WRITE) ? 1u : 0u;
    u32 isSG = (r->flags & IORF_SCATTER_GATHER) ? 1u : 0u;
    g_bundle.bridge.asyncSubmits++;
    g_bundle.bridge.lastReadFlags = r->flags;
    if (!g_slot.submitFn(g_slot.sysCtx, p, lba, cnt, (void *)r->buffer_ptr,
                         isWrite, isSG)) {
      pdr_complete_iop(p, IORS_NO_DEVICE);
    }
    return;
  }
  if (fn == IOR_COMPUTE_GEOM) {
    u32 secs = g_slot.attached ? g_slot.totalBlocks : FERRIC_DUMMY_SECTORS;
    struct dcb *d = (struct dcb *)p->physical_dcb;
    pdr_update_geom(d, secs);
    if (g_logDcb)
      pdr_update_geom(g_logDcb, secs);
    pdr_complete_iop(p, IORS_SUCCESS);
    return;
  }
  if (fn == IOR_MEDIA_CHECK || fn == IOR_MEDIA_CHECK_RESET) {
    g_slot.mediaChanged = 0;
    pdr_complete_iop(p, g_slot.attached ? IORS_SUCCESS : IORS_NO_MEDIA);
    return;
  }
  if (fn == IOR_LOCK_MEDIA || fn == IOR_UNLOCK_MEDIA ||
      fn == IOR_CLEAR_QUEUE || fn == IOR_DOS_RESET ||
      fn == IOR_SET_WRITE_STATUS ||
      fn == IOR_FLUSH_DRIVE || fn == IOR_FLUSH_DRIVE_AND_DISCARD) {
    pdr_complete_iop(p, IORS_SUCCESS);
    return;
  }
  if (fn == IOR_VERIFY || fn == IOR_LOAD_MEDIA || fn == IOR_EJECT_MEDIA) {
    pdr_complete_iop(p, g_slot.attached ? IORS_SUCCESS : IORS_NO_MEDIA);
    return;
  }
  pdr_complete_iop(p, IORS_INVALID_COMMAND);
}

/* Initialized in .data (survives repeated VXDLDR dynamic init calls before BSS zeroing). */
#define STATE_NEW 0x4E455731u
#define STATE_REG 0x52454731u
static u32 g_regState = STATE_NEW;

u32 pdr_control(u32 msg, u32 ebx, u32 edx) {
  (void)ebx;
  (void)edx;
  /* Sys_Dynamic_Device_Init (0x1B) or Device_Init (0x01) */
  if (msg == 0x1B || msg == 0x01) {
    if (g_regState == STATE_REG)
      return 0;
    pdr_zero_bss();
    g_bundle.drp.reg_result = 0;
    ios_register(&g_bundle.drp);
    g_bundle.bridge.regResult = g_bundle.drp.reg_result;
    if (g_bundle.drp.reg_result == DRP_REMAIN_RESIDENT) {
      g_regState = STATE_REG;
      return 0; /* carry clear = success */
    }
    return 1; /* carry set = fail */
  }
  return 0;
}
