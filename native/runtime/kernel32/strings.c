/* Code page conversion, locale mapping and string comparison. */
#include "internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <wchar.h>

/* Windows code page 1252 (undefined 0x81/0x8D/0x8F/0x90/0x9D map to the
 * matching C1 controls, as Windows does). */
static const uint16_t g_cp1252[256] = {
    0x0000, 0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006, 0x0007,
    0x0008, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x000F,
    0x0010, 0x0011, 0x0012, 0x0013, 0x0014, 0x0015, 0x0016, 0x0017,
    0x0018, 0x0019, 0x001A, 0x001B, 0x001C, 0x001D, 0x001E, 0x001F,
    0x0020, 0x0021, 0x0022, 0x0023, 0x0024, 0x0025, 0x0026, 0x0027,
    0x0028, 0x0029, 0x002A, 0x002B, 0x002C, 0x002D, 0x002E, 0x002F,
    0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037,
    0x0038, 0x0039, 0x003A, 0x003B, 0x003C, 0x003D, 0x003E, 0x003F,
    0x0040, 0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047,
    0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F,
    0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057,
    0x0058, 0x0059, 0x005A, 0x005B, 0x005C, 0x005D, 0x005E, 0x005F,
    0x0060, 0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067,
    0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F,
    0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077,
    0x0078, 0x0079, 0x007A, 0x007B, 0x007C, 0x007D, 0x007E, 0x007F,
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
    0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
    0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
    0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
    0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
    0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D7,
    0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7,
    0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
    0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF,
};

static const uint16_t g_cp437[256] = {
    0x0000, 0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006, 0x0007,
    0x0008, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x000F,
    0x0010, 0x0011, 0x0012, 0x0013, 0x0014, 0x0015, 0x0016, 0x0017,
    0x0018, 0x0019, 0x001A, 0x001B, 0x001C, 0x001D, 0x001E, 0x001F,
    0x0020, 0x0021, 0x0022, 0x0023, 0x0024, 0x0025, 0x0026, 0x0027,
    0x0028, 0x0029, 0x002A, 0x002B, 0x002C, 0x002D, 0x002E, 0x002F,
    0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037,
    0x0038, 0x0039, 0x003A, 0x003B, 0x003C, 0x003D, 0x003E, 0x003F,
    0x0040, 0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047,
    0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F,
    0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057,
    0x0058, 0x0059, 0x005A, 0x005B, 0x005C, 0x005D, 0x005E, 0x005F,
    0x0060, 0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067,
    0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F,
    0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077,
    0x0078, 0x0079, 0x007A, 0x007B, 0x007C, 0x007D, 0x007E, 0x007F,
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

uint32_t k32_cp1252_to_unicode(uint8_t ch) { return g_cp1252[ch]; }

bool k32_unicode_to_cp1252(uint32_t ch, uint8_t* out) {
  for (uint32_t i = 0; i < 256; ++i) {
    if (g_cp1252[i] == ch) {
      *out = (uint8_t)i;
      return true;
    }
  }
  return false;
}

uint32_t k32_cp437_to_unicode(uint8_t ch) { return g_cp437[ch]; }

bool k32_unicode_to_cp437(uint32_t ch, uint8_t* out) {
  for (uint32_t i = 0; i < 256; ++i) {
    if (g_cp437[i] == ch) {
      *out = (uint8_t)i;
      return true;
    }
  }
  return false;
}

bool k32_effective_codepage(uint32_t codepage, uint32_t* out) {
  switch (codepage) {
    case CP_ACP:
    case CP_THREAD_ACP: *out = 1252; return true;
    case CP_OEMCP: *out = 437; return true;
    case 437:
    case 1252:
    case CP_UTF8: *out = codepage; return true;
    default: return false;
  }
}

/* ── UTF-8 ────────────────────────────────────────────────────────────── */
static bool utf8_decode(const uint8_t* s, size_t len, size_t* used, uint32_t* out) {
  if (len == 0) return false;
  uint8_t c = s[0];
  if (c < 0x80) {
    *used = 1;
    *out = c;
    return true;
  }
  size_t n;
  uint32_t cp;
  if ((c & 0xE0) == 0xC0) {
    n = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    n = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    n = 4;
    cp = c & 0x07;
  } else {
    return false;
  }
  if (len < n) return false;
  for (size_t i = 1; i < n; ++i) {
    if ((s[i] & 0xC0) != 0x80) return false;
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  *used = n;
  *out = cp;
  return true;
}

static size_t utf8_encode(uint32_t cp, uint8_t* out) {
  if (cp < 0x80) {
    out[0] = (uint8_t)cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (uint8_t)(0xC0 | (cp >> 6));
    out[1] = (uint8_t)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (uint8_t)(0xE0 | (cp >> 12));
    out[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (uint8_t)(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = (uint8_t)(0xF0 | (cp >> 18));
  out[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
  out[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
  out[3] = (uint8_t)(0x80 | (cp & 0x3F));
  return 4;
}

/* ── MultiByteToWideChar / WideCharToMultiByte ────────────────────────── */
void k32_MultiByteToWideChar(void) {
  uint32_t codepage = ARG(0);
  uint32_t flags = ARG(1);
  uint32_t src = ARG(2);
  uint32_t src_bytes = ARG(3);
  uint32_t dest = ARG(4);
  uint32_t dest_chars = ARG(5);
  uint32_t cp;
  if (!k32_effective_codepage(codepage, &cp)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (src == 0 || src_bytes == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  bool nul = src_bytes == 0xFFFFFFFFu;
  if (nul) src_bytes = (uint32_t)strlen((const char*)SAB_G2H(src)) + 1;

  uint32_t need = 0;
  if (cp == CP_UTF8) {
    uint32_t i = 0;
    while (i < src_bytes) {
      size_t used;
      uint32_t ch;
      if (!utf8_decode((const uint8_t*)SAB_G2H(src) + i, src_bytes - i, &used, &ch)) {
        if (flags & MB_ERR_INVALID_CHARS) {
          k32_set_last_error(ERROR_NO_UNICODE_TRANSLATION);
          g_eax = 0;
          return;
        }
        used = 1;
        ch = 0xFFFD;
      }
      need += ch > 0xFFFF ? 2u : 1u;
      i += (uint32_t)used;
    }
  } else {
    need = src_bytes;
  }
  if (dest_chars == 0) {
    g_eax = need;
    return;
  }
  if (dest == 0 || dest_chars < need) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  uint32_t out = 0;
  if (cp == CP_UTF8) {
    uint32_t i = 0;
    while (i < src_bytes) {
      size_t used;
      uint32_t ch;
      if (!utf8_decode((const uint8_t*)SAB_G2H(src) + i, src_bytes - i, &used, &ch)) {
        used = 1;
        ch = 0xFFFD;
      }
      i += (uint32_t)used;
      if (ch > 0xFFFF) {
        ch -= 0x10000;
        sab_wr16(dest + out * 2u, (uint16_t)(0xD800 | (ch >> 10)));
        ++out;
        sab_wr16(dest + out * 2u, (uint16_t)(0xDC00 | (ch & 0x3FF)));
        ++out;
      } else {
        sab_wr16(dest + out * 2u, (uint16_t)ch);
        ++out;
      }
    }
  } else {
    const uint16_t* table = cp == 437 ? g_cp437 : g_cp1252;
    for (uint32_t i = 0; i < src_bytes; ++i) {
      sab_wr16(dest + i * 2u, table[sab_rd8(src + i)]);
    }
    out = src_bytes;
  }
  g_eax = out;
}

void k32_WideCharToMultiByte(void) {
  uint32_t codepage = ARG(0);
  uint32_t src = ARG(2);
  uint32_t src_chars = ARG(3);
  uint32_t dest = ARG(4);
  uint32_t dest_bytes = ARG(5);
  uint32_t default_char_va = ARG(6);
  uint32_t used_default_va = ARG(7);
  uint32_t cp;
  if (!k32_effective_codepage(codepage, &cp)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (src == 0 || src_chars == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  bool nul = src_chars == 0xFFFFFFFFu;
  if (nul) {
    uint32_t n = 0;
    while (sab_rd16(src + n * 2u) != 0) ++n;
    src_chars = n + 1;
  }
  uint8_t default_char = '?';
  if (default_char_va != 0) default_char = sab_rd8(default_char_va);
  bool used_default = false;
  uint32_t need = 0;
  for (uint32_t i = 0; i < src_chars; ++i) {
    uint32_t ch = sab_rd16(src + i * 2u);
    uint32_t point = ch;
    if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < src_chars) {
      uint32_t lo = sab_rd16(src + (i + 1) * 2u);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        point = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00);
        ++i;
      }
    }
    if (cp == CP_UTF8) {
      need += point < 0x80 ? 1u : (point < 0x800 ? 2u : (point < 0x10000 ? 3u : 4u));
    } else {
      uint8_t tmp;
      bool ok = cp == 437 ? k32_unicode_to_cp437(point, &tmp)
                          : k32_unicode_to_cp1252(point, &tmp);
      if (!ok) used_default = true;
      ++need;
    }
  }
  if (dest_bytes == 0) {
    if (used_default_va != 0) sab_wr32(used_default_va, used_default ? 1 : 0);
    g_eax = need;
    return;
  }
  if (dest == 0 || dest_bytes < need) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  used_default = false;
  uint32_t out = 0;
  for (uint32_t i = 0; i < src_chars; ++i) {
    uint32_t ch = sab_rd16(src + i * 2u);
    uint32_t point = ch;
    if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < src_chars) {
      uint32_t lo = sab_rd16(src + (i + 1) * 2u);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        point = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00);
        ++i;
      }
    }
    if (cp == CP_UTF8) {
      uint8_t tmp[4];
      size_t n = utf8_encode(point, tmp);
      for (size_t j = 0; j < n; ++j) sab_wr8(dest + out++, tmp[j]);
    } else {
      uint8_t tmp;
      bool ok = cp == 437 ? k32_unicode_to_cp437(point, &tmp)
                          : k32_unicode_to_cp1252(point, &tmp);
      if (!ok) {
        tmp = default_char;
        used_default = true;
      }
      sab_wr8(dest + out++, tmp);
    }
  }
  if (used_default_va != 0) sab_wr32(used_default_va, used_default ? 1 : 0);
  g_eax = out;
}

/* ── Code page info ───────────────────────────────────────────────────── */
void k32_GetACP(void) { g_eax = 1252; }

void k32_GetOEMCP(void) { g_eax = 437; }

void k32_GetCPInfo(void) {
  uint32_t codepage = ARG(0);
  uint32_t out = ARG(1);
  uint32_t cp;
  if (out == 0 || !k32_effective_codepage(codepage, &cp)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  memset(SAB_G2H(out), 0, 20);
  sab_wr32(out + 0, cp == CP_UTF8 ? 4u : 1u);
  sab_wr8(out + 4, '?');
  sab_wr8(out + 5, 0);
  g_eax = 1;
}

/* ── Character classification and case mapping ────────────────────────── */
static bool is_space_cp(uint32_t ch) {
  return ch == 0x20 || (ch >= 0x09 && ch <= 0x0D) || ch == 0xA0;
}

static bool is_alpha_cp(uint32_t ch) {
  if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) return true;
  if (ch == 0xAA || ch == 0xBA || ch == 0xB5) return true;
  if (ch >= 0xC0 && ch <= 0xFF && ch != 0xD7 && ch != 0xF7) return true;
  return false;
}

static bool is_upper_cp(uint32_t ch) {
  if (ch >= 'A' && ch <= 'Z') return true;
  if (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) return true;
  if (ch == 0x178) return true;
  return false;
}

static bool is_lower_cp(uint32_t ch) {
  if (ch >= 'a' && ch <= 'z') return true;
  if (ch == 0xDF || (ch >= 0xE0 && ch <= 0xFF && ch != 0xF7)) return true;
  if (ch == 0x192 || ch == 0x161 || ch == 0x17E || ch == 0x153) return true;
  return false;
}

static uint32_t lower_cp(uint32_t ch) {
  if (ch >= 'A' && ch <= 'Z') return ch + 32;
  if (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) return ch + 32;
  if (ch == 0x160) return 0x161;
  if (ch == 0x178) return 0xFF;
  if (ch == 0x17D) return 0x17E;
  if (ch == 0x152) return 0x153;
  return ch;
}

static uint32_t upper_cp(uint32_t ch) {
  if (ch >= 'a' && ch <= 'z') return ch - 32;
  if (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7) return ch - 32;
  if (ch == 0xFF) return 0x178;
  if (ch == 0x161) return 0x160;
  if (ch == 0x17E) return 0x17D;
  if (ch == 0x153) return 0x152;
  return ch;
}

static uint16_t ctype1(uint32_t ch) {
  uint16_t t = 0;
  if (is_upper_cp(ch)) t |= C1_UPPER;
  if (is_lower_cp(ch)) t |= C1_LOWER;
  if (ch >= '0' && ch <= '9') t |= C1_DIGIT;
  if (is_space_cp(ch)) t |= C1_SPACE;
  if (ch == 0x20) t |= C1_BLANK;
  if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F)) t |= C1_CNTRL;
  if ((ch >= 0x21 && ch <= 0x2F) || (ch >= 0x3A && ch <= 0x40) ||
      (ch >= 0x5B && ch <= 0x60) || (ch >= 0x7B && ch <= 0x7E) ||
      (ch >= 0xA1 && ch <= 0xBF && !is_alpha_cp(ch)) || ch == 0xD7 || ch == 0xF7) {
    t |= C1_PUNCT;
  }
  if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F') ||
      (ch >= 'a' && ch <= 'f')) {
    t |= C1_XDIGIT;
  }
  if (is_alpha_cp(ch)) t |= C1_ALPHA;
  return t;
}

static uint16_t ctype3(uint32_t ch) {
  return is_alpha_cp(ch) ? 0x8000u : 0u; /* C3_ALPHA */
}

static uint32_t lcmap_bytes(const uint8_t* src, uint32_t count, uint32_t flags,
                            uint8_t* dest) {
  bool upper = (flags & LCMAP_UPPERCASE) != 0;
  bool lower = (flags & LCMAP_LOWERCASE) != 0;
  uint32_t written = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t ch = g_cp1252[src[i]];
    if (upper) {
      ch = upper_cp(ch);
    } else if (lower) {
      ch = lower_cp(ch);
    }
    uint8_t b;
    if (!k32_unicode_to_cp1252(ch, &b)) b = src[i];
    if (dest != NULL) dest[i] = b;
    ++written;
  }
  return written;
}

void k32_LCMapStringA(void) {
  uint32_t flags = ARG(1);
  uint32_t src = ARG(2);
  uint32_t count = ARG(3);
  uint32_t dest = ARG(4);
  uint32_t dest_cap = ARG(5);
  if (src == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (count == 0xFFFFFFFFu) count = (uint32_t)strlen((const char*)SAB_G2H(src)) + 1;
  if (flags & LCMAP_SORTKEY) {
    uint32_t need = count + 1;
    if (dest_cap == 0) {
      g_eax = need;
      return;
    }
    if (dest == 0 || dest_cap < need) {
      k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
      g_eax = 0;
      return;
    }
    /* A stable, case-folded byte sort key is enough for the CRT. */
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t ch = lower_cp(g_cp1252[sab_rd8(src + i)]);
      uint8_t b;
      if (!k32_unicode_to_cp1252(ch, &b)) b = sab_rd8(src + i);
      sab_wr8(dest + i, b);
    }
    sab_wr8(dest + count, 0);
    g_eax = need;
    return;
  }
  uint32_t need = count;
  if (dest_cap == 0) {
    g_eax = need;
    return;
  }
  if (dest == 0 || dest_cap < need) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  uint8_t* tmp = malloc(count ? count : 1);
  if (tmp == NULL) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  lcmap_bytes((const uint8_t*)SAB_G2H(src), count, flags, tmp);
  memcpy(SAB_G2H(dest), tmp, count);
  free(tmp);
  g_eax = need;
}

void k32_LCMapStringW(void) {
  uint32_t flags = ARG(1);
  uint32_t src = ARG(2);
  uint32_t count = ARG(3);
  uint32_t dest = ARG(4);
  uint32_t dest_cap = ARG(5);
  if (src == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (count == 0xFFFFFFFFu) {
    uint32_t n = 0;
    while (sab_rd16(src + n * 2u) != 0) ++n;
    count = n + 1;
  }
  if (flags & LCMAP_SORTKEY) {
    uint32_t need = count * 3u + 1u;
    if (dest_cap == 0) {
      g_eax = need;
      return;
    }
    if (dest == 0 || dest_cap < need) {
      k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
      g_eax = 0;
      return;
    }
    uint32_t out = 0;
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t ch = lower_cp(sab_rd16(src + i * 2u));
      sab_wr8(dest + out++, (uint8_t)(ch >> 8));
      sab_wr8(dest + out++, (uint8_t)ch);
      if (ch != 0) sab_wr8(dest + out++, 0x01);
    }
    sab_wr8(dest + out, 0);
    g_eax = out + 1;
    return;
  }
  if (dest_cap == 0) {
    g_eax = count;
    return;
  }
  if (dest == 0 || dest_cap < count) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  bool upper = (flags & LCMAP_UPPERCASE) != 0;
  bool lower = (flags & LCMAP_LOWERCASE) != 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t ch = sab_rd16(src + i * 2u);
    if (upper) ch = upper_cp(ch);
    if (lower) ch = lower_cp(ch);
    sab_wr16(dest + i * 2u, (uint16_t)ch);
  }
  g_eax = count;
}

/* ── CompareString ────────────────────────────────────────────────────── */
static uint32_t compare_bytes(const uint8_t* a, uint32_t na, const uint8_t* b,
                              uint32_t nb, uint32_t flags) {
  uint32_t ia = 0, ib = 0;
  bool ignore_case = (flags & NORM_IGNORECASE) != 0;
  bool ignore_symbols = (flags & NORM_IGNORESYMBOLS) != 0;
  for (;;) {
    while (ia < na) {
      uint32_t ch = g_cp1252[a[ia]];
      if (ignore_symbols && (ctype1(ch) & (C1_PUNCT | C1_CNTRL)) != 0) {
        ++ia;
        continue;
      }
      break;
    }
    while (ib < nb) {
      uint32_t ch = g_cp1252[b[ib]];
      if (ignore_symbols && (ctype1(ch) & (C1_PUNCT | C1_CNTRL)) != 0) {
        ++ib;
        continue;
      }
      break;
    }
    if (ia >= na || ib >= nb) break;
    uint32_t ca = g_cp1252[a[ia]];
    uint32_t cb = g_cp1252[b[ib]];
    if (ignore_case) {
      ca = lower_cp(ca);
      cb = lower_cp(cb);
    }
    if (ca != cb) return ca < cb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    ++ia;
    ++ib;
  }
  if (ia == na && ib == nb) return CSTR_EQUAL;
  return ia == na ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}

static uint32_t compare_wide(const uint16_t* a, uint32_t na, const uint16_t* b,
                             uint32_t nb, uint32_t flags) {
  uint32_t ia = 0, ib = 0;
  bool ignore_case = (flags & NORM_IGNORECASE) != 0;
  bool ignore_symbols = (flags & NORM_IGNORESYMBOLS) != 0;
  for (;;) {
    while (ia < na) {
      uint32_t ch = a[ia];
      if (ignore_symbols && (ctype1(ch) & (C1_PUNCT | C1_CNTRL)) != 0) {
        ++ia;
        continue;
      }
      break;
    }
    while (ib < nb) {
      uint32_t ch = b[ib];
      if (ignore_symbols && (ctype1(ch) & (C1_PUNCT | C1_CNTRL)) != 0) {
        ++ib;
        continue;
      }
      break;
    }
    if (ia >= na || ib >= nb) break;
    uint32_t ca = a[ia];
    uint32_t cb = b[ib];
    if (ignore_case) {
      ca = lower_cp(ca);
      cb = lower_cp(cb);
    }
    if (ca != cb) return ca < cb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    ++ia;
    ++ib;
  }
  if (ia == na && ib == nb) return CSTR_EQUAL;
  return ia == na ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}

void k32_CompareStringA(void) {
  uint32_t flags = ARG(1);
  uint32_t s1 = ARG(2);
  uint32_t n1 = ARG(3);
  uint32_t s2 = ARG(4);
  uint32_t n2 = ARG(5);
  if (s1 == 0 || s2 == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (n1 == 0xFFFFFFFFu) n1 = (uint32_t)strlen((const char*)SAB_G2H(s1));
  if (n2 == 0xFFFFFFFFu) n2 = (uint32_t)strlen((const char*)SAB_G2H(s2));
  g_eax = compare_bytes((const uint8_t*)SAB_G2H(s1), n1, (const uint8_t*)SAB_G2H(s2),
                        n2, flags);
}

void k32_CompareStringW(void) {
  uint32_t flags = ARG(1);
  uint32_t s1 = ARG(2);
  uint32_t n1 = ARG(3);
  uint32_t s2 = ARG(4);
  uint32_t n2 = ARG(5);
  if (s1 == 0 || s2 == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint16_t* a = (uint16_t*)SAB_G2H(s1);
  uint16_t* b = (uint16_t*)SAB_G2H(s2);
  if (n1 == 0xFFFFFFFFu) {
    n1 = 0;
    while (a[n1] != 0) ++n1;
  }
  if (n2 == 0xFFFFFFFFu) {
    n2 = 0;
    while (b[n2] != 0) ++n2;
  }
  g_eax = compare_wide(a, n1, b, n2, flags);
}

/* ── GetStringType ────────────────────────────────────────────────────── */
static bool write_char_types(const uint32_t* chars, uint32_t count, uint32_t info_type,
                             uint32_t out) {
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t type;
    if (info_type == CT_CTYPE1) {
      type = ctype1(chars[i]);
    } else if (info_type == CT_CTYPE2) {
      type = is_space_cp(chars[i]) ? C2_WHITESPACE : C2_LEFTTORIGHT;
    } else if (info_type == CT_CTYPE3) {
      type = ctype3(chars[i]);
    } else {
      return false;
    }
    sab_wr16(out + i * 2u, type);
  }
  return true;
}

void k32_GetStringTypeA(void) {
  uint32_t info_type = ARG(1);
  uint32_t src = ARG(2);
  uint32_t count = ARG(3);
  uint32_t out = ARG(4);
  if (src == 0 || out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (count == 0xFFFFFFFFu) count = (uint32_t)strlen((const char*)SAB_G2H(src)) + 1;
  uint32_t* chars = malloc((count ? count : 1) * sizeof(uint32_t));
  if (chars == NULL) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  for (uint32_t i = 0; i < count; ++i) chars[i] = g_cp1252[sab_rd8(src + i)];
  bool ok = write_char_types(chars, count, info_type, out);
  free(chars);
  if (!ok) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  g_eax = 1;
}

/* GetStringTypeW(dwInfoType, lpSrcStr, cchSrc, lpCharType): unlike the A
 * version it has no locale parameter. */
void k32_GetStringTypeW(void) {
  uint32_t info_type = ARG(0);
  uint32_t src = ARG(1);
  uint32_t count = ARG(2);
  uint32_t out = ARG(3);
  if (src == 0 || out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (count == 0xFFFFFFFFu) {
    count = 0;
    while (sab_rd16(src + count * 2u) != 0) ++count;
    ++count;
  }
  uint32_t* chars = malloc((count ? count : 1) * sizeof(uint32_t));
  if (chars == NULL) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  for (uint32_t i = 0; i < count; ++i) chars[i] = sab_rd16(src + i * 2u);
  bool ok = write_char_types(chars, count, info_type, out);
  free(chars);
  if (!ok) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  g_eax = 1;
}
