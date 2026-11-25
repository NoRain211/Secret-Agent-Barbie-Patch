/* USER32 wsprintfA: cdecl varargs, so arg_bytes is 0 and arguments stay on
 * the guest stack. Implements the printf subset Windows' wsprintf supports
 * (no floating point, no %n). */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sab/guest.h"
#include "win32.h"

#define WSPRINTF_MAX 1024

static void append_char(char* out, int* len, int cap, char c) {
  if (*len < cap - 1) out[(*len)++] = c;
}

static void append_mem(char* out, int* len, int cap, const char* s, int n) {
  for (int i = 0; i < n; ++i) append_char(out, len, cap, s[i]);
}

static uint32_t read_arg(int index) { return ARG(index); }

static void format_uint(char* out, int* len, int cap, uint32_t value, unsigned base,
                        bool upper, bool negative, bool plus, bool space, bool alt,
                        int width, int precision, bool left, bool zero) {
  char digits[32];
  const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  int ndigits = 0;
  if (value == 0) {
    if (precision != 0) digits[ndigits++] = '0';
  } else {
    while (value) {
      digits[ndigits++] = alphabet[value % base];
      value /= base;
    }
  }
  while (ndigits < precision) digits[ndigits++] = '0';

  char prefix[3];
  int nprefix = 0;
  if (negative) prefix[nprefix++] = '-';
  else if (plus) prefix[nprefix++] = '+';
  else if (space) prefix[nprefix++] = ' ';
  if (alt) {
    if (base == 16) {
      prefix[nprefix++] = '0';
      prefix[nprefix++] = upper ? 'X' : 'x';
    } else if (base == 8 && (ndigits == 0 || digits[ndigits - 1] != '0')) {
      prefix[nprefix++] = '0';
    }
  }

  int total = ndigits + nprefix;
  int padding = width > total ? width - total : 0;
  if (!left) {
    if (zero && precision < 0) {
      append_mem(out, len, cap, prefix, nprefix);
      for (int i = 0; i < padding; ++i) append_char(out, len, cap, '0');
      for (int i = ndigits - 1; i >= 0; --i) append_char(out, len, cap, digits[i]);
      return;
    }
    for (int i = 0; i < padding; ++i) append_char(out, len, cap, ' ');
  }
  append_mem(out, len, cap, prefix, nprefix);
  for (int i = ndigits - 1; i >= 0; --i) append_char(out, len, cap, digits[i]);
  if (left) {
    for (int i = 0; i < padding; ++i) append_char(out, len, cap, ' ');
  }
}

static void api_wsprintf(void) {
  char out[WSPRINTF_MAX];
  int len = 0;
  out[0] = '\0';

  uint32_t out_va = ARG(0);
  uint32_t fmt_va = ARG(1);
  if (!out_va || !fmt_va) {
    g_eax = 0;
    return;
  }
  const char* fmt = (const char*)SAB_G2H(fmt_va);
  const char* out_guest = (const char*)SAB_G2H(out_va);
  int arg = 2;

  for (const char* p = fmt; *p; ++p) {
    if (*p != '%') {
      append_char(out, &len, WSPRINTF_MAX, *p);
      continue;
    }
    ++p;
    if (*p == '%') {
      append_char(out, &len, WSPRINTF_MAX, '%');
      continue;
    }
    bool left = false, plus = false, space = false, alt = false, zero = false;
    for (;; ++p) {
      if (*p == '-') left = true;
      else if (*p == '+') plus = true;
      else if (*p == ' ') space = true;
      else if (*p == '#') alt = true;
      else if (*p == '0') zero = true;
      else break;
    }
    int width = 0;
    while (*p >= '0' && *p <= '9') {
      width = width * 10 + (*p - '0');
      ++p;
    }
    int precision = -1;
    if (*p == '.') {
      ++p;
      precision = 0;
      while (*p >= '0' && *p <= '9') {
        precision = precision * 10 + (*p - '0');
        ++p;
      }
    }
    /* Length modifiers: wsprintf is 32-bit; accept and ignore them. */
    for (;;) {
      if (*p == 'l' || *p == 'L' || *p == 'h' || *p == 'w') {
        ++p;
      } else if (*p == 'I' && p[1] == '6' && p[2] == '4') {
        p += 3;
      } else if (*p == 'I' && p[1] == '3' && p[2] == '2') {
        p += 3;
      } else {
        break;
      }
    }
    char spec = *p;
    if (!spec) break;

    switch (spec) {
      case 'd':
      case 'i': {
        int32_t v = (int32_t)read_arg(arg++);
        bool neg = v < 0;
        uint32_t uv = neg ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
        format_uint(out, &len, WSPRINTF_MAX, uv, 10, false, neg, plus, space, false,
                    width, precision, left, zero);
        break;
      }
      case 'u':
        format_uint(out, &len, WSPRINTF_MAX, read_arg(arg++), 10, false, false, plus,
                    space, false, width, precision, left, zero);
        break;
      case 'x':
      case 'X':
        format_uint(out, &len, WSPRINTF_MAX, read_arg(arg++), 16, spec == 'X', false,
                    plus, space, alt, width, precision, left, zero);
        break;
      case 'o':
        format_uint(out, &len, WSPRINTF_MAX, read_arg(arg++), 8, false, false, plus,
                    space, alt, width, precision, left, zero);
        break;
      case 'p':
        format_uint(out, &len, WSPRINTF_MAX, read_arg(arg++), 16, false, false, false,
                    false, true, width ? width : 8, precision, left, true);
        break;
      case 'c': {
        char c = (char)read_arg(arg++);
        if (!left) for (int i = 1; i < width; ++i) append_char(out, &len, WSPRINTF_MAX, ' ');
        append_char(out, &len, WSPRINTF_MAX, c);
        if (left) for (int i = 1; i < width; ++i) append_char(out, &len, WSPRINTF_MAX, ' ');
        break;
      }
      case 's': {
        uint32_t s_va = read_arg(arg++);
        const char* s = (const char*)SAB_PTR(s_va);
        if (!s) s = "(null)";
        int n = 0;
        while (s[n] && (precision < 0 || n < precision)) ++n;
        if (!left) for (int i = n; i < width; ++i) append_char(out, &len, WSPRINTF_MAX, ' ');
        append_mem(out, &len, WSPRINTF_MAX, s, n);
        if (left) for (int i = n; i < width; ++i) append_char(out, &len, WSPRINTF_MAX, ' ');
        break;
      }
      default:
        append_char(out, &len, WSPRINTF_MAX, '%');
        if (width) {
          char wbuf[16];
          int wn = 0;
          int v = width;
          while (v) {
            wbuf[wn++] = (char)('0' + v % 10);
            v /= 10;
          }
          for (int i = wn - 1; i >= 0; --i) append_char(out, &len, WSPRINTF_MAX, wbuf[i]);
        }
        append_char(out, &len, WSPRINTF_MAX, spec);
        break;
    }
  }
  out[len] = '\0';
  memcpy((void*)out_guest, out, (size_t)len + 1);
  g_eax = (uint32_t)len;
}

const struct sab_export g_sab_user32_extra_exports[] = {
    {"USER32.DLL", "wsprintfA", 0, api_wsprintf, 0},
};
const size_t g_sab_user32_extra_export_count =
    sizeof(g_sab_user32_extra_exports) / sizeof(g_sab_user32_extra_exports[0]);
