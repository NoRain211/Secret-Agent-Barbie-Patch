/* Private Win32 definitions for runtime/user32 (USER32 + GDI32 bridges).
 *
 * The host build does not include <windows.h>: these are the 32-bit layouts
 * the game sees, with the subset of constants the game and DefWindowProc use.
 * Guest structures are read and written through sab/guest.h accessors.
 */
#ifndef SAB_USER32_WIN32_H
#define SAB_USER32_WIN32_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "sab/gfx.h"
#include "sab/guest.h"

/* ── Handles ───────────────────────────────────────────────────────────── *
 * Windows handles are opaque 32-bit values. The runtime uses small integers
 * in distinct ranges so a handle can never be confused with a guest VA. */
#define HWND_DESKTOP 0x00010000u
#define HWND_FIRST 0x00010001u
#define HDC_FIRST 0x00020001u
#define HFONT_FIRST 0x00030001u
#define HBITMAP_FIRST 0x00040001u
#define HICON_FIRST 0x00050001u
/* Reserved for DirectDraw surface DCs (see sab_surface_from_dc in gfx.h). */
#define HDC_DDRAW_FIRST 0x00DC0000u
#define HDC_DDRAW_LAST 0x00DCFFFFu

#define SAB_MAX_WINDOWS 16
#define SAB_MAX_CLASSES 32
#define SAB_MAX_DCS 32
#define SAB_MAX_FONTS 48
#define SAB_MAX_BITMAPS 64
#define SAB_MAX_ICONS 32
#define SAB_MAX_QUEUED_MSGS 512

/* ── Messages ──────────────────────────────────────────────────────────── */
#define WM_NULL 0x0000
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_ENABLE 0x000A
#define WM_SETREDRAW 0x000B
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUERYENDSESSION 0x0011
#define WM_QUIT 0x0012
#define WM_QUERYOPEN 0x0013
#define WM_ERASEBKGND 0x0014
#define WM_SYSCOLORCHANGE 0x0015
#define WM_ENDSESSION 0x0016
#define WM_SHOWWINDOW 0x0018
#define WM_WININICHANGE 0x001A
#define WM_DEVMODECHANGE 0x001B
#define WM_ACTIVATEAPP 0x001C
#define WM_FONTCHANGE 0x001D
#define WM_TIMECHANGE 0x001E
#define WM_CANCELMODE 0x001F
#define WM_SETCURSOR 0x0020
#define WM_MOUSEACTIVATE 0x0021
#define WM_CHILDACTIVATE 0x0022
#define WM_GETMINMAXINFO 0x0024
#define WM_PAINTICON 0x0026
#define WM_ICONERASEBKGND 0x0027
#define WM_NEXTDLGCTL 0x0028
#define WM_SETFONT 0x0030
#define WM_GETFONT 0x0031
#define WM_QUERYDRAGICON 0x0037
#define WM_COMPACTING 0x0041
#define WM_WINDOWPOSCHANGING 0x0046
#define WM_WINDOWPOSCHANGED 0x0047
#define WM_POWER 0x0048
#define WM_COPYDATA 0x004A
#define WM_CONTEXTMENU 0x007B
#define WM_STYLECHANGING 0x007C
#define WM_STYLECHANGED 0x007D
#define WM_DISPLAYCHANGE 0x007E
#define WM_GETICON 0x007F
#define WM_SETICON 0x0080
#define WM_NCCREATE 0x0081
#define WM_NCDESTROY 0x0082
#define WM_NCCALCSIZE 0x0083
#define WM_NCHITTEST 0x0084
#define WM_NCPAINT 0x0085
#define WM_NCACTIVATE 0x0086
#define WM_GETDLGCODE 0x0087
#define WM_SYNCPAINT 0x0088
#define WM_NCMOUSEMOVE 0x00A0
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_DEADCHAR 0x0103
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_SYSCHAR 0x0106
#define WM_SYSDEADCHAR 0x0107
#define WM_KEYLAST 0x0108
#define WM_INITDIALOG 0x0110
#define WM_COMMAND 0x0111
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_HSCROLL 0x0114
#define WM_VSCROLL 0x0115
#define WM_INITMENU 0x0116
#define WM_INITMENUPOPUP 0x0117
#define WM_MENUSELECT 0x011F
#define WM_ENTERIDLE 0x0121
#define WM_MOUSEFIRST 0x0200
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_RBUTTONDBLCLK 0x0206
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MBUTTONDBLCLK 0x0209
#define WM_MOUSEWHEEL 0x020A
#define WM_XBUTTONDOWN 0x020B
#define WM_XBUTTONUP 0x020C
#define WM_MOUSEHWHEEL 0x020E
#define WM_PARENTNOTIFY 0x0210
#define WM_SIZING 0x0214
#define WM_CAPTURECHANGED 0x0215
#define WM_MOVING 0x0216
#define WM_DEVICECHANGE 0x0219
#define WM_ENTERSIZEMOVE 0x0231
#define WM_EXITSIZEMOVE 0x0232
#define WM_DROPFILES 0x0233
#define WM_MOUSEHOVER 0x02A1
#define WM_MOUSELEAVE 0x02A3
#define WM_APP 0x8000

#define WA_INACTIVE 0
#define WA_ACTIVE 1
#define WA_CLICKACTIVE 2

#define SIZE_RESTORED 0
#define SIZE_MINIMIZED 1
#define SIZE_MAXIMIZED 2

#define HTCLIENT 1
#define MA_ACTIVATE 1

#define PM_NOREMOVE 0x0000
#define PM_REMOVE 0x0001
#define PM_NOYIELD 0x0002
#define PM_QS_INPUT (QS_INPUT << 16)
#define QS_KEY 0x0001
#define QS_MOUSEMOVE 0x0002
#define QS_MOUSEBUTTON 0x0004
#define QS_POSTMESSAGE 0x0008
#define QS_TIMER 0x0010
#define QS_PAINT 0x0020
#define QS_SENDMESSAGE 0x0040
#define QS_HOTKEY 0x0080
#define QS_ALLINPUT 0x04FF
#define QS_INPUT (QS_KEY | QS_MOUSEMOVE | QS_MOUSEBUTTON)

#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_NORMAL 1
#define SW_SHOWMINIMIZED 2
#define SW_SHOWMAXIMIZED 3
#define SW_MAXIMIZE 3
#define SW_SHOWNOACTIVATE 4
#define SW_SHOW 5
#define SW_MINIMIZE 6
#define SW_SHOWMINNOACTIVE 7
#define SW_SHOWNA 8
#define SW_RESTORE 9
#define SW_SHOWDEFAULT 10

#define WS_OVERLAPPED 0x00000000
#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_MINIMIZE 0x20000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_CLIPSIBLINGS 0x04000000u
#define WS_CLIPCHILDREN 0x02000000u
#define WS_MAXIMIZE 0x01000000u
#define WS_CAPTION 0x00C00000u
#define WS_BORDER 0x00800000u
#define WS_DLGFRAME 0x00400000u
#define WS_VSCROLL 0x00200000u
#define WS_HSCROLL 0x00100000u
#define WS_SYSMENU 0x00080000u
#define WS_THICKFRAME 0x00040000u
#define WS_MINIMIZEBOX 0x00020000u
#define WS_MAXIMIZEBOX 0x00010000u
#define WS_TABSTOP 0x00010000u
#define WS_GROUP 0x00020000u
#define WS_OVERLAPPEDWINDOW (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)

#define SWP_NOSIZE 0x0001
#define SWP_NOMOVE 0x0002
#define SWP_NOZORDER 0x0004
#define SWP_NOREDRAW 0x0008
#define SWP_NOACTIVATE 0x0010
#define SWP_FRAMECHANGED 0x0020
#define SWP_SHOWWINDOW 0x0040
#define SWP_HIDEWINDOW 0x0080
#define SWP_NOCOPYBITS 0x0100
#define SWP_NOOWNERZORDER 0x0200
#define SWP_NOSENDCHANGING 0x0400
#define HWND_TOPMOST ((uint32_t)-1)
#define HWND_NOTOPMOST ((uint32_t)-2)
#define HWND_TOP 0
#define HWND_BOTTOM 1

#define MK_LBUTTON 0x0001
#define MK_RBUTTON 0x0002
#define MK_SHIFT 0x0004
#define MK_CONTROL 0x0008
#define MK_MBUTTON 0x0010
#define MK_XBUTTON1 0x0020
#define MK_XBUTTON2 0x0040

#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_CXVSCROLL 2
#define SM_CYHSCROLL 3
#define SM_CYCAPTION 4
#define SM_CXBORDER 5
#define SM_CYBORDER 6
#define SM_CXDLGFRAME 7
#define SM_CYDLGFRAME 8
#define SM_CYVTHUMB 9
#define SM_CXHTHUMB 10
#define SM_CXICON 11
#define SM_CYICON 12
#define SM_CXCURSOR 13
#define SM_CYCURSOR 14
#define SM_CYMENU 15
#define SM_CXFULLSCREEN 16
#define SM_CYFULLSCREEN 17
#define SM_CYKANJIWINDOW 18
#define SM_MOUSEPRESENT 19
#define SM_CYVSCROLL 20
#define SM_CXHSCROLL 21
#define SM_DEBUG 22
#define SM_SWAPBUTTON 23
#define SM_RESERVED1 24
#define SM_RESERVED2 25
#define SM_RESERVED3 26
#define SM_RESERVED4 27
#define SM_CXMIN 28
#define SM_CYMIN 29
#define SM_CXSIZE 30
#define SM_CYSIZE 31
#define SM_CXFRAME 32
#define SM_CYFRAME 33
#define SM_CXMINTRACK 34
#define SM_CYMINTRACK 35
#define SM_CXDOUBLECLK 36
#define SM_CYDOUBLECLK 37
#define SM_CXICONSPACING 38
#define SM_CYICONSPACING 39
#define SM_MENUDROPALIGNMENT 40
#define SM_PENWINDOWS 41
#define SM_DBCSENABLED 42
#define SM_CMOUSEBUTTONS 43
#define SM_CXFIXEDFRAME 7
#define SM_CYFIXEDFRAME 8
#define SM_CXSMSIZE 52
#define SM_CYSMSIZE 53
#define SM_CXSMICON 49
#define SM_CYSMICON 50
#define SM_CYSMCAPTION 51
#define SM_CXMINIMIZED 57
#define SM_CYMINIMIZED 58
#define SM_CXMAXTRACK 59
#define SM_CYMAXTRACK 60
#define SM_CXMAXIMIZED 61
#define SM_CYMAXIMIZED 62
#define SM_NETWORK 63
#define SM_CLEANBOOT 67
#define SM_CXDRAG 68
#define SM_CYDRAG 69
#define SM_CXMENUCHECK 71
#define SM_CYMENUCHECK 72
#define SM_CXFOCUSBORDER 83
#define SM_CYFOCUSBORDER 84
#define SM_CXPADDEDBORDER 92
#define SM_MOUSEWHEELPRESENT 75
#define SM_XVIRTUALSCREEN 76
#define SM_YVIRTUALSCREEN 77
#define SM_CXVIRTUALSCREEN 78
#define SM_CYVIRTUALSCREEN 79
#define SM_CMONITORS 80
#define SM_SAMEDISPLAYFORMAT 81
#define SM_REMOTESESSION 0x1000
#define SM_SHUTTINGDOWN 0x2000

#define IDOK 1
#define IDCANCEL 2
#define IDYES 6
#define IDNO 7
#define MB_OK 0x00000000
#define MB_ICONERROR 0x00000010
#define MB_ICONWARNING 0x00000030
#define MB_ICONINFORMATION 0x00000040
#define MB_ICONQUESTION 0x00000020
#define MB_YESNO 0x00000004

#define IMAGE_BITMAP 0
#define IMAGE_ICON 1
#define IMAGE_CURSOR 2
#define LR_LOADFROMFILE 0x0010
#define LR_CREATEDIBSECTION 0x2000
#define LR_DEFAULTSIZE 0x0040

#define COLOR_WINDOW 5

/* ── Virtual keys ──────────────────────────────────────────────────────── */
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_CANCEL 0x03
#define VK_MBUTTON 0x04
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_CLEAR 0x0C
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_SNAPSHOT 0x2C
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_HELP 0x2F
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_APPS 0x5D
#define VK_NUMPAD0 0x60
#define VK_NUMPAD1 0x61
#define VK_NUMPAD2 0x62
#define VK_NUMPAD3 0x63
#define VK_NUMPAD4 0x64
#define VK_NUMPAD5 0x65
#define VK_NUMPAD6 0x66
#define VK_NUMPAD7 0x67
#define VK_NUMPAD8 0x68
#define VK_NUMPAD9 0x69
#define VK_MULTIPLY 0x6A
#define VK_ADD 0x6B
#define VK_SEPARATOR 0x6C
#define VK_SUBTRACT 0x6D
#define VK_DECIMAL 0x6E
#define VK_DIVIDE 0x6F
#define VK_F1 0x70
#define VK_F12 0x7B
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#define VK_OEM_1 0xBA
#define VK_OEM_PLUS 0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2 0xBF
#define VK_OEM_3 0xC0
#define VK_OEM_4 0xDB
#define VK_OEM_5 0xDC
#define VK_OEM_6 0xDD
#define VK_OEM_7 0xDE

/* ── 32-bit guest structures ───────────────────────────────────────────── */
typedef struct {
  int32_t x, y;
} POINT;

typedef struct {
  int32_t left, top, right, bottom;
} RECT;

typedef struct {
  uint32_t hwnd;
  uint32_t message;
  uint32_t wParam;
  uint32_t lParam;
  uint32_t time;
  POINT pt;
} MSG;

typedef struct {
  int32_t x, y;
} SIZE32;

typedef struct {
  POINT ptReserved;
  POINT ptMaxSize;
  POINT ptMaxPosition;
  POINT ptMinTrackSize;
  POINT ptMaxTrackSize;
} MINMAXINFO;

/* WNDCLASSEXA, exactly 48 bytes on 32-bit Windows. */
typedef struct {
  uint32_t cbSize;
  uint32_t style;
  uint32_t lpfnWndProc;
  int32_t cbClsExtra;
  int32_t cbWndExtra;
  uint32_t hInstance;
  uint32_t hIcon;
  uint32_t hCursor;
  uint32_t hbrBackground;
  uint32_t lpszMenuName;
  uint32_t lpszClassName;
  uint32_t hIconSm;
} WNDCLASSEXA;

/* CREATESTRUCTA, exactly 48 bytes on 32-bit Windows. */
typedef struct {
  uint32_t lpCreateParams;
  uint32_t hInstance;
  uint32_t hMenu;
  uint32_t hwndParent;
  int32_t cy;
  int32_t cx;
  int32_t y;
  int32_t x;
  uint32_t style;
  uint32_t lpszName;
  uint32_t lpszClass;
  uint32_t dwExStyle;
} CREATESTRUCTA;

/* BITMAP, exactly 24 bytes on 32-bit Windows. */
typedef struct {
  int32_t bmType;
  int32_t bmWidth;
  int32_t bmHeight;
  int32_t bmWidthBytes;
  uint16_t bmPlanes;
  uint16_t bmBitsPixel;
  uint32_t bmBits;
} BITMAP;

typedef struct {
  uint32_t biSize;
  int32_t biWidth;
  int32_t biHeight;
  uint16_t biPlanes;
  uint16_t biBitCount;
  uint32_t biCompression;
  uint32_t biSizeImage;
  int32_t biXPelsPerMeter;
  int32_t biYPelsPerMeter;
  uint32_t biClrUsed;
  uint32_t biClrImportant;
} BITMAPINFOHEADER;

/* DIBSECTION: BITMAP + BITMAPINFOHEADER + colour masks + section info.
 * 84 bytes on 32-bit Windows. */
typedef struct {
  BITMAP dsBm;
  BITMAPINFOHEADER dsBmih;
  uint32_t dsBitfields[3];
  uint32_t dshSection;
  uint32_t dsOffset;
} DIBSECTION;

typedef struct {
  int32_t lfHeight;
  int32_t lfWidth;
  int32_t lfEscapement;
  int32_t lfOrientation;
  int32_t lfWeight;
  uint8_t lfItalic;
  uint8_t lfUnderline;
  uint8_t lfStrikeOut;
  uint8_t lfCharSet;
  uint8_t lfOutPrecision;
  uint8_t lfClipPrecision;
  uint8_t lfQuality;
  uint8_t lfPitchAndFamily;
  char lfFaceName[32];
} LOGFONTA32;

_Static_assert(sizeof(POINT) == 8, "POINT layout");
_Static_assert(sizeof(RECT) == 16, "RECT layout");
_Static_assert(sizeof(MSG) == 28, "MSG layout");
_Static_assert(sizeof(SIZE32) == 8, "SIZE layout");
_Static_assert(sizeof(MINMAXINFO) == 40, "MINMAXINFO layout");
_Static_assert(sizeof(WNDCLASSEXA) == 48, "WNDCLASSEXA layout");
_Static_assert(sizeof(CREATESTRUCTA) == 48, "CREATESTRUCTA layout");
_Static_assert(sizeof(BITMAP) == 24, "BITMAP layout");
_Static_assert(sizeof(BITMAPINFOHEADER) == 40, "BITMAPINFOHEADER layout");
_Static_assert(sizeof(DIBSECTION) == 84, "DIBSECTION layout");
_Static_assert(sizeof(LOGFONTA32) == 60, "LOGFONTA layout");

/* ── Host-side objects ─────────────────────────────────────────────────── */
struct sab_wndclass {
  bool used;
  uint32_t atom;
  char name[128];
  uint32_t wndproc;
  uint32_t hinstance;
  uint32_t style;
  uint32_t icon;
  uint32_t cursor;
  uint32_t background;
  int cls_extra, wnd_extra;
};

struct sab_window {
  bool used;
  uint32_t hwnd;
  uint32_t class_atom;
  uint32_t wndproc;
  uint32_t parent;
  uint32_t inst;
  uint32_t create_param;
  uint32_t style;
  uint32_t exstyle;
  char class_name[128];
  char title[256];
  int x, y;
  int width, height; /* client size in logical pixels */
  bool visible;
  bool is_main;
};

struct sab_icon {
  bool used;
  uint32_t handle;
  bool is_cursor;
};

struct gdi_font;
struct gdi_bitmap;

struct gdi_dc {
  bool used;
  uint32_t handle;
  uint32_t bitmap;
  uint32_t font;
  uint32_t text_color;
  uint32_t bk_color;
  int bk_mode; /* 1 = TRANSPARENT, 2 = OPAQUE */
  bool window_dc;
  bool ddraw_dc; /* stand-in for an IDirectDrawSurface7::GetDC handle */
};

struct gdi_bitmap {
  bool used;
  uint32_t handle;
  BITMAPINFOHEADER hdr;
  uint32_t masks[3];
  uint32_t bits_va;
  uint32_t bits_size;
  uint32_t pitch;
  bool is_dib_section;
  bool owns_bits;
};

/* ── Module-internal API shared by user32.c and friends ────────────────── */
extern SDL_Window* g_sab_sdl_window;
extern uint32_t g_sab_main_hwnd;
extern uint32_t g_sab_focus_hwnd;
extern bool g_sab_quit_pending;
extern int g_sab_cursor_x;
extern int g_sab_cursor_y;
extern const struct sab_export g_sab_user32_queue_exports[];
extern const size_t g_sab_user32_queue_export_count;

/* Window / class lookup. */
struct sab_window* sab_window_from_hwnd(uint32_t hwnd);
struct sab_wndclass* sab_class_from_name(const char* name);
struct sab_wndclass* sab_class_from_atom(uint32_t atom);
uint32_t sab_def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam);
uint32_t sab_send_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam);
void sab_window_client_size(const struct sab_window* w, int* cw, int* ch);
void sab_main_window_pixel_size(int* pw, int* ph);
void sab_logical_to_window(float lx, float ly, float* wx, float* wy);
void sab_window_to_logical(float wx, float wy, int* lx, int* ly);

/* Test hook: feeds one event through the same translation used by
 * sab_pump_events. SDL_PushEvent filters some window events, so window-state
 * tests use this directly. */
void sab_user32_inject_event(const SDL_Event* event);

/* Message queue (queue.c). */
void sab_queue_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam,
                       uint16_t ch);
void sab_queue_clear(void);

/* UTF-8 / code page helpers (user32.c). */
int sab_cp1252_to_utf8(const char* src, char* dst, size_t cap);
void sab_utf16_to_utf8(const uint16_t* src, int len, char* dst, size_t cap);

/* GDI object helpers shared with user32.c (gdi.c). */
uint32_t sab_gdi_create_window_dc(uint32_t hwnd);
int sab_gdi_release_dc(uint32_t hdc);
uint32_t sab_gdi_icon_alloc(bool is_cursor);
void sab_gdi_icon_free(uint32_t handle);
extern const struct sab_export g_sab_user32_gdi_exports[];
extern const size_t g_sab_user32_gdi_export_count;

/* Last key character produced by TranslateMessage's source message. */
extern bool g_sab_last_peek_valid;
extern uint32_t g_sab_last_peek_hwnd, g_sab_last_peek_msg;
extern uint32_t g_sab_last_peek_wparam, g_sab_last_peek_lparam;
extern uint16_t g_sab_last_peek_char;

#endif /* SAB_USER32_WIN32_H */
