/* Host ASan/UBSan unit tests for ferricusb_proto.h (BOT 1.0, SCSI, USB config parser). */
#include "ferricusb_proto.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  /* 1. USB Config Descriptor parsing (standard flash drive: 9 + 9 + 7 + 7 = 32 bytes) */
  u8 cfg[32] = {
      /* Config descriptor (9 bytes) */
      9, 2, 32, 0, 1, 1, 0, 0x80, 50,
      /* Interface descriptor (9 bytes): Class 08, SubClass 06, Proto 50 */
      9, 4, 0, 0, 2, 0x08, 0x06, 0x50, 0,
      /* Bulk-In EP 0x81, MaxPkt 512 (USB 2.0) */
      7, 5, 0x81, 0x02, 0x00, 0x02, 0,
      /* Bulk-Out EP 0x02, MaxPkt 512 */
      7, 5, 0x02, 0x02, 0x00, 0x02, 0};
  FerricUsbConfigParse p;
  assert(ferricusb_parse_config(cfg, sizeof(cfg), &p) == 1);
  assert(p.found == 1 && p.configValue == 1 && p.ifaceNum == 0 &&
         p.subClass == 0x06 && p.protocol == 0x50);
  assert(p.bulkInEp == 0x81 && p.maxPktIn == 512);
  assert(p.bulkOutEp == 0x02 && p.maxPktOut == 512);

  /* Truncated config descriptor must fail safely */
  assert(ferricusb_parse_config(cfg, 20, &p) == 0);
  /* Wrong class (HID 0x03) must fail */
  cfg[9 + 5] = 0x03;
  assert(ferricusb_parse_config(cfg, sizeof(cfg), &p) == 0);

  /* 2. BOT CBW & CSW framing */
  u8 cdb10[10];
  scsi_build_read10(cdb10, 0x00001234u, 8);
  assert(cdb10[0] == 0x28 && cdb10[4] == 0x12 && cdb10[5] == 0x34 &&
         cdb10[7] == 0x00 && cdb10[8] == 0x08);
  BotCbw cbw;
  bot_build_cbw(&cbw, 42, 4096, 1, 0, cdb10, 10);
  assert(cbw.dCBWSignature == 0x43425355u);
  assert(cbw.dCBWTag == 42 && cbw.dCBWDataTransferLength == 4096);
  assert(cbw.bmCBWFlags == 0x80 && cbw.bCBWCBLength == 10);

  BotCsw csw;
  fu_zero(&csw, sizeof(csw));
  csw.dCSWSignature = 0x53425355u;
  csw.dCSWTag = 42;
  csw.bCSWStatus = 0;
  assert(bot_validate_csw(&csw, 42) == 0);
  assert(bot_validate_csw(&csw, 43) == -2); /* tag mismatch */
  csw.bCSWStatus = 2;
  assert(bot_validate_csw(&csw, 42) == 2);  /* phase error */
  csw.dCSWSignature = 0xDEADBEEFu;
  assert(bot_validate_csw(&csw, 42) == -1); /* bad signature */

  /* 3. SCSI INQUIRY & READ CAPACITY(10) parsing */
  u8 inq[36];
  memset(inq, ' ', sizeof(inq));
  memcpy(inq + 8, "SanDisk ", 8);
  memcpy(inq + 16, "Cruzer Blade    ", 16);
  memcpy(inq + 32, "1.00", 4);
  char ven[9], prod[17], rev[5];
  assert(scsi_parse_inquiry(inq, sizeof(inq), ven, prod, rev) == 1);
  assert(!strcmp(ven, "SanDisk") && !strcmp(prod, "Cruzer Blade") &&
         !strcmp(rev, "1.00"));

  u8 cap[8] = {0x00, 0x3B, 0xFF, 0xFF, 0x00, 0x00, 0x02, 0x00}; /* 2GB */
  u32 blks = 0, bsz = 0;
  assert(scsi_parse_read_cap10(cap, sizeof(cap), &blks, &bsz) == 1);
  assert(blks == 0x003C0000u && bsz == 512u);

  printf("ALL FERRICUSB BOT/SCSI/CONFIG TESTS PASS\n");
  return 0;
}
