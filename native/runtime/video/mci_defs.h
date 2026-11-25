/* MCI constants and guest ABI structures for the avivideo player.
 *
 * Values are from the Win32 mciapi.h/mmsyscom.h ABI.  The game is a 32-bit
 * process, so all DWORD_PTR/HWND fields below are 32 bits wide.
 */
#ifndef SAB_VIDEO_MCI_DEFS_H
#define SAB_VIDEO_MCI_DEFS_H

#include <stdint.h>

#define MCI_OPEN 0x0803u
#define MCI_CLOSE 0x0804u
#define MCI_PLAY 0x0806u
#define MCI_SEEK 0x0807u
#define MCI_STOP 0x0808u
#define MCI_PAUSE 0x0809u
#define MCI_INFO 0x080Au
#define MCI_GETDEVCAPS 0x080Bu
#define MCI_SET 0x080Du
#define MCI_STATUS 0x0814u
#define MCI_REALIZE 0x0840u
#define MCI_WINDOW 0x0841u
#define MCI_PUT 0x0842u
#define MCI_WHERE 0x0843u
#define MCI_RESUME 0x0855u

#define MCI_NOTIFY 0x00000001u
#define MCI_WAIT 0x00000002u
#define MCI_FROM 0x00000004u
#define MCI_TO 0x00000008u
#define MCI_TRACK 0x00000010u

#define MCI_OPEN_SHAREABLE 0x00000100u
#define MCI_OPEN_ELEMENT 0x00000200u
#define MCI_OPEN_ALIAS 0x00000400u
#define MCI_OPEN_ELEMENT_ID 0x00000800u
#define MCI_OPEN_TYPE_ID 0x00001000u
#define MCI_OPEN_TYPE 0x00002000u

#define MCI_ANIM_OPEN_WS 0x00010000u
#define MCI_ANIM_OPEN_PARENT 0x00020000u
#define MCI_ANIM_OPEN_NOSTATIC 0x00040000u

#define MCI_ANIM_PLAY_SPEED 0x00010000u
#define MCI_ANIM_PLAY_REVERSE 0x00020000u
#define MCI_ANIM_PLAY_FAST 0x00040000u
#define MCI_ANIM_PLAY_SLOW 0x00080000u
#define MCI_ANIM_PLAY_SCAN 0x00100000u

#define MCI_ANIM_WINDOW_HWND 0x00010000u
#define MCI_ANIM_WINDOW_STATE 0x00040000u
#define MCI_ANIM_WINDOW_TEXT 0x00080000u

#define MCI_ANIM_RECT 0x00010000u
#define MCI_ANIM_PUT_SOURCE 0x00020000u
#define MCI_ANIM_PUT_DESTINATION 0x00040000u
#define MCI_ANIM_WHERE_SOURCE 0x00020000u
#define MCI_ANIM_WHERE_DESTINATION 0x00040000u

#define MCI_STATUS_ITEM 0x00000100u
#define MCI_STATUS_START 0x00000200u

#define MCI_STATUS_LENGTH 0x00000001u
#define MCI_STATUS_POSITION 0x00000002u
#define MCI_STATUS_NUMBER_OF_TRACKS 0x00000003u
#define MCI_STATUS_MODE 0x00000004u
#define MCI_STATUS_MEDIA_PRESENT 0x00000005u
#define MCI_STATUS_TIME_FORMAT 0x00000006u
#define MCI_STATUS_READY 0x00000007u
#define MCI_STATUS_CURRENT_TRACK 0x00000008u

#define MCI_SET_TIME_FORMAT 0x00000400u
#define MCI_SET_AUDIO 0x00000800u
#define MCI_SET_VIDEO 0x00001000u
#define MCI_SET_DOOR_OPEN 0x00000100u
#define MCI_SET_DOOR_CLOSED 0x00000200u

#define MCI_GETDEVCAPS_ITEM 0x00000100u
#define MCI_GETDEVCAPS_CAN_RECORD 0x00000001u
#define MCI_GETDEVCAPS_HAS_AUDIO 0x00000002u
#define MCI_GETDEVCAPS_HAS_VIDEO 0x00000003u
#define MCI_GETDEVCAPS_DEVICE_TYPE 0x00000004u
#define MCI_GETDEVCAPS_USES_FILES 0x00000005u
#define MCI_GETDEVCAPS_COMPOUND_DEVICE 0x00000006u
#define MCI_GETDEVCAPS_CAN_EJECT 0x00000007u
#define MCI_GETDEVCAPS_CAN_PLAY 0x00000008u
#define MCI_GETDEVCAPS_CAN_SAVE 0x00000009u

#define MCI_INFO_PRODUCT 0x00000100u
#define MCI_INFO_FILE 0x00000200u
#define MCI_INFO_NAME 0x00001000u

#define MCI_SEEK_TO_START 0x00000100u
#define MCI_SEEK_TO_END 0x00000200u

#define MCI_NOTIFY_SUCCESSFUL 0x0001u
#define MCI_NOTIFY_SUPERSEDED 0x0002u
#define MCI_NOTIFY_ABORTED 0x0004u
#define MCI_NOTIFY_FAILURE 0x0008u

#define MCI_MODE_NOT_READY 524u
#define MCI_MODE_STOP 525u
#define MCI_MODE_PLAY 526u
#define MCI_MODE_RECORD 527u
#define MCI_MODE_SEEK 528u
#define MCI_MODE_PAUSE 529u
#define MCI_MODE_OPEN 530u

#define MCI_FORMAT_MILLISECONDS 0u
#define MCI_FORMAT_HMS 1u
#define MCI_FORMAT_MSF 2u
#define MCI_FORMAT_FRAMES 3u
#define MCI_FORMAT_SMPTE_24 4u
#define MCI_FORMAT_SMPTE_25 5u
#define MCI_FORMAT_SMPTE_30 6u
#define MCI_FORMAT_SMPTE_30DROP 7u
#define MCI_FORMAT_BYTES 8u
#define MCI_FORMAT_SAMPLES 9u
#define MCI_FORMAT_TMSF 10u

#define MCI_DEVTYPE_ANIMATION 519u
#define MCI_DEVTYPE_CD_AUDIO 516u
#define MCI_CDA_STATUS_TYPE_TRACK 0x00004001u
#define MCI_CDA_TRACK_AUDIO 0u

#define MCIERR_BASE 256u
#define MCIERR_INVALID_DEVICE_ID (MCIERR_BASE + 1u)
#define MCIERR_UNRECOGNIZED_COMMAND (MCIERR_BASE + 5u)
#define MCIERR_INVALID_DEVICE_NAME (MCIERR_BASE + 7u)
#define MCIERR_OUT_OF_MEMORY (MCIERR_BASE + 8u)
#define MCIERR_DEVICE_OPEN (MCIERR_BASE + 9u)
#define MCIERR_HARDWARE (MCIERR_BASE + 6u)
#define MCIERR_OUTOFRANGE (MCIERR_BASE + 26u)
#define MCIERR_MISSING_PARAMETER (MCIERR_BASE + 17u)
#define MCIERR_UNSUPPORTED_FUNCTION (MCIERR_BASE + 18u)
#define MCIERR_FILE_NOT_FOUND (MCIERR_BASE + 19u)
#define MCIERR_DEVICE_NOT_READY (MCIERR_BASE + 20u)
#define MCIERR_BAD_TIME_FORMAT (MCIERR_BASE + 37u)
#define MCIERR_INVALID_FILE (MCIERR_BASE + 40u)
#define MCIERR_NULL_PARAMETER_BLOCK (MCIERR_BASE + 41u)
#define MCIERR_FILENAME_REQUIRED (MCIERR_BASE + 48u)
#define MCIERR_DEVICE_NOT_INSTALLED (MCIERR_BASE + 50u)

/* Guest-side structures, all 32-bit. */
typedef struct {
  uint32_t dwCallback;
  uint32_t wDeviceID;
  uint32_t lpstrDeviceType;
  uint32_t lpstrElementName;
  uint32_t lpstrAlias;
  uint32_t dwStyle;
  uint32_t hWndParent;
} mci_open_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t dwFrom;
  uint32_t dwTo;
  uint32_t dwSpeed;
} mci_anim_play_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t dwReturn;
  uint32_t dwItem;
  uint32_t dwTrack;
} mci_status_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t dwTimeFormat;
  uint32_t dwAudio;
} mci_set_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t dwTo;
} mci_seek_parms_guest;

typedef struct {
  uint32_t dwCallback;
  int32_t left, top, right, bottom;
} mci_anim_rect_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t hWnd;
  uint32_t nCmdShow;
  uint32_t lpstrText;
} mci_anim_window_parms_guest;

typedef struct {
  uint32_t dwCallback;
  uint32_t lpstrReturn;
  uint32_t dwRetSize;
} mci_info_parms_guest;

#define MCI_GUEST_ASSERT(type, size)                                          \
  _Static_assert(sizeof(type) == (size), "guest ABI size mismatch: " #type)

MCI_GUEST_ASSERT(mci_open_parms_guest, 28);
MCI_GUEST_ASSERT(mci_anim_play_parms_guest, 16);
MCI_GUEST_ASSERT(mci_status_parms_guest, 16);
MCI_GUEST_ASSERT(mci_set_parms_guest, 12);
MCI_GUEST_ASSERT(mci_seek_parms_guest, 8);
MCI_GUEST_ASSERT(mci_anim_rect_parms_guest, 20);
MCI_GUEST_ASSERT(mci_anim_window_parms_guest, 16);
MCI_GUEST_ASSERT(mci_info_parms_guest, 12);

#endif
