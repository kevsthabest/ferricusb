/* FerricUSB 0.1.0 - Minimal Win98 SE WDM 1.0 USB Mass Storage (BOT) Driver.
 * Uses ONLY verified Win98 SE NTOSKRNL.EXE (NTKERN) exports — zero USBD.SYS,
 * HAL.dll, or MSVCRT dependencies. Works on both OHCI (USBD.SYS) and NEC
 * EHCI (NUSBD.SYS). */
#include <ntddk.h>
#include <usbdi.h>
#include <usbioctl.h>
#include <stddef.h>
#include "ferricusb_proto.h"

#define FU_TAG 0x53554646u /* 'FFUS' */
#define FU_MAX_SLOTS 4

typedef struct {
  PDEVICE_OBJECT self;
  PDEVICE_OBJECT lower;
  PDEVICE_OBJECT pdo;
  LONG slot;
  LONG removed;
  LONG pendingIo;
  KEVENT removeEvent;
  KEVENT ioLock; /* SynchronizationEvent mutex for BOT transactions */

  USBD_CONFIGURATION_HANDLE configHandle;
  USBD_PIPE_HANDLE bulkInPipe;
  USBD_PIPE_HANDLE bulkOutPipe;
  u32 nextTag;

  FerricPdrBridge *bridge;
  FerricUsbInfo info;
} FuDevExt;

static LONG g_slotUsed[FU_MAX_SLOTS];

static int fuEnterIo(FuDevExt *dx) {
  InterlockedIncrement(&dx->pendingIo);
  if (dx->removed) {
    if (InterlockedDecrement(&dx->pendingIo) == 0)
      KeSetEvent(&dx->removeEvent, IO_NO_INCREMENT, FALSE);
    return 0;
  }
  return 1;
}

static void fuLeaveIo(FuDevExt *dx) {
  if (InterlockedDecrement(&dx->pendingIo) == 0)
    KeSetEvent(&dx->removeEvent, IO_NO_INCREMENT, FALSE);
}

static void fuSleepMs(int ms) {
  LARGE_INTEGER delay;
  delay.QuadPart = -(LONGLONG)ms * 10000LL;
  KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

static NTSTATUS fuSubmitUrb(FuDevExt *dx, PURB urb, int timeoutMs) {
  KEVENT ev;
  IO_STATUS_BLOCK iosb;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  iosb.Status = STATUS_UNSUCCESSFUL;
  iosb.Information = 0;

  PIRP irp = IoBuildDeviceIoControlRequest(
      IOCTL_INTERNAL_USB_SUBMIT_URB, dx->lower, NULL, 0, NULL, 0, TRUE, &ev,
      &iosb);
  if (!irp)
    return STATUS_INSUFFICIENT_RESOURCES;

  PIO_STACK_LOCATION sp = IoGetNextIrpStackLocation(irp);
  sp->Parameters.Others.Argument1 = urb;

  NTSTATUS st = IoCallDriver(dx->lower, irp);
  if (st == STATUS_PENDING) {
    LARGE_INTEGER to;
    to.QuadPart = -(LONGLONG)timeoutMs * 10000LL;
    NTSTATUS wst = KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE,
                                         timeoutMs > 0 ? &to : NULL);
    if (wst == STATUS_TIMEOUT) {
      IoCancelIrp(irp);
      KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
      st = STATUS_IO_TIMEOUT;
    } else {
      st = iosb.Status;
    }
  }
  dx->info.lastNtStatus = (u32)st;
  dx->info.lastUrbStatus = (u32)urb->UrbHeader.Status;
  return st;
}

static NTSTATUS fuGetDescriptor(FuDevExt *dx, UCHAR descType, UCHAR index,
                                void *buf, ULONG len) {
  URB *urb = (URB *)ExAllocatePoolWithTag(NonPagedPool,
                                          sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
                                          FU_TAG);
  if (!urb)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST));
  urb->UrbControlDescriptorRequest.Hdr.Length =
      (USHORT)sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST);
  urb->UrbControlDescriptorRequest.Hdr.Function =
      URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE;
  urb->UrbControlDescriptorRequest.TransferBufferLength = len;
  urb->UrbControlDescriptorRequest.TransferBuffer = buf;
  urb->UrbControlDescriptorRequest.DescriptorType = descType;
  urb->UrbControlDescriptorRequest.Index = index;

  NTSTATUS st = fuSubmitUrb(dx, urb, 4000);
  ExFreePool(urb);
  return st;
}

static NTSTATUS fuResetPipe(FuDevExt *dx, USBD_PIPE_HANDLE pipe) {
  if (!pipe)
    return STATUS_INVALID_PARAMETER;
  URB *urb = (URB *)ExAllocatePoolWithTag(NonPagedPool,
                                          sizeof(struct _URB_PIPE_REQUEST),
                                          FU_TAG);
  if (!urb)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(urb, sizeof(struct _URB_PIPE_REQUEST));
  urb->UrbPipeRequest.Hdr.Length = (USHORT)sizeof(struct _URB_PIPE_REQUEST);
  urb->UrbPipeRequest.Hdr.Function = URB_FUNCTION_RESET_PIPE;
  urb->UrbPipeRequest.PipeHandle = pipe;
  NTSTATUS st = fuSubmitUrb(dx, urb, 3000);
  ExFreePool(urb);
  return st;
}

static NTSTATUS fuBulkOnlyReset(FuDevExt *dx) {
  URB *urb = (URB *)ExAllocatePoolWithTag(
      NonPagedPool, sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST), FU_TAG);
  if (!urb)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(urb, sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST));
  urb->UrbControlVendorClassRequest.Hdr.Length =
      (USHORT)sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST);
  urb->UrbControlVendorClassRequest.Hdr.Function = URB_FUNCTION_CLASS_INTERFACE;
  urb->UrbControlVendorClassRequest.TransferFlags = 0;
  urb->UrbControlVendorClassRequest.Request = 0xFF; /* Bulk-Only Mass Storage Reset */
  urb->UrbControlVendorClassRequest.Value = 0;
  urb->UrbControlVendorClassRequest.Index = dx->info.ifaceNum;
  NTSTATUS st = fuSubmitUrb(dx, urb, 4000);
  ExFreePool(urb);

  fuSleepMs(50);
  if (dx->bulkInPipe)
    fuResetPipe(dx, dx->bulkInPipe);
  if (dx->bulkOutPipe)
    fuResetPipe(dx, dx->bulkOutPipe);
  return st;
}

static NTSTATUS fuBulkTransfer(FuDevExt *dx, USBD_PIPE_HANDLE pipe, int isIn,
                               void *buf, ULONG len, ULONG *actualOut) {
  if (actualOut)
    *actualOut = 0;
  URB *urb = (URB *)ExAllocatePoolWithTag(
      NonPagedPool, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER), FU_TAG);
  if (!urb)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER));
  urb->UrbBulkOrInterruptTransfer.Hdr.Length =
      (USHORT)sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER);
  urb->UrbBulkOrInterruptTransfer.Hdr.Function =
      URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER;
  urb->UrbBulkOrInterruptTransfer.PipeHandle = pipe;
  urb->UrbBulkOrInterruptTransfer.TransferFlags =
      isIn ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK)
           : USBD_TRANSFER_DIRECTION_OUT;
  urb->UrbBulkOrInterruptTransfer.TransferBufferLength = len;
  urb->UrbBulkOrInterruptTransfer.TransferBuffer = buf;

  NTSTATUS st = fuSubmitUrb(dx, urb, 6000);
  if (actualOut)
    *actualOut = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
  ExFreePool(urb);
  return st;
}

/* Execute one USB Bulk-Only Transport command (CBW -> optional Data -> CSW).
 * Returns STATUS_SUCCESS on CSW Pass (0), STATUS_IO_DEVICE_ERROR on CSW Fail (1)
 * or transport failure. Caller must hold dx->ioLock. */
static NTSTATUS fuBotCommand(FuDevExt *dx, const u8 *cdb, u8 cdbLen,
                             void *dataBuf, u32 dataLen, int dataIn,
                             u8 *cswStatusOut, u32 *actualOut) {
  if (cswStatusOut)
    *cswStatusOut = 0xFF;
  if (actualOut)
    *actualOut = 0;
  if (!dx->bulkInPipe || !dx->bulkOutPipe)
    return STATUS_DEVICE_NOT_READY;

  BotCbw *cbw = (BotCbw *)ExAllocatePoolWithTag(NonPagedPool, 64, FU_TAG);
  if (!cbw)
    return STATUS_INSUFFICIENT_RESOURCES;
  BotCsw *csw = (BotCsw *)((u8 *)cbw + 32);

  u32 tag = ++dx->nextTag;
  if (!tag)
    tag = ++dx->nextTag;
  bot_build_cbw(cbw, tag, dataLen, dataIn, 0, cdb, cdbLen);

  /* 1. Send 31-byte CBW */
  ULONG got = 0;
  NTSTATUS st = fuBulkTransfer(dx, dx->bulkOutPipe, 0, cbw, 31, &got);
  if (!NT_SUCCESS(st) || got != 31) {
    fuBulkOnlyReset(dx);
    ExFreePool(cbw);
    return STATUS_IO_DEVICE_ERROR;
  }

  /* 2. Optional Data stage */
  if (dataLen > 0 && dataBuf) {
    ULONG dataGot = 0;
    NTSTATUS dst = fuBulkTransfer(dx, dataIn ? dx->bulkInPipe : dx->bulkOutPipe,
                                  dataIn, dataBuf, dataLen, &dataGot);
    if (actualOut)
      *actualOut = dataGot;
    if (!NT_SUCCESS(dst)) {
      /* On STALL during data phase, BOT 1.0 requires clearing halt and reading CSW. */
      fuResetPipe(dx, dataIn ? dx->bulkInPipe : dx->bulkOutPipe);
    }
  }

  /* 3. Read 13-byte CSW (retry once after resetting Bulk-In on STALL) */
  fu_zero(csw, sizeof(*csw));
  got = 0;
  st = fuBulkTransfer(dx, dx->bulkInPipe, 1, csw, 13, &got);
  if (!NT_SUCCESS(st)) {
    fuResetPipe(dx, dx->bulkInPipe);
    got = 0;
    st = fuBulkTransfer(dx, dx->bulkInPipe, 1, csw, 13, &got);
  }
  if (!NT_SUCCESS(st) || got != 13) {
    fuBulkOnlyReset(dx);
    ExFreePool(cbw);
    return STATUS_IO_DEVICE_ERROR;
  }

  int cswRes = bot_validate_csw(csw, tag);
  if (cswRes < 0 || cswRes == 2) {
    /* Invalid CSW or Phase Error -> mandatory Bulk-Only Reset Recovery */
    fuBulkOnlyReset(dx);
    ExFreePool(cbw);
    return STATUS_IO_DEVICE_ERROR;
  }
  if (cswStatusOut)
    *cswStatusOut = (u8)cswRes;
  ExFreePool(cbw);
  return (cswRes == 0) ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static void fuRequestSense(FuDevExt *dx) {
  u8 *sense = (u8 *)ExAllocatePoolWithTag(NonPagedPool, 18, FU_TAG);
  if (!sense)
    return;
  fu_zero(sense, 18);
  u8 cdb[6], cs = 0;
  u32 got = 0;
  scsi_build_request_sense(cdb, 18);
  if (NT_SUCCESS(fuBotCommand(dx, cdb, 6, sense, 18, 1, &cs, &got)) &&
      got >= 14) {
    dx->info.senseKey = sense[2] & 0x0Fu;
    dx->info.asc = sense[12];
    dx->info.ascq = sense[13];
  }
  ExFreePool(sense);
}

static NTSTATUS fuProbeDevice(FuDevExt *dx) {
  dx->info.ready = 0;
  dx->info.totalBlocks = 0;
  dx->info.blockSize = 0;
  dx->info.senseKey = dx->info.asc = dx->info.ascq = 0;

  u8 *buf = (u8 *)ExAllocatePoolWithTag(NonPagedPool, 64, FU_TAG);
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;

  /* 1. SCSI INQUIRY (36 bytes) */
  u8 cdb6[6], cdb10[10], cs = 0;
  u32 got = 0;
  fu_zero(buf, 36);
  scsi_build_inquiry(cdb6, 36);
  NTSTATUS st = fuBotCommand(dx, cdb6, 6, buf, 36, 1, &cs, &got);
  if (!NT_SUCCESS(st)) {
    fuRequestSense(dx);
    ExFreePool(buf);
    return st;
  }
  scsi_parse_inquiry(buf, got, dx->info.vendor, dx->info.product, dx->info.rev);

  /* 2. TEST UNIT READY (retry up to 5 times to clear power-on Unit Attention) */
  int turOk = 0;
  for (int i = 0; i < 5; i++) {
    scsi_build_tur(cdb6);
    st = fuBotCommand(dx, cdb6, 6, NULL, 0, 0, &cs, NULL);
    if (NT_SUCCESS(st)) {
      turOk = 1;
      break;
    }
    fuRequestSense(dx);
    fuSleepMs(200);
  }
  if (!turOk) {
    ExFreePool(buf);
    return STATUS_DEVICE_NOT_READY;
  }

  /* 3. READ CAPACITY(10) (8 bytes) */
  fu_zero(buf, 8);
  scsi_build_read_cap10(cdb10);
  st = fuBotCommand(dx, cdb10, 10, buf, 8, 1, &cs, &got);
  if (!NT_SUCCESS(st) ||
      !scsi_parse_read_cap10(buf, got, &dx->info.totalBlocks,
                             &dx->info.blockSize)) {
    fuRequestSense(dx);
    ExFreePool(buf);
    return STATUS_IO_DEVICE_ERROR;
  }

  dx->info.ready = 1;
  ExFreePool(buf);
  return STATUS_SUCCESS;
}

static NTSTATUS fuConfigureDevice(FuDevExt *dx) {
  /* 1. Read 18-byte USB Device Descriptor */
  USB_DEVICE_DESCRIPTOR *dd = (USB_DEVICE_DESCRIPTOR *)ExAllocatePoolWithTag(
      NonPagedPool, sizeof(USB_DEVICE_DESCRIPTOR), FU_TAG);
  if (!dd)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(dd, sizeof(*dd));
  NTSTATUS st = fuGetDescriptor(dx, USB_DEVICE_DESCRIPTOR_TYPE, 0, dd,
                                sizeof(*dd));
  if (NT_SUCCESS(st)) {
    dx->info.vid = dd->idVendor;
    dx->info.pid = dd->idProduct;
    dx->info.bcdDevice = dd->bcdDevice;
  }
  ExFreePool(dd);
  if (!NT_SUCCESS(st))
    return st;

  /* 2. Read 9-byte Config Descriptor header to get wTotalLength */
  USB_CONFIGURATION_DESCRIPTOR *cfgHdr =
      (USB_CONFIGURATION_DESCRIPTOR *)ExAllocatePoolWithTag(NonPagedPool, 9,
                                                            FU_TAG);
  if (!cfgHdr)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(cfgHdr, 9);
  st = fuGetDescriptor(dx, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, cfgHdr, 9);
  USHORT totalLen = cfgHdr->wTotalLength;
  ExFreePool(cfgHdr);
  if (!NT_SUCCESS(st) || totalLen < 9 || totalLen > 4096)
    return STATUS_UNSUCCESSFUL;

  /* 3. Read full Configuration Descriptor */
  u8 *cfgBuf = (u8 *)ExAllocatePoolWithTag(NonPagedPool, totalLen, FU_TAG);
  if (!cfgBuf)
    return STATUS_INSUFFICIENT_RESOURCES;
  fu_zero(cfgBuf, totalLen);
  st = fuGetDescriptor(dx, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, cfgBuf,
                       totalLen);
  if (!NT_SUCCESS(st)) {
    ExFreePool(cfgBuf);
    return st;
  }

  FerricUsbConfigParse parsed;
  if (!ferricusb_parse_config(cfgBuf, totalLen, &parsed)) {
    ExFreePool(cfgBuf);
    return STATUS_DEVICE_CONFIGURATION_ERROR;
  }

  dx->info.ifaceNum = parsed.ifaceNum;
  dx->info.altSetting = parsed.altSetting;
  dx->info.subClass = parsed.subClass;
  dx->info.protocol = parsed.protocol;
  dx->info.bulkInEp = parsed.bulkInEp;
  dx->info.bulkOutEp = parsed.bulkOutEp;
  dx->info.maxPktIn = parsed.maxPktIn;
  dx->info.maxPktOut = parsed.maxPktOut;

  /* 4. Build URB_FUNCTION_SELECT_CONFIGURATION manually (zero USBD.SYS imports) */
  ULONG numPipes = parsed.numEndpoints;
  if (numPipes < 2)
    numPipes = 2;
  if (numPipes > 16)
    numPipes = 16;
  USHORT ifaceLen = (USHORT)(offsetof(USBD_INTERFACE_INFORMATION, Pipes) +
                             numPipes * sizeof(USBD_PIPE_INFORMATION));
  USHORT urbLen = (USHORT)(offsetof(struct _URB_SELECT_CONFIGURATION, Interface) +
                           ifaceLen);
  URB *urb = (URB *)ExAllocatePoolWithTag(NonPagedPool, urbLen, FU_TAG);
  if (!urb) {
    ExFreePool(cfgBuf);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  fu_zero(urb, urbLen);
  urb->UrbSelectConfiguration.Hdr.Length = urbLen;
  urb->UrbSelectConfiguration.Hdr.Function = URB_FUNCTION_SELECT_CONFIGURATION;
  urb->UrbSelectConfiguration.ConfigurationDescriptor =
      (PUSB_CONFIGURATION_DESCRIPTOR)cfgBuf;
  urb->UrbSelectConfiguration.Interface.Length = ifaceLen;
  urb->UrbSelectConfiguration.Interface.InterfaceNumber = parsed.ifaceNum;
  urb->UrbSelectConfiguration.Interface.AlternateSetting = parsed.altSetting;
  for (ULONG i = 0; i < numPipes; i++)
    urb->UrbSelectConfiguration.Interface.Pipes[i].MaximumTransferSize = 4096;

  st = fuSubmitUrb(dx, urb, 4000);
  if (NT_SUCCESS(st)) {
    dx->configHandle = urb->UrbSelectConfiguration.ConfigurationHandle;
    PUSBD_INTERFACE_INFORMATION ii = &urb->UrbSelectConfiguration.Interface;
    for (ULONG i = 0; i < ii->NumberOfPipes && i < numPipes; i++) {
      USBD_PIPE_INFORMATION *p = &ii->Pipes[i];
      if (p->PipeType == UsbdPipeTypeBulk) {
        if (p->EndpointAddress & 0x80) {
          dx->bulkInPipe = p->PipeHandle;
          dx->info.bulkInEp = p->EndpointAddress;
          dx->info.maxPktIn = p->MaximumPacketSize;
        } else {
          dx->bulkOutPipe = p->PipeHandle;
          dx->info.bulkOutEp = p->EndpointAddress;
          dx->info.maxPktOut = p->MaximumPacketSize;
        }
      }
    }
    if (!dx->bulkInPipe || !dx->bulkOutPipe)
      st = STATUS_DEVICE_CONFIGURATION_ERROR;
  }
  ExFreePool(urb);
  ExFreePool(cfgBuf);
  return st;
}

static void fuUnconfigureDevice(FuDevExt *dx) {
  if (!dx->configHandle)
    return;
  USHORT urbLen = (USHORT)sizeof(struct _URB_SELECT_CONFIGURATION);
  URB *urb = (URB *)ExAllocatePoolWithTag(NonPagedPool, urbLen, FU_TAG);
  if (urb) {
    fu_zero(urb, urbLen);
    urb->UrbSelectConfiguration.Hdr.Length = urbLen;
    urb->UrbSelectConfiguration.Hdr.Function = URB_FUNCTION_SELECT_CONFIGURATION;
    urb->UrbSelectConfiguration.ConfigurationDescriptor = NULL;
    fuSubmitUrb(dx, urb, 2000);
    ExFreePool(urb);
  }
  dx->configHandle = NULL;
  dx->bulkInPipe = NULL;
  dx->bulkOutPipe = NULL;
}

static NTSTATUS NTAPI fuSyncCompletion(PDEVICE_OBJECT dev, PIRP irp, void *ctx) {
  (void)dev;
  (void)irp;
  KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
  return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS fuForwardSync(FuDevExt *dx, PIRP irp) {
  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IoCopyCurrentIrpStackLocationToNext(irp);
  IoSetCompletionRoutine(irp, fuSyncCompletion, &ev, TRUE, TRUE, TRUE);
  NTSTATUS st = IoCallDriver(dx->lower, irp);
  if (st == STATUS_PENDING) {
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
    st = irp->IoStatus.Status;
  }
  return st;
}

static void fuMakeNames(LONG slot, WCHAR devName[32], WCHAR symName[32]) {
  static const WCHAR devPfx[] = L"\\Device\\FerricUSB";
  static const WCHAR symPfx[] = L"\\DosDevices\\FerricUSB";
  int i = 0;
  for (; devPfx[i]; i++)
    devName[i] = devPfx[i];
  devName[i++] = (WCHAR)('0' + slot);
  devName[i] = 0;
  i = 0;
  for (; symPfx[i]; i++)
    symName[i] = symPfx[i];
  symName[i++] = (WCHAR)('0' + slot);
  symName[i] = 0;
}

/* Locate FERRICUS.PDR's Ring-0 bridge via VMM Get_DDB (0x00010146).
 * Safe if FERRICUS.PDR is not installed (returns NULL). */
static FerricPdrBridge *fuFindPdrBridge(void) {
  static const char pdrName[8] = {'F', 'E', 'R', 'R', 'I', 'C', 'P', 'D'};
  u32 ddb = 0;
  __asm__ __volatile__(
      "xor %%eax, %%eax\n\t"
      "mov %1, %%edi\n\t"
      "int $0x20\n\t"
      ".long 0x00010146\n\t"
      "mov %%ecx, %0\n\t"
      : "=r"(ddb)
      : "r"(pdrName)
      : "eax", "ecx", "edi", "cc", "memory");
  if (!ddb)
    return NULL;
  /* DDB_Reference_Data at offset 0x2C points to FerricDrpBundle (56-byte DRP + Bridge). */
  u32 drpAddr = *(const u32 *)(ddb + 0x2C);
  if (!drpAddr)
    return NULL;
  FerricPdrBridge *b = (FerricPdrBridge *)(drpAddr + 56);
  if (b->magic != FERRIC_PDR_BRIDGE_MAGIC || b->version != FERRIC_PDR_BRIDGE_VER)
    return NULL;
  return b;
}

typedef struct {
  WORK_QUEUE_ITEM item;
  FuDevExt *dx;
  void *iop;
  u32 lba;
  u32 count;
  void *buf;
  u32 isWrite;
  u32 isSG;
} FuAsyncWork;

static int fuTransferFlat(FuDevExt *dx, u32 lba, u32 sectors, u8 *buf,
                          u32 isWrite, u8 *bounce) {
  while (sectors > 0) {
    if (dx->removed)
      return 0;
    u32 chunk = (sectors > FERRICUSB_MAX_SECTORS_PER_IO)
                    ? FERRICUSB_MAX_SECTORS_PER_IO
                    : sectors;
    u32 bytes = chunk * 512u;
    u8 cdb10[10], cs = 0;
    u32 got = 0;
    if (isWrite) {
      fu_copy(bounce, buf, bytes);
      scsi_build_write10(cdb10, lba, (u16)chunk);
      NTSTATUS st = fuBotCommand(dx, cdb10, 10, bounce, bytes, 0, &cs, &got);
      if (!NT_SUCCESS(st)) {
        fuRequestSense(dx);
        return 0;
      }
    } else {
      scsi_build_read10(cdb10, lba, (u16)chunk);
      NTSTATUS st = fuBotCommand(dx, cdb10, 10, bounce, bytes, 1, &cs, &got);
      if (!NT_SUCCESS(st) || got < bytes) {
        fuRequestSense(dx);
        return 0;
      }
      fu_copy(buf, bounce, bytes);
    }
    lba += chunk;
    buf += bytes;
    sectors -= chunk;
  }
  return 1;
}

static void NTAPI fuPdrWorkRoutine(void *ctx) {
  FuAsyncWork *w = (FuAsyncWork *)ctx;
  FuDevExt *dx = w->dx;
  u16 iorStatus = 0x14; /* IORS_MEDIA_ERROR */

  if (dx->removed || !dx->info.ready || dx->info.blockSize != 512u) {
    iorStatus = 0x18; /* IORS_NO_MEDIA */
  } else {
    u8 *bounce = (u8 *)ExAllocatePoolWithTag(
        NonPagedPool, FERRICUSB_MAX_SECTORS_PER_IO * 512u, FU_TAG);
    if (bounce) {
      KeWaitForSingleObject(&dx->ioLock, Executive, KernelMode, FALSE, NULL);
      int ok = 1;
      if (!w->isSG) {
        ok = fuTransferFlat(dx, w->lba, w->count, (u8 *)w->buf, w->isWrite,
                            bounce);
      } else {
        /* Win9x IOS logical SG list: { u32 sectors, u32 linearPtr } pairs, 0-terminated. */
        const Win9xLogicalSgd *sg = (const Win9xLogicalSgd *)w->buf;
        u32 curLba = w->lba;
        u32 rem = w->count;
        for (int idx = 0; idx < 64 && rem > 0 && sg[idx].sectors != 0; idx++) {
          u32 n = sg[idx].sectors;
          if (n > rem)
            n = rem;
          if (!fuTransferFlat(dx, curLba, n, (u8 *)sg[idx].linearPtr,
                              w->isWrite, bounce)) {
            ok = 0;
            break;
          }
          curLba += n;
          rem -= n;
        }
        if (rem != 0)
          ok = 0;
      }
      KeSetEvent(&dx->ioLock, IO_NO_INCREMENT, FALSE);
      ExFreePool(bounce);
      iorStatus = ok ? 0x00 : (dx->removed ? 0x18 : 0x14);
    }
  }

  if (dx->bridge && dx->bridge->completeIop)
    dx->bridge->completeIop(w->iop, iorStatus);
  ExFreePool(w);
  fuLeaveIo(dx);
}

/* Called by FERRICUS.PDR from IOS request context — NEVER blocks! */
static int fuPdrSubmitAsync(void *sysCtx, void *iop, u32 lba, u32 count,
                            void *buf, u32 isWrite, u32 isSG) {
  FuDevExt *dx = (FuDevExt *)sysCtx;
  if (!dx || !fuEnterIo(dx))
    return 0;
  FuAsyncWork *w =
      (FuAsyncWork *)ExAllocatePoolWithTag(NonPagedPool, sizeof(*w), FU_TAG);
  if (!w) {
    fuLeaveIo(dx);
    return 0;
  }
  fu_zero(w, sizeof(*w));
  w->dx = dx;
  w->iop = iop;
  w->lba = lba;
  w->count = count;
  w->buf = buf;
  w->isWrite = isWrite;
  w->isSG = isSG;
  ExInitializeWorkItem(&w->item, fuPdrWorkRoutine, w);
  ExQueueWorkItem(&w->item, DelayedWorkQueue);
  return 1;
}

static void fuDetachBridge(FuDevExt *dx) {
  if (dx->bridge && dx->bridge->onDetach)
    dx->bridge->onDetach((u32)dx->slot, dx);
}

static NTSTATUS NTAPI fuDispatchPnp(PDEVICE_OBJECT dev, PIRP irp) {
  FuDevExt *dx = (FuDevExt *)dev->DeviceExtension;
  PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
  UCHAR minor = sp->MinorFunction;

  if (minor == IRP_MN_START_DEVICE) {
    NTSTATUS st = fuForwardSync(dx, irp);
    if (NT_SUCCESS(st)) {
      st = fuConfigureDevice(dx);
      if (NT_SUCCESS(st)) {
        fuSleepMs(100);
        if (NT_SUCCESS(fuProbeDevice(dx)) && dx->info.ready) {
          dx->bridge = fuFindPdrBridge();
          if (dx->bridge && dx->bridge->onAttach)
            dx->bridge->onAttach((u32)dx->slot, dx, dx->info.totalBlocks,
                                 dx->info.blockSize, dx->info.vendor,
                                 dx->info.product, fuPdrSubmitAsync);
        }
      }
    }
    irp->IoStatus.Status = st;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
  }

  if (minor == IRP_MN_STOP_DEVICE) {
    fuDetachBridge(dx);
    fuUnconfigureDevice(dx);
    irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(dx->lower, irp);
  }

  if (minor == IRP_MN_QUERY_STOP_DEVICE || minor == IRP_MN_QUERY_REMOVE_DEVICE ||
      minor == IRP_MN_CANCEL_STOP_DEVICE || minor == IRP_MN_CANCEL_REMOVE_DEVICE) {
    irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(dx->lower, irp);
  }

  if (minor == IRP_MN_SURPRISE_REMOVAL) {
    dx->removed = 1;
    fuDetachBridge(dx);
    dx->configHandle = NULL;
    dx->bulkInPipe = NULL;
    dx->bulkOutPipe = NULL;
    irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(dx->lower, irp);
  }

  if (minor == IRP_MN_REMOVE_DEVICE) {
    int wasSurprise = (dx->removed != 0);
    dx->removed = 1;
    fuDetachBridge(dx);
    if (InterlockedDecrement(&dx->pendingIo) > 0)
      KeWaitForSingleObject(&dx->removeEvent, Executive, KernelMode, FALSE, NULL);
    if (!wasSurprise)
      fuUnconfigureDevice(dx);

    WCHAR devBuf[32], symBuf[32];
    UNICODE_STRING symStr;
    fuMakeNames(dx->slot, devBuf, symBuf);
    RtlInitUnicodeString(&symStr, symBuf);
    IoDeleteSymbolicLink(&symStr);

    irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(irp);
    NTSTATUS st = IoCallDriver(dx->lower, irp);

    IoDetachDevice(dx->lower);
    if (dx->slot >= 0 && dx->slot < FU_MAX_SLOTS)
      InterlockedExchange(&g_slotUsed[dx->slot], 0);
    IoDeleteDevice(dev);
    return st;
  }

  IoSkipCurrentIrpStackLocation(irp);
  return IoCallDriver(dx->lower, irp);
}

static NTSTATUS NTAPI fuDispatchPower(PDEVICE_OBJECT dev, PIRP irp) {
  FuDevExt *dx = (FuDevExt *)dev->DeviceExtension;
  PoStartNextPowerIrp(irp);
  IoSkipCurrentIrpStackLocation(irp);
  return PoCallDriver(dx->lower, irp);
}

static NTSTATUS NTAPI fuDispatchCreateClose(PDEVICE_OBJECT dev, PIRP irp) {
  FuDevExt *dx = (FuDevExt *)dev->DeviceExtension;
  NTSTATUS st = dx->removed ? STATUS_DELETE_PENDING : STATUS_SUCCESS;
  irp->IoStatus.Status = st;
  irp->IoStatus.Information = 0;
  IoCompleteRequest(irp, IO_NO_INCREMENT);
  return st;
}

static NTSTATUS NTAPI fuDispatchIoctl(PDEVICE_OBJECT dev, PIRP irp) {
  FuDevExt *dx = (FuDevExt *)dev->DeviceExtension;
  PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
  ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
  ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
  ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
  void *sysBuf = irp->AssociatedIrp.SystemBuffer;

  if (!fuEnterIo(dx)) {
    irp->IoStatus.Status = STATUS_DELETE_PENDING;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_DELETE_PENDING;
  }

  NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR infoBytes = 0;

  KeWaitForSingleObject(&dx->ioLock, Executive, KernelMode, FALSE, NULL);

  if (code == IOCTL_FERRICUSB_GET_INFO) {
    if (outLen < sizeof(FerricUsbInfo)) {
      st = STATUS_BUFFER_TOO_SMALL;
    } else {
      fu_copy(sysBuf, &dx->info, sizeof(FerricUsbInfo));
      infoBytes = sizeof(FerricUsbInfo);
      st = STATUS_SUCCESS;
    }
  } else if (code == IOCTL_FERRICUSB_PROBE) {
    if (outLen < sizeof(FerricUsbInfo)) {
      st = STATUS_BUFFER_TOO_SMALL;
    } else {
      st = fuProbeDevice(dx);
      fu_copy(sysBuf, &dx->info, sizeof(FerricUsbInfo));
      infoBytes = sizeof(FerricUsbInfo);
      /* Always return info struct even on probe error so user-mode sees sense/URB status */
      st = STATUS_SUCCESS;
    }
  } else if (code == IOCTL_FERRICUSB_RESET) {
    st = fuBulkOnlyReset(dx);
  } else if (code == IOCTL_FERRICUSB_READ_SECTORS) {
    if (inLen < sizeof(FerricUsbReadReq)) {
      st = STATUS_INVALID_PARAMETER;
    } else {
      FerricUsbReadReq req;
      fu_copy(&req, sysBuf, sizeof(req));
      u32 blkSz = dx->info.blockSize ? dx->info.blockSize : 512u;
      if (!dx->info.ready || req.count == 0 ||
          req.count > FERRICUSB_MAX_SECTORS_PER_IO || blkSz != 512u ||
          outLen < req.count * blkSz) {
        st = STATUS_INVALID_PARAMETER;
      } else {
        u8 *ioBuf = (u8 *)ExAllocatePoolWithTag(NonPagedPool, req.count * blkSz,
                                                FU_TAG);
        if (!ioBuf) {
          st = STATUS_INSUFFICIENT_RESOURCES;
        } else {
          u8 cdb10[10], cs = 0;
          u32 got = 0;
          scsi_build_read10(cdb10, req.lba, (u16)req.count);
          st = fuBotCommand(dx, cdb10, 10, ioBuf, req.count * blkSz, 1, &cs,
                            &got);
          if (NT_SUCCESS(st)) {
            fu_copy(sysBuf, ioBuf, got);
            infoBytes = got;
          } else {
            fuRequestSense(dx);
          }
          ExFreePool(ioBuf);
        }
      }
    }
  } else if (code == IOCTL_FERRICUSB_DIAG) {
    if (outLen < sizeof(FerricDiag)) {
      st = STATUS_BUFFER_TOO_SMALL;
    } else {
      FerricDiag diag;
      fu_zero(&diag, sizeof(diag));
      diag.sysBridgeAttached = dx->bridge ? 1u : 0u;
      FerricPdrBridge *pb = fuFindPdrBridge();
      if (pb) {
        diag.pdrFound = 1u;
        diag.pdrRegResult = pb->regResult;
        diag.pdrAepCount = pb->aepCount;
        diag.pdrInitCount = pb->initCount;
        diag.pdrInqCount = pb->inqCount;
        diag.pdrCfgCount = pb->cfgCount;
        diag.pdrReqCount = pb->reqCount;
        diag.pdrDcbAddr = pb->dcbAddr;
        diag.pdrAttached = pb->attached;
        if (pb->dcbAddr) {
          const u8 *dcb = (const u8 *)pb->dcbAddr;
          diag.pdrDcbDriveLttr = dcb[20]; /* drive_lttr_equiv */
          diag.pdrDcbVrp = *(const u32 *)(dcb + 24); /* vrp_ptr */
        }
      }
      /* Locate FERRICFS.VXD via VMM Get_DDB("FERRICFS") -> DDB_Reference_Data */
      static const char fsName[8] = {'F', 'E', 'R', 'R', 'I', 'C', 'F', 'S'};
      u32 fsDdb = 0;
      __asm__ __volatile__(
          "xor %%eax, %%eax\n\t"
          "mov %1, %%edi\n\t"
          "int $0x20\n\t"
          ".long 0x00010146\n\t"
          "mov %%ecx, %0\n\t"
          : "=r"(fsDdb)
          : "r"(fsName)
          : "eax", "ecx", "edi", "cc", "memory");
      if (fsDdb) {
        u32 ref = *(const u32 *)(fsDdb + 0x2C);
        if (ref) {
          const FerricFsDiag *fd = (const FerricFsDiag *)ref;
          if (fd->magic == FERRIC_FS_DIAG_MAGIC &&
              fd->version == FERRIC_FS_DIAG_VER) {
            diag.fsFound = 1u;
            diag.fs = *fd;
          }
        }
      }
      fu_copy(sysBuf, &diag, sizeof(diag));
      infoBytes = sizeof(diag);
      st = STATUS_SUCCESS;
    }
  }

  KeSetEvent(&dx->ioLock, IO_NO_INCREMENT, FALSE);
  fuLeaveIo(dx);

  irp->IoStatus.Status = st;
  irp->IoStatus.Information = infoBytes;
  IoCompleteRequest(irp, IO_NO_INCREMENT);
  return st;
}

static NTSTATUS NTAPI fuAddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo) {
  LONG slot = -1;
  for (LONG i = 0; i < FU_MAX_SLOTS; i++) {
    if (InterlockedExchange(&g_slotUsed[i], 1) == 0) {
      slot = i;
      break;
    }
  }
  if (slot < 0)
    return STATUS_INSUFFICIENT_RESOURCES;

  WCHAR devBuf[32], symBuf[32];
  UNICODE_STRING devStr, symStr;
  fuMakeNames(slot, devBuf, symBuf);
  RtlInitUnicodeString(&devStr, devBuf);
  RtlInitUnicodeString(&symStr, symBuf);

  PDEVICE_OBJECT fdo = NULL;
  NTSTATUS st = IoCreateDevice(drv, sizeof(FuDevExt), &devStr,
                               FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo);
  if (!NT_SUCCESS(st)) {
    InterlockedExchange(&g_slotUsed[slot], 0);
    return st;
  }

  FuDevExt *dx = (FuDevExt *)fdo->DeviceExtension;
  fu_zero(dx, sizeof(*dx));
  dx->self = fdo;
  dx->pdo = pdo;
  dx->slot = slot;
  dx->pendingIo = 1;
  KeInitializeEvent(&dx->removeEvent, NotificationEvent, FALSE);
  KeInitializeEvent(&dx->ioLock, SynchronizationEvent, TRUE);

  st = IoCreateSymbolicLink(&symStr, &devStr);
  if (!NT_SUCCESS(st)) {
    IoDeleteDevice(fdo);
    InterlockedExchange(&g_slotUsed[slot], 0);
    return st;
  }

  dx->lower = IoAttachDeviceToDeviceStack(fdo, pdo);
  if (!dx->lower) {
    IoDeleteSymbolicLink(&symStr);
    IoDeleteDevice(fdo);
    InterlockedExchange(&g_slotUsed[slot], 0);
    return STATUS_NO_SUCH_DEVICE;
  }

  fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
  fdo->Flags &= ~DO_DEVICE_INITIALIZING;
  return STATUS_SUCCESS;
}

static void NTAPI fuUnload(PDRIVER_OBJECT drv) { (void)drv; }

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING regPath) {
  (void)regPath;
  drv->DriverExtension->AddDevice = fuAddDevice;
  drv->DriverUnload = fuUnload;
  drv->MajorFunction[IRP_MJ_CREATE] = fuDispatchCreateClose;
  drv->MajorFunction[IRP_MJ_CLOSE] = fuDispatchCreateClose;
  drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = fuDispatchIoctl;
  drv->MajorFunction[IRP_MJ_PNP] = fuDispatchPnp;
  drv->MajorFunction[IRP_MJ_POWER] = fuDispatchPower;
  return STATUS_SUCCESS;
}
