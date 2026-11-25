/* Opens the player's own Video/INTRO.avi through the DirectShow
 * AMMultiMediaStream path and checks that Cinepak frames land in an RGB565
 * surface.  Skips (exit 77) without SAB_GAME_DIR. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "avi.h"
#include "cinepak.h"
#include "sab/gfx.h"
#include "sab/testsupport.h"
#include "tests/fake_surface.h"

static const uint8_t IID_IAMMultiMediaStream_b[16] = {
    0x5C, 0x59, 0xBE, 0xBE, 0x6F, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t MSPID_PrimaryVideo_b[16] = {
    0x6A, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11,
    0x8F, 0xDF, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t MSPID_PrimaryAudio_b[16] = {
    0x6B, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11,
    0x8F, 0xDF, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};

static uint32_t put_guid(const uint8_t bytes[16]) {
  uint32_t va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(va), bytes, 16);
  return va;
}

static uint32_t put_wide(const char* ascii) {
  size_t n = strlen(ascii);
  uint32_t va = sab_guest_alloc((uint32_t)((n + 1) * 2), 2);
  for (size_t i = 0; i <= n; ++i) sab_wr16(va + (uint32_t)i * 2, (uint8_t)ascii[i]);
  return va;
}

static uint32_t vcall(uint32_t obj, int method, int nargs, ...) {
  va_list ap;
  va_start(ap, nargs);
  uint32_t args[16];
  for (int i = 0; i < nargs && i < 16; ++i) args[i] = va_arg(ap, uint32_t);
  va_end(ap);
  uint32_t call_args[17];
  call_args[0] = obj;
  for (int i = 0; i < nargs; ++i) call_args[i + 1] = args[i];
  uint32_t fn = sab_rd32(sab_rd32(obj) + 4 * (uint32_t)method);
  return sab_call_guest(fn, nargs + 1, call_args);
}

static uint16_t rgb565(const uint8_t* p) {
  return (uint16_t)(((uint32_t)(p[0] >> 3) << 11) |
                    ((uint32_t)(p[1] >> 2) << 5) | (uint32_t)(p[2] >> 3));
}

int main(void) {
  const char* dir = getenv("SAB_GAME_DIR");
  if (!dir || !*dir) {
    fprintf(stderr, "SAB_GAME_DIR not set, skipping real amstream test\n");
    return 77;
  }
  char path[1024];
  snprintf(path, sizeof(path), "%s/Video/INTRO.avi", dir);
  if (access(path, R_OK) != 0) {
    fprintf(stderr, "no %s, skipping real amstream test\n", path);
    return 77;
  }

  /* Reference decode of frame 0 with the module's direct API. */
  avi_file avi;
  if (!avi_open(&avi, path)) sab_fatal("cannot open %s", path);
  SAB_CHECK(avi.video.present && avi.video.compression == 0x64697663u);
  cinepak_decoder* dec = cinepak_create(avi.video.width, avi.video.height);
  SAB_CHECK(dec != NULL);
  uint32_t size = 0;
  const uint8_t* data = avi_frame_data(&avi, 0, &size);
  SAB_CHECK(data && size);
  SAB_CHECK(cinepak_decode_frame(dec, data, size));
  const uint8_t* rgba = cinepak_rgba(dec);
  SAB_CHECK(rgba != NULL);

  sab_test_init();
  sab_register_video();

  uint32_t iid_am = put_guid(IID_IAMMultiMediaStream_b);
  uint32_t create = sab_lookup_export("SAB_AMSTREAM",
                                      "CreateAMMultiMediaStream", 0);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create, 2, iid_am, out) == 0);
  uint32_t stream = sab_rd32(out);
  SAB_CHECK(stream != 0);

  uint32_t ddraw = fake_ddraw_new();
  fake_surface_init(avi.video.width, avi.video.height, SAB_FMT_RGB565);

  SAB_CHECK(vcall(stream, 12, 3, 0, 0, 0) == 0);
  uint32_t purpose_v = put_guid(MSPID_PrimaryVideo_b);
  uint32_t purpose_a = put_guid(MSPID_PrimaryAudio_b);
  uint32_t video_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, 15, 4, ddraw, purpose_v, 0, video_out) == 0);
  uint32_t video = sab_rd32(video_out);
  SAB_CHECK(video != 0);
  SAB_CHECK(vcall(stream, 15, 4, 0, purpose_a, 1, 0) == 0);

  /* The path the game builds: install directory plus Video\INTRO.AVI. */
  uint32_t wide = put_wide("D:\\SecretAgent\\Video\\INTRO.AVI");
  SAB_CHECK(vcall(stream, 16, 2, wide, 0) == 0);

  uint32_t got = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, 4, 2, purpose_v, got) == 0);
  SAB_CHECK(sab_rd32(got) == video);
  vcall(video, 2, 0);

  uint32_t sample_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, 6, 2, 0, sample_out) == 0);
  uint32_t sample = sab_rd32(sample_out);
  SAB_CHECK(sample != 0);
  SAB_CHECK(vcall(stream, 7, 1, 1) == 0);

  SAB_CHECK(vcall(sample, 6, 4, 0, 0, 0, 0) == 0);

  /* Every pixel must match the reference Cinepak decode converted to 565. */
  for (uint32_t y = 0; y < avi.video.height; ++y) {
    for (uint32_t x = 0; x < avi.video.width; ++x) {
      uint16_t want = rgb565(rgba + ((size_t)y * avi.video.width + x) * 4);
      uint16_t gotpx;
      memcpy(&gotpx, g_fake_surface.pixels +
                         (size_t)y * g_fake_surface.pitch + (size_t)x * 2,
             2);
      if (gotpx != want)
        sab_fatal("INTRO frame 0 pixel (%u,%u): want %04x got %04x", x, y,
                  want, gotpx);
    }
  }
  SAB_CHECK(g_fake_surface.sync == SAB_SYNC_CPU_NEWER);

  /* Advance a few frames; consecutive Cinepak frames differ. */
  uint16_t first, later = 0;
  memcpy(&first, g_fake_surface.pixels, 2);
  for (int i = 0; i < 9; ++i)
    SAB_CHECK(vcall(sample, 6, 4, 0, 0, 0, 0) == 0);
  memcpy(&later, g_fake_surface.pixels, 2);
  SAB_CHECK(first != later);

  uint32_t dur = sab_guest_alloc(8, 8);
  SAB_CHECK(vcall(stream, 9, 1, dur) == 0);
  SAB_CHECK(sab_rd32(dur) != 0 || sab_rd32(dur + 4) != 0);

  SAB_CHECK(vcall(stream, 7, 1, 0) == 0);
  vcall(sample, 2, 0);
  vcall(video, 2, 0);
  vcall(stream, 2, 0);

  cinepak_destroy(dec);
  avi_close(&avi);
  fake_surface_free();
  puts("real amstream test passed");
  return 0;
}
