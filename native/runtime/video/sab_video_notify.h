/* MCI notification hand-off between the video module and user32.
 *
 * Windows MCI posts MM_MCINOTIFY to the window passed as dwCallback when a
 * command with MCI_NOTIFY completes.  This runtime cannot enqueue messages
 * into user32's queue directly, so the video module calls
 * sab_post_guest_message(), which user32 is expected to provide (see
 * CONTRACT_REQUESTS.md).  Until that symbol exists the weak fallback in
 * playback.c records notifications in a small queue that the integrator (or
 * tests) can drain with sab_video_take_notify().
 */
#ifndef SAB_VIDEO_NOTIFY_H
#define SAB_VIDEO_NOTIFY_H

#include <stdint.h>

#define SAB_MM_MCINOTIFY 0x03B9u

/* Proposed contract hook, implemented by runtime/user32:
 *
 *   void sab_post_guest_message(uint32_t hwnd, uint32_t msg,
 *                               uint32_t wparam, uint32_t lparam);
 *
 * It appends a message to the guest window queue as PostMessageA would. */
void sab_post_guest_message(uint32_t hwnd, uint32_t msg, uint32_t wparam,
                            uint32_t lparam);

/* Pops one MM_MCINOTIFY recorded by the fallback.  Returns 1 when a message
 * was available.  *lparam receives the MCI device id. */
int sab_video_take_notify(uint32_t* hwnd, uint32_t* wparam, uint32_t* lparam);

#endif
