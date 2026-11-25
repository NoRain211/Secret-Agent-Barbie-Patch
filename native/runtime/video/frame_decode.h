/* Decodes one AVI video chunk into an RGBA8888, top-down buffer.
 *
 * Shared by the MCI AVI player and the DirectShow multimedia stream so both
 * paths decode Cinepak and uncompressed DIB frames identically.
 */
#ifndef SAB_VIDEO_FRAME_DECODE_H
#define SAB_VIDEO_FRAME_DECODE_H

#include <stdbool.h>
#include <stdint.h>

#include "avi.h"
#include "cinepak.h"

/* `rgba` is width * height * 4 bytes with the AVI's dimensions.  When
 * `cinepak` is non-NULL the chunk is a Cinepak frame; otherwise it is an
 * uncompressed DIB.  Returns false for empty/undecodable data. */
bool video_decode_frame(const avi_file* avi, cinepak_decoder* cinepak,
                        uint8_t* rgba, const uint8_t* data, uint32_t size);

#endif
