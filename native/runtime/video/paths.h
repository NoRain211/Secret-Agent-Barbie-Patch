/* Windows-path helpers shared by the MCI front end, the DirectShow
 * multimedia stream and CD audio track lookup.
 *
 * The game stores Windows paths (ANSI for MCI, UTF-16 for DirectShow).  These
 * helpers normalise them ("D:\SecretAgent\Video\INTRO.AVI", "Video\INTRO.avi")
 * and resolve them case-insensitively under SAB_GAME_DIR.
 */
#ifndef SAB_VIDEO_PATHS_H
#define SAB_VIDEO_PATHS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reads a NUL-terminated ANSI string from guest memory.  Returns its length
 * (clamped to cap - 1). */
uint32_t video_guest_string(uint32_t va, char* out, size_t cap);

/* Converts a NUL-terminated UTF-16LE string from guest memory to UTF-8.
 * Returns false for NULL/invalid input.  Lone surrogates are replaced. */
bool video_guest_wide_to_utf8(uint32_t va, char* out, size_t cap);

/* Case-insensitive component-wise resolution of a relative host path under
 * base.  Rejects "..". */
bool video_resolve_relative(const char* base, const char* rel, char* out,
                            size_t cap);

/* Maps a Windows path (or a host-relative path) to a readable host path:
 * a readable path is used as-is; otherwise the drive prefix and a leading
 * "SecretAgent\" are removed and the remainder is resolved under
 * SAB_GAME_DIR (default ".").  Bare file names fall back to Video/. */
bool video_resolve_path(const char* raw, char* out, size_t cap);

/* Same as video_resolve_path for a UTF-16 guest path. */
bool video_resolve_wide_path(uint32_t wide_va, char* out, size_t cap);

/* Finds a subdirectory of base case-insensitively.  Returns the host path. */
bool video_find_subdir(const char* base, const char* name, char* out,
                       size_t cap);

#endif
