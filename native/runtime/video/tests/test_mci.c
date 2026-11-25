#include "sab/testsupport.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mci_defs.h"
#include "sab_video_notify.h"
#include "tests/avi_builder.h"

static int g_present_calls;
static int g_pump_calls;
static uint32_t g_last_w, g_last_h, g_last_pitch;
static uint8_t g_last_pixel[4];

/* Strong overrides for the weak defaults in sab_video. */
void sab_gfx_present_rgba(const void* pixels, uint32_t width, uint32_t height,
                          uint32_t pitch) {
  g_present_calls++;
  g_last_w = width;
  g_last_h = height;
  g_last_pitch = pitch;
  if (pixels && width && height) memcpy(g_last_pixel, pixels, 4);
}

void sab_pump_events(void) { g_pump_calls++; }

static void sleep_ms(int ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

static uint8_t* make_dib_frame(uint32_t color, uint8_t* out, size_t* size) {
  /* 4x4, 24bpp, bottom-up BGR, 12-byte stride. */
  uint8_t b = (uint8_t)color;
  uint8_t g = (uint8_t)(color >> 8);
  uint8_t r = (uint8_t)(color >> 16);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      uint8_t* p = out + (size_t)y * 12 + (size_t)x * 3;
      p[0] = b;
      p[1] = g;
      p[2] = r;
    }
  }
  *size = 48;
  return out;
}

static bool write_file(const char* path, const uint8_t* data, size_t size) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fwrite(data, 1, size, f) == size;
  fclose(f);
  return ok;
}

static uint32_t mci_call(uint32_t va, uint32_t id, uint32_t msg,
                         uint32_t flags, uint32_t params) {
  return sab_test_call(va, 4, id, msg, flags, params);
}

static uint32_t status_item(uint32_t va, uint32_t id, uint32_t item) {
  uint32_t p = sab_guest_alloc(16, 4);
  sab_wr32(p + 8, item);
  uint32_t r = mci_call(va, id, MCI_STATUS, MCI_STATUS_ITEM, p);
  SAB_CHECK(r == 0);
  return sab_rd32(p + 4);
}

int main(void) {
  sab_test_init();

  /* Build a 3-frame 4x4 uncompressed AVI with a short PCM track. */
  avi_builder b;
  avi_builder_init(&b, 4, 4, 10);
  avi_builder_video_format(&b, 0, 24);
  avi_builder_audio_pcm(&b, 2, 22050, 16);
  uint8_t frame[48];
  size_t fsize;
  static const uint32_t colors[3] = {0x0000ff, 0x00ff00, 0x0a141e};
  for (int i = 0; i < 3; ++i) {
    make_dib_frame(colors[i], frame, &fsize);
    SAB_CHECK(avi_builder_add_video(&b, frame, (uint32_t)fsize));
  }
  uint8_t pcm[1600];
  memset(pcm, 0, sizeof(pcm));
  SAB_CHECK(avi_builder_add_audio(&b, pcm, sizeof(pcm)));

  size_t asize = 0;
  uint8_t* avi_data = avi_builder_finish(&b, &asize);
  SAB_CHECK(avi_data != NULL);
  avi_builder_free(&b);

  char dir[] = "/tmp/sabvideoXXXXXX";
  SAB_CHECK(mkdtemp(dir) != NULL);
  char video_dir[512], file_path[600];
  snprintf(video_dir, sizeof(video_dir), "%s/Video", dir);
  SAB_CHECK(mkdir(video_dir, 0755) == 0);
  snprintf(file_path, sizeof(file_path), "%s/test.avi", video_dir);
  SAB_CHECK(write_file(file_path, avi_data, asize));
  setenv("SAB_GAME_DIR", dir, 1);

  SAB_CHECK(SDL_Init(SDL_INIT_AUDIO));

  sab_register_video();
  uint32_t mci = sab_lookup_export("WINMM.DLL", "mciSendCommandA", 0);
  SAB_CHECK(mci != 0);

  /* Missing file and missing element. */
  {
    uint32_t p = sab_guest_alloc(32, 4);
    sab_wr32(p + 8, sab_guest_strdup("avivideo"));
    sab_wr32(p + 12, sab_guest_strdup("D:\\SecretAgent\\Video\\NOPE.AVI"));
    SAB_CHECK(mci_call(mci, 0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT,
                       p) == MCIERR_FILE_NOT_FOUND);
    p = sab_guest_alloc(32, 4);
    sab_wr32(p + 8, sab_guest_strdup("avivideo"));
    SAB_CHECK(mci_call(mci, 0, MCI_OPEN, MCI_OPEN_TYPE, p) ==
              MCIERR_FILENAME_REQUIRED);
  }

  /* Open with a Windows path that differs in case from the host file. */
  uint32_t openp = sab_guest_alloc(64, 4);
  sab_wr32(openp + 8, sab_guest_strdup("avivideo"));
  sab_wr32(openp + 12,
           sab_guest_strdup("D:\\SecretAgent\\Video\\TEST.AVI"));
  SAB_CHECK(mci_call(mci, 0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT,
                     openp) == 0);
  uint32_t dev = sab_rd32(openp + 4);
  SAB_CHECK(dev != 0);

  SAB_CHECK(status_item(mci, dev, MCI_STATUS_READY) == 1);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_STOP);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_MEDIA_PRESENT) == 1);

  /* Switch to frames and check the length. */
  {
    uint32_t p = sab_guest_alloc(12, 4);
    sab_wr32(p + 4, MCI_FORMAT_FRAMES);
    SAB_CHECK(mci_call(mci, dev, MCI_SET, MCI_SET_TIME_FORMAT, p) == 0);
  }
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_LENGTH) == 3);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_TIME_FORMAT) ==
            MCI_FORMAT_FRAMES);

  /* Rect round-trip. */
  {
    uint32_t p = sab_guest_alloc(20, 4);
    sab_wr32(p + 4, 1);
    sab_wr32(p + 8, 2);
    sab_wr32(p + 12, 30);
    sab_wr32(p + 16, 40);
    SAB_CHECK(mci_call(mci, dev, MCI_PUT, MCI_ANIM_RECT, p) == 0);
    uint32_t q = sab_guest_alloc(20, 4);
    SAB_CHECK(mci_call(mci, dev, MCI_WHERE, MCI_ANIM_RECT, q) == 0);
    SAB_CHECK(sab_rd32(q + 4) == 1 && sab_rd32(q + 8) == 2);
    SAB_CHECK(sab_rd32(q + 12) == 30 && sab_rd32(q + 16) == 40);
  }

  /* Blocking playback. */
  g_present_calls = 0;
  g_pump_calls = 0;
  {
    uint32_t p = sab_guest_alloc(16, 4);
    SAB_CHECK(mci_call(mci, dev, MCI_PLAY, MCI_WAIT, p) == 0);
  }
  SAB_CHECK(g_present_calls >= 3);
  SAB_CHECK(g_pump_calls > 0);
  SAB_CHECK(g_last_w == 4 && g_last_h == 4 && g_last_pitch == 16);
  SAB_CHECK(g_last_pixel[0] == 0x0a && g_last_pixel[1] == 0x14 &&
            g_last_pixel[2] == 0x1e);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_STOP);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_POSITION) == 3);

  /* Seek. */
  {
    uint32_t p = sab_guest_alloc(8, 4);
    sab_wr32(p + 4, 1);
    SAB_CHECK(mci_call(mci, dev, MCI_SEEK, MCI_TO, p) == 0);
    SAB_CHECK(status_item(mci, dev, MCI_STATUS_POSITION) == 1);
  }
  SAB_CHECK(mci_call(mci, dev, MCI_SEEK, MCI_SEEK_TO_START, 0) == 0);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_POSITION) == 0);

  /* Non-blocking playback with a completion notification. */
  {
    uint32_t p = sab_guest_alloc(16, 4);
    sab_wr32(p + 0, 0x1234); /* callback window */
    SAB_CHECK(mci_call(mci, dev, MCI_PLAY, MCI_NOTIFY, p) == 0);
    for (int i = 0; i < 100; ++i) {
      if (status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_STOP) break;
      sleep_ms(10);
    }
    SAB_CHECK(status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_STOP);
    uint32_t hwnd = 0, wparam = 0, lparam = 0;
    SAB_CHECK(sab_video_take_notify(&hwnd, &wparam, &lparam) == 1);
    SAB_CHECK(hwnd == 0x1234);
    SAB_CHECK(wparam == MCI_NOTIFY_SUCCESSFUL);
    SAB_CHECK(lparam == dev);
  }

  /* Pause and stop. */
  SAB_CHECK(mci_call(mci, dev, MCI_SEEK, MCI_SEEK_TO_START, 0) == 0);
  SAB_CHECK(mci_call(mci, dev, MCI_PLAY, 0, sab_guest_alloc(16, 4)) == 0);
  sleep_ms(30);
  SAB_CHECK(mci_call(mci, dev, MCI_PAUSE, 0, 0) == 0);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_PAUSE);
  SAB_CHECK(mci_call(mci, dev, MCI_STOP, 0, 0) == 0);
  SAB_CHECK(status_item(mci, dev, MCI_STATUS_MODE) == MCI_MODE_STOP);

  /* Close and confirm the id is gone. */
  SAB_CHECK(mci_call(mci, dev, MCI_CLOSE, 0, 0) == 0);
  {
    uint32_t p = sab_guest_alloc(16, 4);
    sab_wr32(p + 8, MCI_STATUS_MODE);
    SAB_CHECK(mci_call(mci, dev, MCI_STATUS, MCI_STATUS_ITEM, p) ==
              MCIERR_INVALID_DEVICE_ID);
  }

  /* 16-bit BI_RGB (RGB555) uncompressed frame. */
  {
    avi_builder b16;
    avi_builder_init(&b16, 2, 2, 10);
    avi_builder_video_format(&b16, 0, 16);
    uint8_t frame16[8];
    uint16_t red = 0x7c00;
    for (int i = 0; i < 4; ++i) {
      frame16[i * 2] = (uint8_t)red;
      frame16[i * 2 + 1] = (uint8_t)(red >> 8);
    }
    SAB_CHECK(avi_builder_add_video(&b16, frame16, sizeof(frame16)));
    size_t s16 = 0;
    uint8_t* d16 = avi_builder_finish(&b16, &s16);
    SAB_CHECK(d16 != NULL);
    avi_builder_free(&b16);
    char p16[600];
    snprintf(p16, sizeof(p16), "%s/rgb555.avi", video_dir);
    SAB_CHECK(write_file(p16, d16, s16));
    free(d16);
    uint32_t op = sab_guest_alloc(64, 4);
    sab_wr32(op + 8, sab_guest_strdup("avivideo"));
    sab_wr32(op + 12,
             sab_guest_strdup("D:\\SecretAgent\\Video\\RGB555.AVI"));
    SAB_CHECK(mci_call(mci, 0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT,
                       op) == 0);
    uint32_t d = sab_rd32(op + 4);
    SAB_CHECK(mci_call(mci, d, MCI_PLAY, MCI_WAIT,
                       sab_guest_alloc(16, 4)) == 0);
    SAB_CHECK(g_last_pixel[0] == 0xff && g_last_pixel[1] == 0 &&
              g_last_pixel[2] == 0);
    SAB_CHECK(mci_call(mci, d, MCI_CLOSE, 0, 0) == 0);
    unlink(p16);
  }

  /* The game's CD audio helper opens the "cdaudio" device; accept it as a
   * silent stub. */
  {
    uint32_t p = sab_guest_alloc(32, 4);
    sab_wr32(p + 8, sab_guest_strdup("cdaudio"));
    SAB_CHECK(mci_call(mci, 0, MCI_OPEN, MCI_OPEN_TYPE, p) == 0);
    uint32_t cd = sab_rd32(p + 4);
    SAB_CHECK(cd != 0);
    SAB_CHECK(status_item(mci, cd, MCI_STATUS_READY) == 1);
    SAB_CHECK(status_item(mci, cd, MCI_STATUS_MEDIA_PRESENT) == 0);
    SAB_CHECK(mci_call(mci, cd, MCI_PLAY, 0, sab_guest_alloc(16, 4)) == 0);
    SAB_CHECK(mci_call(mci, cd, MCI_STOP, 0, 0) == 0);
    SAB_CHECK(mci_call(mci, cd, MCI_CLOSE, 0, 0) == 0);
  }

  SDL_Quit();
  unlink(file_path);
  rmdir(video_dir);
  rmdir(dir);
  free(avi_data);
  puts("mci tests passed");
  return 0;
}
