/* Decodes the first frames of the player's own cutscenes.  Skips (77) when
 * SAB_GAME_DIR is not set or the Video folder is absent, so CI can run the
 * rest of the suite without game data. */
#include "sab/testsupport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "avi.h"
#include "cinepak.h"

static uint64_t hash_rgba(const uint8_t* p, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; i += 4) {
    h ^= p[i];
    h *= 1099511628211ull;
    h ^= p[i + 1];
    h *= 1099511628211ull;
    h ^= p[i + 2];
    h *= 1099511628211ull;
  }
  return h;
}

static bool write_ppm(const char* path, const uint8_t* rgba, uint32_t w,
                      uint32_t h) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  fprintf(f, "P6\n%u %u\n255\n", w, h);
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const uint8_t* p = rgba + ((size_t)y * w + x) * 4;
      fputc(p[0], f);
      fputc(p[1], f);
      fputc(p[2], f);
    }
  }
  fclose(f);
  return true;
}

int main(void) {
  sab_test_init();
  const char* dir = getenv("SAB_GAME_DIR");
  if (!dir || !*dir) {
    fprintf(stderr, "SAB_GAME_DIR not set, skipping real video test\n");
    return 77;
  }
  static const char* names[] = {
      "Barbie.avi",   "gigawatt.avi", "INTRO.avi",  "NYVid.avi",
      "ParisVid.avi", "RioVid.avi",   "SAend.avi",  "SIVid.avi",
      "TokyoVid.avi", "EgyptVid.avi"};
  const char* dump = getenv("SAB_VIDEO_DUMP");
  int tested = 0;

  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/Video/%s", dir, names[i]);
    avi_file avi;
    if (!avi_open(&avi, path)) continue;
    tested++;
    if (!avi.video.present) sab_fatal("%s: no video stream", names[i]);
    if (avi.video.compression != 0x64697663u)
      sab_fatal("%s: expected Cinepak, got %08x", names[i],
                avi.video.compression);
    if (avi.video.width != 640 || avi.video.height != 480)
      sab_fatal("%s: unexpected size %ux%u", names[i], avi.video.width,
                avi.video.height);
    if (avi.frame_count < 30) sab_fatal("%s: too few frames", names[i]);
    if (avi.duration <= 0.5) sab_fatal("%s: bad duration", names[i]);

    cinepak_decoder* dec = cinepak_create(avi.video.width, avi.video.height);
    if (!dec) sab_fatal("%s: decoder alloc failed", names[i]);
    uint64_t first_hash = 0, last_hash = 0;
    uint32_t decoded = 0;
    for (uint32_t f = 0; f < 30; ++f) {
      uint32_t size = 0;
      const uint8_t* data = avi_frame_data(&avi, f, &size);
      if (!data) sab_fatal("%s: frame %u missing", names[i], f);
      if (size != 0 && !cinepak_decode_frame(dec, data, size))
        sab_fatal("%s: frame %u failed", names[i], f);
      uint8_t* rgba = cinepak_rgba(dec);
      for (uint32_t p = 0; p < avi.video.width * avi.video.height; ++p) {
        if (rgba[p * 4 + 3] != 255)
          sab_fatal("%s: frame %u bad alpha", names[i], f);
      }
      uint64_t h = hash_rgba(rgba, (size_t)avi.video.width *
                                        avi.video.height * 4);
      if (f == 0) first_hash = h;
      last_hash = h;
      decoded++;
      if (f == 0 && dump && strstr(names[i], "INTRO")) {
        if (write_ppm(dump, rgba, avi.video.width, avi.video.height))
          fprintf(stderr, "wrote %s\n", dump);
      }
    }
    if (decoded >= 2 && first_hash == last_hash)
      sab_fatal("%s: frames never change", names[i]);
    cinepak_destroy(dec);

    if (avi.audio.present) {
      if (!audio_supported(&avi.audio))
        sab_fatal("%s: unsupported audio format %u", names[i],
                  avi.audio.format_tag);
      audio_decoder* a = audio_create(&avi.audio);
      if (!a) sab_fatal("%s: audio decoder alloc failed", names[i]);
      uint32_t size = 0;
      const uint8_t* data = avi_audio_data(&avi, 0, &size);
      const int16_t* pcm = NULL;
      uint32_t frames = data ? audio_decode(a, data, size, &pcm) : 0;
      if (frames == 0) sab_fatal("%s: audio chunk did not decode", names[i]);
      audio_destroy(a);
    }
    avi_close(&avi);
  }

  if (tested == 0) {
    fprintf(stderr, "no cutscene files under %s/Video, skipping\n", dir);
    return 77;
  }
  printf("decoded first frames of %d game videos\n", tested);
  return 0;
}
