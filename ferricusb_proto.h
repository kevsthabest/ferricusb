/* Shared USB Bulk-Only Transport (BOT 1.0), SCSI Transparent Command Set,
 * USB Configuration Descriptor parser, and IOCTL definitions for FerricUSB. */
#ifndef FERRICUSB_PROTO_H
#define FERRICUSB_PROTO_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

/* IOCTL codes (FILE_DEVICE_UNKNOWN=0x22, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define IOCTL_FERRICUSB_GET_INFO     0x00222000u
#define IOCTL_FERRICUSB_PROBE        0x00222004u
#define IOCTL_FERRICUSB_READ_SECTORS 0x00222008u
#define IOCTL_FERRICUSB_RESET        0x0022200Cu
#define IOCTL_FERRICUSB_DIAG         0x00222010u

#define FERRICUSB_MAX_SECTORS_PER_IO 8u
#define FERRICUSB_BOT_CBW_SIG 0x43425355u /* "USBC" */
#define FERRICUSB_BOT_CSW_SIG 0x53425355u /* "USBS" */

#pragma pack(push, 1)
typedef struct {
  u32 dCBWSignature;
  u32 dCBWTag;
  u32 dCBWDataTransferLength;
  u8 bmCBWFlags;
  u8 bCBWLUN;
  u8 bCBWCBLength;
  u8 CBWCB[16];
} BotCbw;

typedef struct {
  u32 dCSWSignature;
  u32 dCSWTag;
  u32 dCSWDataResidue;
  u8 bCSWStatus;
} BotCsw;
#pragma pack(pop)

_Static_assert(sizeof(BotCbw) == 31, "BotCbw must be 31 bytes");
_Static_assert(sizeof(BotCsw) == 13, "BotCsw must be 13 bytes");

typedef struct {
  u32 lba;
  u32 count;
} FerricUsbReadReq;

typedef struct {
  u16 vid;
  u16 pid;
  u16 bcdDevice;
  u8 ifaceNum;
  u8 altSetting;
  u8 subClass;
  u8 protocol;
  u8 bulkInEp;
  u8 bulkOutEp;
  u16 maxPktIn;
  u16 maxPktOut;
  u32 ready;
  u32 lastNtStatus;
  u32 lastUrbStatus;
  u32 totalBlocks;
  u32 blockSize;
  u8 senseKey;
  u8 asc;
  u8 ascq;
  u8 pad;
  char vendor[9];
  char product[17];
  char rev[5];
  char pad2[1];
} FerricUsbInfo;

typedef struct {
  int found;
  u8 configValue;
  u8 ifaceNum;
  u8 altSetting;
  u8 subClass;
  u8 protocol;
  u8 numEndpoints;
  u8 bulkInEp;
  u8 bulkOutEp;
  u16 maxPktIn;
  u16 maxPktOut;
} FerricUsbConfigParse;

static void fu_zero(void *p, u32 n) {
  u8 *b = (u8 *)p;
  for (u32 i = 0; i < n; i++)
    b[i] = 0;
}

static void fu_copy(void *dst, const void *src, u32 n) {
  u8 *d = (u8 *)dst;
  const u8 *s = (const u8 *)src;
  for (u32 i = 0; i < n; i++)
    d[i] = s[i];
}

static u32 fu_be32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static void fu_put_be32(u8 *p, u32 v) {
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)(v & 0xFFu);
}

static void fu_put_be16(u8 *p, u16 v) {
  p[0] = (u8)(v >> 8);
  p[1] = (u8)(v & 0xFFu);
}

/* Parse a raw USB Configuration Descriptor buffer for a Mass Storage Bulk-Only
 * interface (Class 0x08, Protocol 0x50) with Bulk-In and Bulk-Out endpoints. */
static int ferricusb_parse_config(const u8 *buf, u32 len,
                                  FerricUsbConfigParse *out) {
  fu_zero(out, sizeof(*out));
  if (!buf || len < 9 || buf[0] < 9 || buf[1] != 2)
    return 0;
  u32 total = (u32)buf[2] | ((u32)buf[3] << 8);
  if (total > len)
    total = len;
  out->configValue = buf[5];

  int inMsc = 0;
  u32 pos = 0;
  while (pos + 2 <= total) {
    u8 dlen = buf[pos];
    u8 dtype = buf[pos + 1];
    if (dlen < 2 || pos + dlen > total)
      break;
    if (dtype == 4 && dlen >= 9) { /* Interface descriptor */
      if (inMsc && out->bulkInEp && out->bulkOutEp)
        break;
      u8 iclass = buf[pos + 5];
      u8 isub = buf[pos + 6];
      u8 iproto = buf[pos + 7];
      if (iclass == 0x08 && iproto == 0x50) {
        inMsc = 1;
        out->ifaceNum = buf[pos + 2];
        out->altSetting = buf[pos + 3];
        out->numEndpoints = buf[pos + 4];
        out->subClass = isub;
        out->protocol = iproto;
        out->bulkInEp = 0;
        out->bulkOutEp = 0;
        out->maxPktIn = 0;
        out->maxPktOut = 0;
      } else {
        inMsc = 0;
      }
    } else if (dtype == 5 && dlen >= 7 && inMsc) { /* Endpoint descriptor */
      u8 epAddr = buf[pos + 2];
      u8 attr = buf[pos + 3];
      u16 maxPkt = (u16)buf[pos + 4] | ((u16)buf[pos + 5] << 8);
      if ((attr & 3u) == 2u) { /* Bulk endpoint */
        if (epAddr & 0x80u) {
          if (!out->bulkInEp) {
            out->bulkInEp = epAddr;
            out->maxPktIn = maxPkt;
          }
        } else {
          if (!out->bulkOutEp) {
            out->bulkOutEp = epAddr;
            out->maxPktOut = maxPkt;
          }
        }
      }
    }
    pos += dlen;
  }
  if (out->bulkInEp && out->bulkOutEp) {
    out->found = 1;
    return 1;
  }
  return 0;
}

static void bot_build_cbw(BotCbw *cbw, u32 tag, u32 dataLen, int dataIn,
                          u8 lun, const u8 *cdb, u8 cdbLen) {
  fu_zero(cbw, sizeof(*cbw));
  cbw->dCBWSignature = FERRICUSB_BOT_CBW_SIG;
  cbw->dCBWTag = tag;
  cbw->dCBWDataTransferLength = dataLen;
  cbw->bmCBWFlags = dataIn ? 0x80u : 0x00u;
  cbw->bCBWLUN = lun & 0x0Fu;
  cbw->bCBWCBLength = (cdbLen > 16) ? 16 : cdbLen;
  fu_copy(cbw->CBWCB, cdb, cbw->bCBWCBLength);
}

static int bot_validate_csw(const BotCsw *csw, u32 expectedTag) {
  if (csw->dCSWSignature != FERRICUSB_BOT_CSW_SIG)
    return -1; /* invalid signature -> reset recovery */
  if (csw->dCSWTag != expectedTag)
    return -2; /* tag mismatch -> reset recovery */
  if (csw->bCSWStatus > 2)
    return -3; /* reserved status -> reset recovery */
  return (int)csw->bCSWStatus; /* 0=pass, 1=fail, 2=phase error */
}

static void scsi_build_tur(u8 cdb[6]) { fu_zero(cdb, 6); }

static void scsi_build_inquiry(u8 cdb[6], u8 allocLen) {
  fu_zero(cdb, 6);
  cdb[0] = 0x12;
  cdb[4] = allocLen;
}

static void scsi_build_request_sense(u8 cdb[6], u8 allocLen) {
  fu_zero(cdb, 6);
  cdb[0] = 0x03;
  cdb[4] = allocLen;
}

static void scsi_build_read_cap10(u8 cdb[10]) {
  fu_zero(cdb, 10);
  cdb[0] = 0x25;
}

static void scsi_build_read10(u8 cdb[10], u32 lba, u16 blocks) {
  fu_zero(cdb, 10);
  cdb[0] = 0x28;
  fu_put_be32(cdb + 2, lba);
  fu_put_be16(cdb + 7, blocks);
}

static void scsi_build_write10(u8 cdb[10], u32 lba, u16 blocks) {
  fu_zero(cdb, 10);
  cdb[0] = 0x2A;
  fu_put_be32(cdb + 2, lba);
  fu_put_be16(cdb + 7, blocks);
}

/* Ring-0 bridge shared between FERRICUS.PDR (IOS port driver) and FERRICUS.SYS (WDM).
 * Located by FERRICUS.SYS via VMM Get_DDB("FERRICPD") -> DDB_Reference_Data + sizeof(DRP). */
#define FERRIC_PDR_BRIDGE_MAGIC 0x44505546u /* "FUPD" */
#define FERRIC_PDR_BRIDGE_VER   0x00020000u

#define FERRIC_PDR_EXTRA_MAGIC  0x45583038u /* "EX08" */

typedef int (*FerricSubmitAsyncFn)(void *sysCtx, void *iop, u32 lba, u32 count,
                                   void *buf, u32 isWrite, u32 isSG);

typedef struct {
  u32 magic;
  u32 version;
  void (*onAttach)(u32 slot, void *sysCtx, u32 totalBlocks, u32 blockSize,
                   const char *vendor, const char *product,
                   FerricSubmitAsyncFn submitFn);
  void (*onDetach)(u32 slot, void *sysCtx);
  void (*completeIop)(void *iop, u16 iorStatus);
  /* Live Ring-0 telemetry populated by FERRICUS.PDR */
  u32 regResult;
  u32 aepCount;
  u32 initCount;
  u32 inqCount;
  u32 cfgCount;
  u32 reqCount;
  u32 dcbAddr;
  u32 attached;
  /* Extended 0.3.8 telemetry (guarded by extraMagic; ABI-compatible with 0.3.1 .SYS) */
  u32 extraMagic;
  u32 aepMask;
  u32 cfgCalldownRes;
  u32 lastIorFunc;
  u32 totalBlocks;
  u32 origUserDrvlet;
  u32 asyncSubmits;
  u32 asyncCompletes;
  u32 lastCompStatus;
  u32 lastReadFlags;
} FerricPdrBridge;

#if defined(__i386__)
_Static_assert(__builtin_offsetof(FerricPdrBridge, magic) == 0, "bridge magic");
_Static_assert(__builtin_offsetof(FerricPdrBridge, version) == 4, "bridge version");
_Static_assert(__builtin_offsetof(FerricPdrBridge, onAttach) == 8, "bridge onAttach");
_Static_assert(__builtin_offsetof(FerricPdrBridge, onDetach) == 12, "bridge onDetach");
_Static_assert(__builtin_offsetof(FerricPdrBridge, completeIop) == 16, "bridge completeIop");
#endif

/* Live Ring-0 telemetry populated by FERRICFS.VXD (at DDB_Reference_Data). */
#define FERRIC_FS_DIAG_MAGIC 0x46534646u /* "FFSF" */
#define FERRIC_FS_DIAG_VER   0x00020000u

typedef struct {
  u32 magic;
  u32 version;
  u32 initReached;
  u32 ifsVer;
  u32 iosRegResult;
  u32 mountRegRet;
  u32 mountCalls;
  u32 verifyCalls;
  u32 lastDrive;
  u32 lastBlockSize;
  u32 lastPartOff;
  u32 lastMountRet;
  u32 lastFsType;
  /* Extended 0.3.5 mount/IOR telemetry */
  u32 ilbServiceRtn;
  u32 volNewFails;
  u32 lastVolNewErr;
  u32 iosReadCalls;
  u32 lastIorStatus;
  u32 lastVrp;
  u32 lastVrpDev;
  u32 lastVrpMaxReq;
  u32 lastVbrSig;
} FerricFsDiag;

/* Combined diagnostic snapshot returned by \\.\FERRICFS IOCTL 1. */
typedef struct {
  u32 sysBridgeAttached;
  u32 pdrFound;
  u32 pdrRegResult;
  u32 pdrAepCount;
  u32 pdrInitCount;
  u32 pdrInqCount;
  u32 pdrCfgCount;
  u32 pdrReqCount;
  u32 pdrDcbAddr;
  u32 pdrAttached;
  u32 pdrDcbDriveLttr;
  u32 pdrDcbVrp;
  u32 fsFound;
  FerricFsDiag fs;
  /* Extended 0.3.5+ DCB and PDR telemetry */
  u32 pdrLogDcb;
  u32 pdrPhysPtrCd;
  u32 pdrLogPtrCd;
  u32 pdrPhysDevFlags;
  u32 pdrLogDevFlags;
  u32 pdrLogTsdFlags;
  u32 pdrPhysUserDrvlet;
  u32 pdrPhysAppSec;
  u32 pdrAepMask;
  u32 pdrCfgCalldownRes;
  u32 pdrLastIorFunc;
  u32 pdrTotalBlocks;
  u32 pdrOrigUserDrvlet;
  u32 pdrAsyncSubmits;
  u32 pdrAsyncCompletes;
  u32 pdrLastCompStatus;
  u32 pdrLastReadFlags;
} FerricDiag;

/* Strictly read-only IOS DCB snapshot returned by \\.\FERRICFS IOCTL 2. */
#define FERRIC_MAX_DCBS 24u

typedef struct {
  u32 addr;
  u32 physDcb;
  u32 nextLog;
  u32 ptrCd;
  u32 vrp;
  u32 dmdFlags;
  u32 devFlags;
  u32 partStartOrActualSec;
  u32 appSec;
  u16 tsdFlags;
  u16 userDrvlet;
  u8 driveLttr;
  u8 unitNum;
  u8 devType;
  u8 partTypeOrBus;
  char portName[9];
  u8 pad[3];
} FerricDcbEntry;

typedef struct {
  u32 count;
  FerricDcbEntry entries[FERRIC_MAX_DCBS];
} FerricDcbList;

/* Win9x IOS logical scatter-gather entry ({sector_count, linear_ptr}, 0-terminated). */
typedef struct {
  u32 sectors;
  u32 linearPtr;
} Win9xLogicalSgd;

static void scsi_copy_ascii(char *dst, const u8 *src, u32 n) {
  for (u32 i = 0; i < n; i++) {
    u8 c = src[i];
    dst[i] = (c >= 32 && c < 127) ? (char)c : ' ';
  }
  dst[n] = 0;
  while (n > 0 && dst[n - 1] == ' ')
    dst[--n] = 0;
}

static int scsi_parse_inquiry(const u8 *buf, u32 len, char vendor[9],
                              char product[17], char rev[5]) {
  if (!buf || len < 36)
    return 0;
  scsi_copy_ascii(vendor, buf + 8, 8);
  scsi_copy_ascii(product, buf + 16, 16);
  scsi_copy_ascii(rev, buf + 32, 4);
  return 1;
}

static int scsi_parse_read_cap10(const u8 *buf, u32 len, u32 *totalBlocks,
                                 u32 *blockSize) {
  if (!buf || len < 8)
    return 0;
  u32 lastLba = fu_be32(buf);
  u32 blkSz = fu_be32(buf + 4);
  if (blkSz == 0 || blkSz > 65536)
    return 0;
  *totalBlocks = (lastLba == 0xFFFFFFFFu) ? 0xFFFFFFFFu : (lastLba + 1u);
  *blockSize = blkSz;
  return 1;
}

#endif /* FERRICUSB_PROTO_H */
