/* AMMultiMediaStream unit tests: the creation export, interface layouts, the
 * exact call sequence of the game's movie class, frame timing, pixel
 * conversion and end-of-stream.
 *
 * No game files: a synthetic uncompressed-DIB AVI is built here and a fake
 * IDirectDraw7 supplies the sample surface. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "sab/gfx.h"
#include "sab/testsupport.h"
#include "tests/avi_builder.h"
#include "tests/fake_surface.h"

#define S_OK_ 0x00000000u
#define E_NOINTERFACE_ 0x80004002u
#define E_POINTER_ 0x80004003u
#define E_INVALIDARG_ 0x80070057u
#define MS_S_ENDOFSTREAM_ 0x00040003u
#define MS_E_NOTINIT_ 0x80040407u
#define MS_E_PURPOSEID_ 0x80040402u
#define HR_FILE_NOT_FOUND 0x80070002u

#define IAMMMS_INITIALIZE 12
#define IAMMMS_ADD_MEDIA_STREAM 15
#define IAMMMS_OPEN_FILE 16
#define IMMS_GET_MEDIA_STREAM 4
#define IMMS_ENUM_MEDIA_STREAMS 5
#define IMMS_GET_STATE 6
#define IMMS_SET_STATE 7
#define IMMS_GET_TIME 8
#define IMMS_GET_DURATION 9
#define IMMS_SEEK 10
#define IMMS_GET_INFORMATION 3

#define DDMEDIA_ALLOC_SAMPLE 6
#define DDMEDIA_GET_FORMAT 9
#define DDMEDIA_GET_TIME_PER_FRAME 14

#define SAMPLE_GET_SAMPLE_TIMES 4
#define SAMPLE_UPDATE 6
#define SAMPLE_GET_SURFACE 8

static const uint8_t IID_IAMMultiMediaStream_b[16] = {
    0x5C, 0x59, 0xBE, 0xBE, 0x6F, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t IID_IMultiMediaStream_b[16] = {
    0xBC, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t IID_IDirectDrawMediaStream_b[16] = {
    0xCE, 0x4F, 0x10, 0xF4, 0x70, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t IID_IDirectDrawStreamSample_b[16] = {
    0xCF, 0x4F, 0x10, 0xF4, 0x70, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t IID_IStreamSample_b[16] = {
    0xBE, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11,
    0x8F, 0xDE, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t MSPID_PrimaryVideo_b[16] = {
    0x6A, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11,
    0x8F, 0xDF, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};
static const uint8_t MSPID_PrimaryAudio_b[16] = {
    0x6B, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11,
    0x8F, 0xDF, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D};

static int g_pumps;

void sab_pump_events(void) { g_pumps++; }

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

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

static void make_dib(uint32_t color, uint8_t* out, uint32_t w, uint32_t h) {
  uint32_t stride = ((w * 24u + 31u) / 32u) * 4u;
  uint8_t b = (uint8_t)color, g = (uint8_t)(color >> 8),
          r = (uint8_t)(color >> 16);
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      uint8_t* p = out + (size_t)y * stride + (size_t)x * 3;
      p[0] = b;
      p[1] = g;
      p[2] = r;
    }
  }
}

static void check_vtable(uint32_t obj, int count) {
  uint32_t vt = sab_rd32(obj);
  SAB_CHECK(vt != 0);
  for (int i = 0; i < count; ++i) SAB_CHECK(sab_rd32(vt + 4 * (uint32_t)i) != 0);
}

int main(void) {
  sab_test_init();
  g_pumps = 0;

  /* ── Synthetic 3-frame 32x24 AVI at 100 fps, with a short PCM track. ── */
  const uint32_t W = 32, H = 24;
  avi_builder b;
  avi_builder_init(&b, W, H, 100);
  avi_builder_video_format(&b, 0, 24);
  avi_builder_audio_pcm(&b, 1, 8000, 16);
  uint8_t* frame = calloc(1, 4096);
  SAB_CHECK(frame != NULL);
  static const uint32_t colors[3] = {0xff0000, 0x00ff00, 0x0000ff};
  for (int i = 0; i < 3; ++i) {
    make_dib(colors[i], frame, W, H);
    SAB_CHECK(avi_builder_add_video(&b, frame, ((W * 24u + 31u) / 32u) * 4u * H));
  }
  uint8_t pcm[800];
  memset(pcm, 0x40, sizeof(pcm));
  SAB_CHECK(avi_builder_add_audio(&b, pcm, sizeof(pcm)));
  size_t avi_size = 0;
  uint8_t* avi_data = avi_builder_finish(&b, &avi_size);
  SAB_CHECK(avi_data != NULL);
  avi_builder_free(&b);
  free(frame);

  char dir[] = "/tmp/sabamstreamXXXXXX";
  SAB_CHECK(mkdtemp(dir) != NULL);
  char video_dir[512], avi_path[600];
  snprintf(video_dir, sizeof(video_dir), "%s/Video", dir);
  SAB_CHECK(mkdir(video_dir, 0755) == 0);
  snprintf(avi_path, sizeof(avi_path), "%s/clip.avi", video_dir);
  SAB_CHECK(write_file(avi_path, avi_data, avi_size));
  setenv("SAB_GAME_DIR", dir, 1);

  sab_register_video();

  /* ── Creation export ────────────────────────────────────────────────── */
  uint32_t create = sab_lookup_export("SAB_AMSTREAM",
                                      "CreateAMMultiMediaStream", 0);
  SAB_CHECK(create != 0);
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t iid_am = put_guid(IID_IAMMultiMediaStream_b);
  uint32_t iid_imm = put_guid(IID_IMultiMediaStream_b);
  uint32_t iid_unknown = put_guid(IID_IMultiMediaStream_b);
  sab_wr8(iid_unknown, 0xAA);

  SAB_CHECK(sab_test_call(create, 2, iid_unknown, out) == E_NOINTERFACE_);
  SAB_CHECK(sab_rd32(out) == 0);
  SAB_CHECK(sab_test_call(create, 2, 0, out) == E_POINTER_);
  SAB_CHECK(sab_test_call(create, 2, iid_am, 0) == E_POINTER_);

  SAB_CHECK(sab_test_call(create, 2, iid_am, out) == S_OK_);
  uint32_t stream = sab_rd32(out);
  SAB_CHECK(stream != 0);
  check_vtable(stream, 19);

  /* QI back to the base interfaces, then release those references. */
  uint32_t q = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, 0, 2, iid_imm, q) == S_OK_);
  SAB_CHECK(sab_rd32(q) == stream);
  vcall(stream, 2, 0);
  SAB_CHECK(vcall(stream, 0, 2, iid_unknown, q) == E_NOINTERFACE_);
  SAB_CHECK(sab_rd32(q) == 0);

  /* ── Info / state defaults ──────────────────────────────────────────── */
  uint32_t flags = sab_guest_alloc(4, 4), type = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IMMS_GET_INFORMATION, 2, flags, type) == S_OK_);
  SAB_CHECK(sab_rd32(flags) == 3);
  SAB_CHECK(sab_rd32(type) == 0);
  uint32_t state = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IMMS_GET_STATE, 1, state) == S_OK_);
  SAB_CHECK(sab_rd32(state) == 0);

  /* AddMediaStream before Initialize is rejected. */
  uint32_t ddraw = fake_ddraw_new();
  uint32_t purpose_v = put_guid(MSPID_PrimaryVideo_b);
  uint32_t purpose_a = put_guid(MSPID_PrimaryAudio_b);
  uint32_t vid_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IAMMMS_ADD_MEDIA_STREAM, 4, ddraw, purpose_v, 0,
                  vid_out) == MS_E_NOTINIT_);

  /* ── The game's sequence ────────────────────────────────────────────── */
  SAB_CHECK(vcall(stream, IAMMMS_INITIALIZE, 3, 0, 0, 0) == S_OK_);
  SAB_CHECK(vcall(stream, IAMMMS_INITIALIZE, 3, 9, 0, 0) == 0x80040409u);

  /* Unknown purpose. */
  uint32_t bogus = put_guid(IID_IMultiMediaStream_b);
  SAB_CHECK(vcall(stream, IAMMMS_ADD_MEDIA_STREAM, 4, 0, bogus, 0, 0) ==
            MS_E_PURPOSEID_);

  SAB_CHECK(vcall(stream, IAMMMS_ADD_MEDIA_STREAM, 4, ddraw, purpose_v, 0,
                  vid_out) == S_OK_);
  uint32_t video = sab_rd32(vid_out);
  SAB_CHECK(video != 0);
  check_vtable(video, 15);
  uint32_t ddraw_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, 11, 1, ddraw_out) == S_OK_);
  SAB_CHECK(sab_rd32(ddraw_out) == ddraw);
  SAB_CHECK(vcall(stream, IAMMMS_ADD_MEDIA_STREAM, 4, 0, purpose_a, 1, 0) ==
            S_OK_);

  /* Duplicate video purpose. */
  SAB_CHECK(vcall(stream, IAMMMS_ADD_MEDIA_STREAM, 4, ddraw, purpose_v, 0, 0) ==
            0x80040408u);

  /* Missing file first. */
  uint32_t wide_missing = put_wide("D:\\SecretAgent\\Video\\missing.avi");
  SAB_CHECK(vcall(stream, IAMMMS_OPEN_FILE, 2, wide_missing, 0) ==
            HR_FILE_NOT_FOUND);

  /* Case-insensitive wide path with a drive and install prefix. */
  uint32_t wide_name = put_wide("d:\\secretagent\\video\\CLIP.AVI");
  SAB_CHECK(vcall(stream, IAMMMS_OPEN_FILE, 2, wide_name, 0) == S_OK_);

  /* A stem without an extension falls back to <name>.avi in Video/. */
  uint32_t wide_noext = put_wide("d:\\secretagent\\video\\CLIP");
  SAB_CHECK(vcall(stream, IAMMMS_OPEN_FILE, 2, wide_noext, 0) == S_OK_);
  uint32_t wide_bare = put_wide("clip");
  SAB_CHECK(vcall(stream, IAMMMS_OPEN_FILE, 2, wide_bare, 0) == S_OK_);

  /* GetMediaStream returns the same video stream object. */
  uint32_t got = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IMMS_GET_MEDIA_STREAM, 2, purpose_v, got) == S_OK_);
  SAB_CHECK(sab_rd32(got) == video);
  vcall(sab_rd32(got), 2, 0);
  uint32_t got_audio = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IMMS_GET_MEDIA_STREAM, 2, purpose_a, got_audio) ==
            S_OK_);
  vcall(sab_rd32(got_audio), 2, 0);

  /* Enumeration. */
  uint32_t enum_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(stream, IMMS_ENUM_MEDIA_STREAMS, 2, 0, enum_out) == S_OK_);
  SAB_CHECK(sab_rd32(enum_out) == video);
  vcall(sab_rd32(enum_out), 2, 0);
  SAB_CHECK(vcall(stream, IMMS_ENUM_MEDIA_STREAMS, 2, 2, enum_out) == 1);
  SAB_CHECK(sab_rd32(enum_out) == 0);

  /* QI to IDirectDrawMediaStream. */
  uint32_t iid_ddms = put_guid(IID_IDirectDrawMediaStream_b);
  SAB_CHECK(vcall(video, 0, 2, iid_ddms, got) == S_OK_);
  SAB_CHECK(sab_rd32(got) == video);
  vcall(video, 2, 0);

  /* GetFormat describes the stream before any SetFormat. */
  uint32_t desc_cur = sab_guest_alloc(108, 4);
  uint32_t desc_des = sab_guest_alloc(108, 4);
  uint32_t fmt_flags = sab_guest_alloc(4, 4);
  uint32_t palette = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, DDMEDIA_GET_FORMAT, 4, desc_cur, palette, desc_des,
                  fmt_flags) == S_OK_);
  SAB_CHECK(sab_rd32(desc_cur) == 108);
  SAB_CHECK(sab_rd32(desc_cur + 8) == H && sab_rd32(desc_cur + 12) == W);
  SAB_CHECK(sab_rd32(desc_cur + 84) == 16); /* RGB565 */
  SAB_CHECK(sab_rd32(palette) == 0);

  uint32_t tpf_va = sab_guest_alloc(8, 8);
  SAB_CHECK(vcall(video, DDMEDIA_GET_TIME_PER_FRAME, 1, tpf_va) == S_OK_);
  SAB_CHECK(sab_rd32(tpf_va) == 100000); /* 100 ns units: 10 ms */
  SAB_CHECK(sab_rd32(tpf_va + 4) == 0);

  /* ── Sample and surface ─────────────────────────────────────────────── */
  fake_surface_init(W, H, SAB_FMT_RGB565);
  uint32_t sample_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, DDMEDIA_ALLOC_SAMPLE, 2, 0, sample_out) == S_OK_);
  uint32_t sample = sab_rd32(sample_out);
  SAB_CHECK(sample != 0);
  check_vtable(sample, 10);
  SAB_CHECK(g_fake_create_calls == 1);
  SAB_CHECK(g_fake_desc_size == 124);
  SAB_CHECK(g_fake_desc_width == W && g_fake_desc_height == H);
  SAB_CHECK(g_fake_desc_bitcount == 16);
  SAB_CHECK((g_fake_desc_flags & 0x1007u) == 0x1007u);

  uint32_t iid_sample = put_guid(IID_IDirectDrawStreamSample_b);
  uint32_t iid_base_sample = put_guid(IID_IStreamSample_b);
  SAB_CHECK(vcall(sample, 0, 2, iid_sample, q) == S_OK_);
  SAB_CHECK(sab_rd32(q) == sample);
  vcall(sample, 2, 0);
  SAB_CHECK(vcall(sample, 0, 2, iid_base_sample, q) == S_OK_);
  vcall(sab_rd32(q), 2, 0);

  uint32_t surface_out = sab_guest_alloc(4, 4);
  uint32_t rect_out = sab_guest_alloc(16, 4);
  SAB_CHECK(vcall(sample, SAMPLE_GET_SURFACE, 2, surface_out, rect_out) == S_OK_);
  SAB_CHECK(sab_rd32(surface_out) == FAKE_SURFACE_VA);
  SAB_CHECK(g_fake_surface_lookups == 0);

  /* ── Playback ───────────────────────────────────────────────────────── */
  uint32_t time_out = sab_guest_alloc(8, 8);
  SAB_CHECK(vcall(stream, IMMS_GET_STATE, 1, state) == S_OK_);
  SAB_CHECK(sab_rd32(state) == 0);
  SAB_CHECK(vcall(stream, IMMS_SET_STATE, 1, 1) == S_OK_);

  static const uint16_t expected[3] = {0xF800, 0x07E0, 0x001F};
  uint64_t t0 = now_ns();
  for (int f = 0; f < 3; ++f) {
    if (f == 1) g_pumps = 0;
    uint64_t before = now_ns();
    SAB_CHECK(vcall(sample, SAMPLE_UPDATE, 4, 0, 0, 0, 0) == S_OK_);
    uint64_t elapsed = now_ns() - before;
    if (f == 1) {
      /* Frame 1 is due 10 ms after RUN started. */
      SAB_CHECK(elapsed >= 5000000ull);
      SAB_CHECK((now_ns() - t0) >= 9000000ull);
      SAB_CHECK(g_pumps > 0);
    }
    const uint8_t* px = g_fake_surface.pixels;
    uint16_t pixel;
    memcpy(&pixel, px, 2);
    SAB_CHECK(pixel == expected[f]);
    SAB_CHECK(g_fake_surface.sync == SAB_SYNC_CPU_NEWER);
  }
  SAB_CHECK(vcall(sample, SAMPLE_UPDATE, 4, 0, 0, 0, 0) == MS_S_ENDOFSTREAM_);

  /* Sample times of the last frame (frame 2): [20 ms, 30 ms). */
  uint32_t st = sab_guest_alloc(8, 8), et = sab_guest_alloc(8, 8),
           ct = sab_guest_alloc(8, 8);
  SAB_CHECK(vcall(sample, SAMPLE_GET_SAMPLE_TIMES, 3, st, et, ct) == S_OK_);
  SAB_CHECK(sab_rd32(st) == 200000 && sab_rd32(et) == 300000);

  SAB_CHECK(vcall(stream, IMMS_GET_DURATION, 1, time_out) == S_OK_);
  SAB_CHECK(sab_rd32(time_out) == 300000 && sab_rd32(time_out + 4) == 0);
  SAB_CHECK(vcall(stream, IMMS_GET_TIME, 1, time_out) == S_OK_);
  SAB_CHECK(sab_rd32(time_out) >= 200000);

  SAB_CHECK(vcall(stream, IMMS_SET_STATE, 1, 0) == S_OK_);
  SAB_CHECK(vcall(stream, IMMS_GET_STATE, 1, state) == S_OK_);
  SAB_CHECK(sab_rd32(state) == 0);

  /* Seek back to frame 1 (10 ms) and update without waiting again. */
  SAB_CHECK(vcall(stream, IMMS_SET_STATE, 1, 1) == S_OK_);
  SAB_CHECK(vcall(stream, IMMS_SEEK, 2, 100000, 0) == S_OK_);
  SAB_CHECK(vcall(sample, SAMPLE_UPDATE, 4, 0, 0, 0, 0) == S_OK_);
  uint16_t pixel;
  memcpy(&pixel, g_fake_surface.pixels, 2);
  SAB_CHECK(pixel == 0x07E0);

  /* CreateSample with the caller's own surface and rect. */
  uint32_t own_rect = sab_guest_alloc(16, 4);
  sab_wr32(own_rect, 0);
  sab_wr32(own_rect + 4, 0);
  sab_wr32(own_rect + 8, 8);
  sab_wr32(own_rect + 12, 8);
  uint32_t sample2_out = sab_guest_alloc(4, 4);
  SAB_CHECK(vcall(video, 13, 4, FAKE_SURFACE_VA, own_rect, 0, sample2_out) ==
            S_OK_);
  uint32_t sample2 = sab_rd32(sample2_out);
  SAB_CHECK(sample2 != 0);
  memset(g_fake_surface.pixels, 0,
         (size_t)g_fake_surface.pitch * g_fake_surface.height);
  SAB_CHECK(vcall(stream, IMMS_SET_STATE, 1, 0) == S_OK_);
  SAB_CHECK(vcall(stream, IMMS_SET_STATE, 1, 1) == S_OK_);
  SAB_CHECK(vcall(stream, IMMS_SEEK, 2, 0, 0) == S_OK_);
  SAB_CHECK(vcall(sample2, SAMPLE_UPDATE, 4, 0, 0, 0, 0) == S_OK_);
  /* Only the top-left 8x8 was written; the rest of the surface stays zero. */
  memcpy(&pixel, g_fake_surface.pixels, 2);
  SAB_CHECK(pixel == 0xF800);
  memcpy(&pixel, g_fake_surface.pixels + 2 * 8, 2);
  SAB_CHECK(pixel == 0);

  /* Release everything; no leaks or crashes. */
  vcall(sample2, 2, 0);
  vcall(sample, 2, 0);
  vcall(video, 2, 0);
  vcall(stream, 2, 0);

  fake_surface_free();
  unlink(avi_path);
  rmdir(video_dir);
  rmdir(dir);
  free(avi_data);
  puts("amstream tests passed");
  return 0;
}
