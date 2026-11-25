/* AMMultiMediaStream with the real DirectDraw module: the sample surface is
 * created through the game's IDirectDraw7 and receives converted RGB565
 * pixels, then ddraw can blit it. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sab/gfx.h"
#include "sab/testsupport.h"
#include "tests/avi_builder.h"

static const uint8_t IID_IAMMultiMediaStream_b[16] = {
    0x5C, 0x59, 0xBE, 0xBE, 0x6F, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t IID_IDirectDraw7_b[16] = {
    0xC0, 0x5E, 0xE6, 0x15, 0x9C, 0x3B, 0xD2, 0x11,
    0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B};
static const uint8_t MSPID_PrimaryVideo_b[16] = {
    0x6A, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11,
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

static bool write_file(const char* path, const uint8_t* data, size_t size) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fwrite(data, 1, size, f) == size;
  fclose(f);
  return ok;
}

int main(void) {
  sab_test_init();
  sab_register_ddraw();
  sab_register_video();

  const uint32_t W = 16, H = 16;
  avi_builder b;
  avi_builder_init(&b, W, H, 100);
  avi_builder_video_format(&b, 0, 24);
  uint32_t stride = ((W * 24u + 31u) / 32u) * 4u;
  uint8_t* frame = calloc(1, (size_t)stride * H);
  SAB_CHECK(frame != NULL);
  static const uint32_t colors[2] = {0x00ff00, 0xff0000}; /* green, red */
  for (int i = 0; i < 2; ++i) {
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) {
        uint8_t* p = frame + (size_t)y * stride + (size_t)x * 3;
        p[0] = (uint8_t)colors[i];
        p[1] = (uint8_t)(colors[i] >> 8);
        p[2] = (uint8_t)(colors[i] >> 16);
      }
    }
    SAB_CHECK(avi_builder_add_video(&b, frame, stride * H));
  }
  free(frame);
  size_t avi_size = 0;
  uint8_t* avi_data = avi_builder_finish(&b, &avi_size);
  SAB_CHECK(avi_data != NULL);
  avi_builder_free(&b);

  char dir[] = "/tmp/sabamddXXXXXX";
  SAB_CHECK(mkdtemp(dir) != NULL);
  char video_dir[512], avi_path[600];
  snprintf(video_dir, sizeof(video_dir), "%s/Video", dir);
  SAB_CHECK(mkdir(video_dir, 0755) == 0);
  snprintf(avi_path, sizeof(avi_path), "%s/movie.avi", video_dir);
  SAB_CHECK(write_file(avi_path, avi_data, avi_size));
  setenv("SAB_GAME_DIR", dir, 1);

  /* A real IDirectDraw7. */
  uint32_t create_dd = sab_lookup_export("DDRAW.DLL", "DirectDrawCreateEx", 0);
  SAB_CHECK(create_dd != 0);
  uint32_t iid7 = put_guid(IID_IDirectDraw7_b);
  uint32_t dd_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create_dd, 4, 0, dd_out, iid7, 0) == 0);
  uint32_t ddraw = sab_rd32(dd_out);
  SAB_CHECK(ddraw != 0);

  uint32_t create = sab_lookup_export("SAB_AMSTREAM",
                                      "CreateAMMultiMediaStream", 0);
  uint32_t iid_am = put_guid(IID_IAMMultiMediaStream_b);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create, 2, iid_am, out) == 0);
  uint32_t stream = sab_rd32(out);
  SAB_CHECK(stream != 0);

  SAB_CHECK(vcall(stream, 12, 3, 0, 0, 0) == 0);
  uint32_t purpose_v = put_guid(MSPID_PrimaryVideo_b);
  uint32_t video_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, 15, 4, ddraw, purpose_v, 0, video_out) == 0);
  uint32_t video = sab_rd32(video_out);
  SAB_CHECK(video != 0);

  uint32_t wide = put_wide("Video\\movie.avi");
  SAB_CHECK(vcall(stream, 16, 2, wide, 0) == 0);

  uint32_t sample_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, 6, 2, 0, sample_out) == 0);
  uint32_t sample = sab_rd32(sample_out);
  SAB_CHECK(sample != 0);

  uint32_t surface_out = sab_guest_alloc(4, 4);
  uint32_t rect_out = sab_guest_alloc(16, 4);
  SAB_CHECK(vcall(sample, 8, 2, surface_out, rect_out) == 0);
  uint32_t surface_va = sab_rd32(surface_out);
  SAB_CHECK(surface_va != 0);
  struct sab_surface* surf = sab_surface_from_guest(surface_va);
  SAB_CHECK(surf != NULL);
  SAB_CHECK(surf->width == W && surf->height == H);
  SAB_CHECK(surf->format == SAB_FMT_RGB565);
  SAB_CHECK(surf->pixels != NULL && surf->pitch >= W * 2);

  SAB_CHECK(vcall(stream, 7, 1, 1) == 0);
  SAB_CHECK(vcall(sample, 6, 4, 0, 0, 0, 0) == 0);
  uint16_t px;
  memcpy(&px, surf->pixels, 2);
  SAB_CHECK(px == 0x07E0); /* green */
  SAB_CHECK(surf->sync == SAB_SYNC_CPU_NEWER);

  SAB_CHECK(vcall(sample, 6, 4, 0, 0, 0, 0) == 0);
  memcpy(&px, surf->pixels, 2);
  SAB_CHECK(px == 0xF800); /* red */
  SAB_CHECK(vcall(sample, 6, 4, 0, 0, 0, 0) == 0x00040003u);

  /* CreateSample on the same real ddraw surface. */
  uint32_t sample2_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, 13, 4, surface_va, 0, 0, sample2_out) == 0);
  uint32_t sample2 = sab_rd32(sample2_out);
  SAB_CHECK(sample2 != 0 && sample2 != sample);
  SAB_CHECK(vcall(stream, 7, 1, 1) == 0);
  SAB_CHECK(vcall(stream, 10, 2, 0, 0) == 0); /* Seek(0) */
  SAB_CHECK(vcall(sample2, 6, 4, 0, 0, 0, 0) == 0);
  memcpy(&px, surf->pixels, 2);
  SAB_CHECK(px == 0x07E0); /* green again */
  SAB_CHECK(vcall(stream, 7, 1, 0) == 0);

  vcall(sample2, 2, 0);
  vcall(sample, 2, 0);
  vcall(video, 2, 0);
  vcall(stream, 2, 0);
  vcall(ddraw, 2, 0);

  unlink(avi_path);
  rmdir(video_dir);
  rmdir(dir);
  free(avi_data);
  puts("amstream ddraw tests passed");
  return 0;
}
