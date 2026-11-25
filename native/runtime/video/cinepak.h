/* Cinepak (FourCC 'cvid') decoder.
 *
 * Independent C11 implementation of the Cinepak bitstream: frame and strip
 * headers, V1/V4 codebooks (6-byte YUV and 4-byte grayscale entries, full and
 * selective updates), and the 0x30-0x37 vector chunks.  Output is RGBA8888,
 * top-down.
 *
 * Cinepak frames are not intra-only: codebooks and pixels are carried from
 * one frame to the next, so a decoder instance must decode every frame in
 * order.  `cinepak_reset` returns it to the initial state (for seeking).
 */
#ifndef SAB_VIDEO_CINEPAK_H
#define SAB_VIDEO_CINEPAK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CINEPAK_MAX_STRIPS 32
#define CINEPAK_ENTRIES 256

typedef struct cinepak_decoder cinepak_decoder;

/* Allocates a decoder for `width` x `height` pixels. */
cinepak_decoder* cinepak_create(uint32_t width, uint32_t height);
void cinepak_destroy(cinepak_decoder* dec);

/* Returns the decoder's RGBA8888 buffer (width * height * 4, top-down), or
 * NULL.  It stays valid until the decoder is destroyed. */
uint8_t* cinepak_rgba(cinepak_decoder* dec);
uint32_t cinepak_width(const cinepak_decoder* dec);
uint32_t cinepak_height(const cinepak_decoder* dec);
bool cinepak_have_frame(const cinepak_decoder* dec);

/* Forgets all codebook and pixel state. */
void cinepak_reset(cinepak_decoder* dec);

/* Decodes one Cinepak frame chunk into the RGBA buffer.  Returns false only
 * when the frame header is missing or the buffer is not allocated; truncated
 * strip data is decoded as far as possible and still returns true. */
bool cinepak_decode_frame(cinepak_decoder* dec, const uint8_t* data, size_t size);

#endif
