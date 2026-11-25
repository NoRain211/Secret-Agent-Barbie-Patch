/* End-to-end routing: ole32!CoCreateInstance(CLSID_AMMultiMediaStream) goes
 * through the export registry to SAB_AMSTREAM!CreateAMMultiMediaStream. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sab/testsupport.h"

static uint32_t put_guid(const uint8_t bytes[16]) {
  uint32_t va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(va), bytes, 16);
  return va;
}

int main(void) {
  sab_test_init();
  sab_register_kernel32();
  sab_register_video();

  static const uint8_t clsid_bytes[16] = {
      0xE5, 0x7C, 0xC4, 0x49, 0xA4, 0x9B, 0xD0, 0x11,
      0x82, 0x12, 0x00, 0xC0, 0x4F, 0xC3, 0x2C, 0x45};
  static const uint8_t iid_am_bytes[16] = {
      0x5C, 0x59, 0xBE, 0xBE, 0x6F, 0x9A, 0xD0, 0x11,
      0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
  static const uint8_t iid_imm_bytes[16] = {
      0xBC, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11,
      0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};

  uint32_t clsid = put_guid(clsid_bytes);
  uint32_t iid_am = put_guid(iid_am_bytes);
  uint32_t iid_imm = put_guid(iid_imm_bytes);
  uint32_t ppv = sab_guest_alloc(4, 4);

  uint32_t create = sab_lookup_export("OLE32.DLL", "CoCreateInstance", 0);
  SAB_CHECK(create != 0);

  SAB_CHECK(sab_test_call(create, 5, clsid, 0, 1, iid_am, ppv) == 0);
  uint32_t stream = sab_rd32(ppv);
  SAB_CHECK(stream != 0);

  /* The returned object really is an IMultiMediaStream. */
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t vt = sab_rd32(stream);
  uint32_t qi = sab_rd32(vt);
  SAB_CHECK(sab_call_guest(qi, 3, (uint32_t[]){stream, iid_imm, out}) == 0);
  SAB_CHECK(sab_rd32(out) == stream);
  uint32_t release = sab_rd32(vt + 8);
  sab_call_guest(release, 1, &stream);
  sab_call_guest(release, 1, &stream);

  /* Requesting an interface the class does not expose fails cleanly. */
  uint32_t bogus = put_guid((const uint8_t[16]){0x11, 0x22, 0x33, 0x44});
  SAB_CHECK(sab_test_call(create, 5, clsid, 0, 1, bogus, ppv) ==
            0x80004002u);
  SAB_CHECK(sab_rd32(ppv) == 0);

  puts("amstream ole32 routing test passed");
  return 0;
}
