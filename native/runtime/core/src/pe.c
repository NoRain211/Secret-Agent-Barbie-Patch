/* PE32 image loader and import binding. */
#include "internal.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRED_IMAGE_BASE 0x00400000u
#define PE_PAGE 4096u
#define MAX_SECTIONS 96u
#define MAX_IMPORTS 4096u
#define MAX_IMPORT_DLLS 64u

#define IMAGE_SCN_MEM_EXECUTE 0x20000000u
#define IMAGE_SCN_MEM_READ 0x40000000u
#define IMAGE_SCN_MEM_WRITE 0x80000000u

#define PAGE_READ 1u
#define PAGE_WRITE 2u
#define PAGE_EXEC 4u

static pthread_mutex_t g_pe_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_image_loaded;
static uint32_t g_image_base = REQUIRED_IMAGE_BASE;
static uint32_t g_image_size;
static uint32_t g_entry_va;
static uint32_t g_text_base;
static uint32_t g_text_size;
static char* g_source_name;
static char* g_game_dir;
static char* g_exe_path;

static struct sab_core_section* g_sections;
static size_t g_section_count;
static size_t g_section_capacity;
static struct sab_core_import* g_imports;
static size_t g_import_count;
static size_t g_import_capacity;

static uint8_t* g_page_final;   /* protection after import binding */
static uint8_t* g_page_load;    /* protection at load (IAT writable) */
static size_t g_page_count;

static uint16_t rd16(const uint8_t* p) {
  uint16_t v;
  memcpy(&v, p, 2);
  return v;
}

static uint32_t rd32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

static void set_error(char* error, size_t error_size, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));

static void set_error(char* error, size_t error_size, const char* fmt, ...) {
  if (error == NULL || error_size == 0) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(error, error_size, fmt, ap);
  va_end(ap);
}

static const char* guest_string(uint32_t rva, char* buffer, size_t buffer_size) {
  if (rva >= g_image_size) return NULL;
  uint32_t va = g_image_base + rva;
  size_t written = 0;
  while (rva + written < g_image_size && written + 1 < buffer_size) {
    char c = (char)sab_rd8(va + (uint32_t)written);
    buffer[written++] = c;
    if (c == '\0') return buffer;
  }
  buffer[buffer_size - 1] = '\0';
  return NULL;
}

static uint8_t protection_value(uint8_t flags) {
  bool write = (flags & PAGE_WRITE) != 0;
  bool exec = (flags & PAGE_EXEC) != 0;
  if (exec) {
    return write ? SAB_PAGE_EXECUTE_READWRITE : SAB_PAGE_EXECUTE_READ;
  }
  if (write) return SAB_PAGE_READWRITE;
  return SAB_PAGE_READONLY;
}

static void apply_page_protections(const uint8_t* pages, uint32_t base,
                                   size_t count) {
  size_t i = 0;
  while (i < count) {
    size_t start = i;
    uint8_t flags = pages[i];
    while (i + 1 < count && pages[i + 1] == flags) ++i;
    uint32_t va = base + (uint32_t)(start * PE_PAGE);
    uint32_t size = (uint32_t)((i - start + 1) * PE_PAGE);
    if (flags == 0) {
      (void)sab_core_mem_protect(va, size, SAB_PAGE_NOACCESS);
    } else {
      (void)sab_core_mem_protect(va, size, protection_value(flags));
    }
    ++i;
  }
}

static void free_image_state_locked(void) {
  free(g_sections);
  g_sections = NULL;
  g_section_count = 0;
  g_section_capacity = 0;
  for (size_t i = 0; i < g_import_count; ++i) {
    free((void*)g_imports[i].dll);
    free((void*)g_imports[i].name);
  }
  free(g_imports);
  g_imports = NULL;
  g_import_count = 0;
  g_import_capacity = 0;
  free(g_page_final);
  g_page_final = NULL;
  free(g_page_load);
  g_page_load = NULL;
  g_page_count = 0;
  free(g_source_name);
  g_source_name = NULL;
  g_image_loaded = false;
  g_image_size = 0;
  g_entry_va = 0;
  g_text_base = 0;
  g_text_size = 0;
}

static bool add_section_locked(const char* name, uint32_t va, uint32_t vsize,
                               uint32_t raw_size, uint32_t chars) {
  if (g_section_count == g_section_capacity) {
    size_t cap = g_section_capacity ? g_section_capacity * 2 : 16;
    struct sab_core_section* p = realloc(g_sections, cap * sizeof(*p));
    if (p == NULL) return false;
    g_sections = p;
    g_section_capacity = cap;
  }
  struct sab_core_section* s = &g_sections[g_section_count++];
  memset(s, 0, sizeof(*s));
  memcpy(s->name, name, strnlen(name, sizeof(s->name) - 1)); /* zeroed above */
  s->va = va;
  s->vsize = vsize;
  s->raw_size = raw_size;
  s->characteristics = chars;
  return true;
}

static bool add_import_locked(const char* dll, const char* name, uint16_t ordinal,
                              uint32_t slot_va) {
  if (g_import_count >= MAX_IMPORTS) return false;
  if (g_import_count == g_import_capacity) {
    size_t cap = g_import_capacity ? g_import_capacity * 2 : 64;
    if (cap > MAX_IMPORTS) cap = MAX_IMPORTS;
    struct sab_core_import* p = realloc(g_imports, cap * sizeof(*p));
    if (p == NULL) return false;
    g_imports = p;
    g_import_capacity = cap;
  }
  struct sab_core_import* imp = &g_imports[g_import_count++];
  imp->dll = sab_core_strdup(dll);
  imp->name = name ? sab_core_strdup(name) : NULL;
  imp->ordinal = ordinal;
  imp->slot_va = slot_va;
  imp->bound_va = 0;
  imp->bound = false;
  return true;
}

bool sab_core_load_image(const uint8_t* data, size_t size, const char* source_name,
                         char* error, size_t error_size) {
  if (error != NULL && error_size != 0) error[0] = '\0';
  if (data == NULL || size < 0x40 || data[0] != 'M' || data[1] != 'Z') {
    set_error(error, error_size, "not a DOS/PE image");
    return false;
  }
  if (g_mem == NULL) {
    set_error(error, error_size, "guest memory is not initialized");
    return false;
  }
  uint32_t pe_off = rd32(data + 0x3c);
  if ((uint64_t)pe_off + 24 > size || rd32(data + pe_off) != 0x00004550u) {
    set_error(error, error_size, "missing PE signature at e_lfanew 0x%x", pe_off);
    return false;
  }
  uint16_t machine = rd16(data + pe_off + 4);
  uint16_t section_count = rd16(data + pe_off + 6);
  uint16_t opt_size = rd16(data + pe_off + 20);
  if (machine != 0x014c) {
    set_error(error, error_size, "machine 0x%04x is not i386", machine);
    return false;
  }
  if (section_count == 0 || section_count > MAX_SECTIONS) {
    set_error(error, error_size, "unsupported section count %u", section_count);
    return false;
  }
  size_t opt = (size_t)pe_off + 24;
  if (opt_size < 96 || opt + opt_size > size) {
    set_error(error, error_size, "truncated optional header");
    return false;
  }
  {
    uint32_t nrva = rd32(data + opt + 92);
    if (nrva > 16) nrva = 16;
    if ((uint64_t)opt_size < 96 + (uint64_t)nrva * 8) {
      set_error(error, error_size, "optional header is too short for its directories");
      return false;
    }
  }
  if (rd16(data + opt) != 0x010b) {
    set_error(error, error_size, "optional header magic 0x%04x is not PE32",
              rd16(data + opt));
    return false;
  }
  uint32_t image_base = rd32(data + opt + 28);
  if (image_base != REQUIRED_IMAGE_BASE) {
    set_error(error, error_size, "image base 0x%08x is not 0x00400000", image_base);
    return false;
  }
  uint32_t size_image = rd32(data + opt + 56);
  uint32_t size_headers = rd32(data + opt + 60);
  uint32_t entry_rva = rd32(data + opt + 16);
  if (size_image == 0 || size_image > SAB_STACK_BASE - REQUIRED_IMAGE_BASE) {
    set_error(error, error_size, "invalid SizeOfImage 0x%x", size_image);
    return false;
  }
  if (size_headers < 0x40 || size_headers > size || size_headers > size_image) {
    set_error(error, error_size, "invalid SizeOfHeaders 0x%x", size_headers);
    return false;
  }
  if (entry_rva >= size_image) {
    set_error(error, error_size, "entry point RVA 0x%x is outside the image",
              entry_rva);
    return false;
  }
  size_t section_table = opt + opt_size;
  if (section_table + (size_t)section_count * 40 > size) {
    set_error(error, error_size, "truncated section table");
    return false;
  }

  /* Validate every section before touching guest memory. */
  struct {
    char name[9];
    uint32_t rva, vsize, raw_size, raw_off, chars;
  } local[MAX_SECTIONS];
  for (uint16_t i = 0; i < section_count; ++i) {
    const uint8_t* sh = data + section_table + (size_t)i * 40;
    memcpy(local[i].name, sh, 8);
    local[i].name[8] = '\0';
    local[i].vsize = rd32(sh + 8);
    local[i].rva = rd32(sh + 12);
    local[i].raw_size = rd32(sh + 16);
    local[i].raw_off = rd32(sh + 20);
    local[i].chars = rd32(sh + 36);
    uint32_t mapped = local[i].vsize > local[i].raw_size ? local[i].vsize
                                                         : local[i].raw_size;
    if ((uint64_t)local[i].rva + mapped > size_image) {
      set_error(error, error_size, "section %s exceeds SizeOfImage", local[i].name);
      return false;
    }
    if (local[i].raw_size != 0 &&
        (uint64_t)local[i].raw_off + local[i].raw_size > size) {
      set_error(error, error_size, "section %s raw data is truncated", local[i].name);
      return false;
    }
    if (local[i].raw_size != 0 && local[i].raw_off < size_headers) {
      set_error(error, error_size, "section %s raw data overlaps the PE headers",
                local[i].name);
      return false;
    }
    if (mapped != 0 && local[i].rva < size_headers) {
      set_error(error, error_size, "section %s overlaps the PE headers",
                local[i].name);
      return false;
    }
    for (uint16_t j = 0; j < i; ++j) {
      uint32_t other = local[j].vsize > local[j].raw_size ? local[j].vsize
                                                          : local[j].raw_size;
      if (mapped != 0 && other != 0 &&
          local[i].rva < (uint64_t)local[j].rva + other &&
          local[j].rva < (uint64_t)local[i].rva + mapped) {
        set_error(error, error_size, "sections %s and %s overlap", local[j].name,
                  local[i].name);
        return false;
      }
    }
  }

  uint32_t iat_rva = 0, iat_size = 0;
  {
    uint32_t count = rd32(data + opt + 92);
    if (count > 16) count = 16;
    if (count > 12) {
      iat_rva = rd32(data + opt + 96 + 12 * 8);
      iat_size = rd32(data + opt + 96 + 12 * 8 + 4);
    }
  }
  if ((uint64_t)iat_rva + iat_size > size_image) {
    set_error(error, error_size, "IAT directory is outside the image");
    return false;
  }

  uint32_t map_size = (uint32_t)(((uint64_t)size_image + PE_PAGE - 1) &
                                 ~((uint64_t)PE_PAGE - 1));
  size_t pages = (map_size + PE_PAGE - 1) / PE_PAGE;
  uint8_t* final_flags = calloc(pages, 1);
  uint8_t* load_flags = calloc(pages, 1);
  if (final_flags == NULL || load_flags == NULL) {
    free(final_flags);
    free(load_flags);
    set_error(error, error_size, "out of memory building page map");
    return false;
  }
  size_t header_pages = (size_headers + PE_PAGE - 1) / PE_PAGE;
  for (size_t i = 0; i < header_pages && i < pages; ++i) {
    final_flags[i] |= PAGE_READ;
  }
  for (uint16_t i = 0; i < section_count; ++i) {
    uint32_t mapped = local[i].vsize > local[i].raw_size ? local[i].vsize
                                                         : local[i].raw_size;
    if (mapped == 0) continue;
    uint32_t first = local[i].rva / PE_PAGE;
    uint32_t last = (local[i].rva + mapped - 1) / PE_PAGE;
    uint8_t flags = PAGE_READ;
    if ((local[i].chars & IMAGE_SCN_MEM_WRITE) != 0) flags |= PAGE_WRITE;
    if ((local[i].chars & IMAGE_SCN_MEM_EXECUTE) != 0) flags |= PAGE_EXEC;
    for (uint32_t p = first; p <= last && p < pages; ++p) {
      final_flags[p] |= flags;
    }
  }
  memcpy(load_flags, final_flags, pages);
  if (iat_size != 0) {
    uint32_t first = iat_rva / PE_PAGE;
    uint32_t last = (iat_rva + iat_size - 1) / PE_PAGE;
    for (uint32_t p = first; p <= last && p < pages; ++p) {
      load_flags[p] |= PAGE_WRITE;
    }
  }

  if (!sab_core_mem_commit(REQUIRED_IMAGE_BASE, map_size, SAB_PAGE_READWRITE)) {
    free(final_flags);
    free(load_flags);
    set_error(error, error_size, "cannot commit guest memory for the image");
    return false;
  }
  memset(g_mem + REQUIRED_IMAGE_BASE, 0, map_size);
  memcpy(g_mem + REQUIRED_IMAGE_BASE, data, size_headers);
  for (uint16_t i = 0; i < section_count; ++i) {
    if (local[i].raw_size != 0) {
      memcpy(g_mem + REQUIRED_IMAGE_BASE + local[i].rva, data + local[i].raw_off,
             local[i].raw_size);
    }
  }

  /* Relocations are only needed when the image is not at its preferred base.
   * The loader always maps at 0x400000, so delta is zero. */
  uint32_t delta = 0;
  if (delta != 0) {
    uint32_t reloc_rva = 0, reloc_size = 0;
    uint32_t count = rd32(data + opt + 92);
    if (count > 16) count = 16;
    if (count > 5) {
      reloc_rva = rd32(data + opt + 96 + 5 * 8);
      reloc_size = rd32(data + opt + 96 + 5 * 8 + 4);
    }
    if (reloc_size != 0 && (uint64_t)reloc_rva + reloc_size <= size_image) {
      uint32_t off = reloc_rva;
      uint32_t end = reloc_rva + reloc_size;
      while (off + 8 <= end) {
        uint32_t page = sab_rd32(image_base + off);
        uint32_t block_size = sab_rd32(image_base + off + 4);
        if (block_size < 8 || off + block_size > end) break;
        for (uint32_t e = 8; e + 2 <= block_size; e += 2) {
          uint16_t entry = sab_rd16(image_base + off + e);
          uint32_t type = entry >> 12;
          uint32_t addr = image_base + page + (entry & 0xfff);
          if (type == 3) {
            sab_wr32(addr, sab_rd32(addr) + delta);
          } else if (type != 0) {
            sab_log("PE: ignoring relocation type %u at 0x%08x", type, addr);
          }
        }
        off += block_size;
      }
    }
  }

  pthread_mutex_lock(&g_pe_lock);
  free_image_state_locked();
  g_image_base = image_base;
  g_image_size = size_image;
  g_entry_va = image_base + entry_rva;
  g_page_final = final_flags;
  g_page_load = load_flags;
  g_page_count = pages;
  g_source_name = sab_core_strdup(source_name ? source_name : "<image>");

  for (uint16_t i = 0; i < section_count; ++i) {
    if (!add_section_locked(local[i].name, image_base + local[i].rva,
                            local[i].vsize, local[i].raw_size, local[i].chars)) {
      free_image_state_locked();
      pthread_mutex_unlock(&g_pe_lock);
      set_error(error, error_size, "out of memory recording sections");
      return false;
    }
    if ((local[i].chars & IMAGE_SCN_MEM_EXECUTE) != 0) {
      uint32_t mapped = local[i].vsize > local[i].raw_size ? local[i].vsize
                                                           : local[i].raw_size;
      uint32_t va = image_base + local[i].rva;
      if (g_text_base == 0 || va < g_text_base) g_text_base = va;
      uint32_t text_end = va + mapped;
      if (text_end > g_text_base + g_text_size) {
        g_text_size = text_end - g_text_base;
      }
    }
  }

  /* Parse the import descriptors out of the mapped image. */
  {
    uint32_t imp_rva = 0, imp_size = 0;
    uint32_t count = rd32(data + opt + 92);
    if (count > 16) count = 16;
    if (count > 1) {
      imp_rva = rd32(data + opt + 96 + 8);
      imp_size = rd32(data + opt + 96 + 12);
    }
    if (imp_size != 0) {
      if ((uint64_t)imp_rva + imp_size > size_image) {
        free_image_state_locked();
        pthread_mutex_unlock(&g_pe_lock);
        set_error(error, error_size, "import directory is outside the image");
        return false;
      }
      char dll[256];
      char func[256];
      uint32_t dll_count = 0;
      uint32_t off = imp_rva;
      while (off + 20 <= imp_rva + imp_size && dll_count < MAX_IMPORT_DLLS) {
        uint32_t oft = sab_rd32(image_base + off);
        uint32_t name_rva = sab_rd32(image_base + off + 12);
        uint32_t ft = sab_rd32(image_base + off + 16);
        if (oft == 0 && name_rva == 0 && ft == 0) break;
        const char* dll_name = guest_string(name_rva, dll, sizeof(dll));
        if (dll_name == NULL) {
          free_image_state_locked();
          pthread_mutex_unlock(&g_pe_lock);
          set_error(error, error_size, "invalid import DLL name RVA 0x%x", name_rva);
          return false;
        }
        uint32_t thunk_rva = oft != 0 ? oft : ft;
        if (ft == 0 || (uint64_t)ft >= size_image) {
          free_image_state_locked();
          pthread_mutex_unlock(&g_pe_lock);
          set_error(error, error_size, "invalid import IAT RVA 0x%x", ft);
          return false;
        }
        if (thunk_rva == 0 || (uint64_t)thunk_rva >= size_image) {
          free_image_state_locked();
          pthread_mutex_unlock(&g_pe_lock);
          set_error(error, error_size, "invalid import thunk RVA 0x%x", thunk_rva);
          return false;
        }
        for (uint32_t j = 0;; ++j) {
          uint64_t thunk_off = (uint64_t)thunk_rva + (uint64_t)j * 4;
          uint64_t slot_off = (uint64_t)ft + (uint64_t)j * 4;
          if (thunk_off + 4 > size_image || slot_off + 4 > size_image) {
            free_image_state_locked();
            pthread_mutex_unlock(&g_pe_lock);
            set_error(error, error_size, "import thunk table runs past the image");
            return false;
          }
          uint32_t value = sab_rd32(image_base + (uint32_t)thunk_off);
          if (value == 0) break;
          if (value & 0x80000000u) {
            if (!add_import_locked(dll_name, NULL, (uint16_t)(value & 0xffff),
                                   image_base + (uint32_t)slot_off)) {
              free_image_state_locked();
              pthread_mutex_unlock(&g_pe_lock);
              set_error(error, error_size, "too many imports");
              return false;
            }
          } else {
            uint32_t hint_rva = value & 0x7fffffffu;
            if (hint_rva + 2u >= size_image) {
              free_image_state_locked();
              pthread_mutex_unlock(&g_pe_lock);
              set_error(error, error_size, "invalid import name RVA 0x%x", hint_rva);
              return false;
            }
            const char* fname = guest_string(hint_rva + 2, func, sizeof(func));
            if (fname == NULL) {
              free_image_state_locked();
              pthread_mutex_unlock(&g_pe_lock);
              set_error(error, error_size, "invalid import name RVA 0x%x", hint_rva);
              return false;
            }
            if (!add_import_locked(dll_name, fname, 0,
                                   image_base + (uint32_t)slot_off)) {
              free_image_state_locked();
              pthread_mutex_unlock(&g_pe_lock);
              set_error(error, error_size, "too many imports");
              return false;
            }
          }
        }
        ++dll_count;
        off += 20;
      }
    }
  }

  g_image_loaded = true;
  apply_page_protections(load_flags, image_base, pages);
  pthread_mutex_unlock(&g_pe_lock);
  return true;
}

bool sab_core_load_image_file(const char* path, char* error, size_t error_size) {
  if (path == NULL) {
    set_error(error, error_size, "no image path");
    return false;
  }
  FILE* f = fopen(path, "rb");
  if (f == NULL) {
    set_error(error, error_size, "cannot open %s: %s", path, strerror(errno));
    return false;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    set_error(error, error_size, "cannot seek %s", path);
    return false;
  }
  long length = ftell(f);
  if (length <= 0 || length > (long)(256u << 20)) {
    fclose(f);
    set_error(error, error_size, "invalid file size for %s", path);
    return false;
  }
  if (fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    set_error(error, error_size, "cannot rewind %s", path);
    return false;
  }
  uint8_t* buffer = malloc((size_t)length);
  if (buffer == NULL) {
    fclose(f);
    set_error(error, error_size, "out of memory reading %s", path);
    return false;
  }
  size_t got = fread(buffer, 1, (size_t)length, f);
  fclose(f);
  if (got != (size_t)length) {
    free(buffer);
    set_error(error, error_size, "short read from %s", path);
    return false;
  }
  bool ok = sab_core_load_image(buffer, got, path, error, error_size);
  free(buffer);
  return ok;
}

bool sab_core_load_game(const char* game_dir, char* error, size_t error_size) {
  if (game_dir == NULL || game_dir[0] == '\0') {
    set_error(error, error_size, "no game directory");
    return false;
  }
  size_t dirlen = strlen(game_dir);
  size_t pathlen = dirlen + sizeof("/SecretAgent.exe") + 2;
  char* path = malloc(pathlen);
  if (path == NULL) {
    set_error(error, error_size, "out of memory building the game path");
    return false;
  }
  snprintf(path, pathlen, "%s%sSecretAgent.exe", game_dir,
           (dirlen > 0 && game_dir[dirlen - 1] == '/') ? "" : "/");
  bool ok = sab_core_load_image_file(path, error, error_size);
  if (ok) {
    pthread_mutex_lock(&g_pe_lock);
    free(g_game_dir);
    free(g_exe_path);
    g_game_dir = sab_core_strdup(game_dir);
    g_exe_path = sab_core_strdup(path);
    pthread_mutex_unlock(&g_pe_lock);
  }
  free(path);
  return ok;
}

const char* sab_core_game_dir(void) {
  pthread_mutex_lock(&g_pe_lock);
  const char* p = g_game_dir;
  pthread_mutex_unlock(&g_pe_lock);
  return p;
}

const char* sab_core_exe_path(void) {
  pthread_mutex_lock(&g_pe_lock);
  const char* p = g_exe_path;
  pthread_mutex_unlock(&g_pe_lock);
  return p;
}

const char* sab_core_image_source(void) {
  pthread_mutex_lock(&g_pe_lock);
  const char* p = g_source_name;
  pthread_mutex_unlock(&g_pe_lock);
  return p;
}

uint32_t sab_core_image_base(void) {
  pthread_mutex_lock(&g_pe_lock);
  uint32_t v = g_image_base;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

uint32_t sab_core_image_size(void) {
  pthread_mutex_lock(&g_pe_lock);
  uint32_t v = g_image_size;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

uint32_t sab_core_entry_va(void) {
  pthread_mutex_lock(&g_pe_lock);
  uint32_t v = g_entry_va;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

uint32_t sab_core_text_base(void) {
  pthread_mutex_lock(&g_pe_lock);
  uint32_t v = g_text_base;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

uint32_t sab_core_text_size(void) {
  pthread_mutex_lock(&g_pe_lock);
  uint32_t v = g_text_size;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

bool sab_core_va_is_code(uint32_t va) {
  pthread_mutex_lock(&g_pe_lock);
  bool loaded = g_image_loaded;
  bool in = g_text_size != 0 && va >= g_text_base && va < g_text_base + g_text_size;
  pthread_mutex_unlock(&g_pe_lock);
  if (loaded) return in;
  /* Before a PE is loaded (unit tests), accept the conventional .text
   * window so fatal/SEH diagnostics remain useful. */
  return va >= 0x00401000u && va < 0x00600000u;
}

size_t sab_core_section_count(void) {
  pthread_mutex_lock(&g_pe_lock);
  size_t v = g_section_count;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

const struct sab_core_section* sab_core_section_at(size_t index) {
  pthread_mutex_lock(&g_pe_lock);
  const struct sab_core_section* p =
      index < g_section_count ? &g_sections[index] : NULL;
  pthread_mutex_unlock(&g_pe_lock);
  return p;
}

size_t sab_core_import_count(void) {
  pthread_mutex_lock(&g_pe_lock);
  size_t v = g_import_count;
  pthread_mutex_unlock(&g_pe_lock);
  return v;
}

const struct sab_core_import* sab_core_import_at(size_t index) {
  pthread_mutex_lock(&g_pe_lock);
  const struct sab_core_import* p = index < g_import_count ? &g_imports[index] : NULL;
  pthread_mutex_unlock(&g_pe_lock);
  return p;
}

static void unimplemented_import_bridge(void) {
  const char* name = sab_core_current_host_fn_name();
  char what[256];
  snprintf(what, sizeof(what), "import %s", name ? name : "<unknown>");
  sab_unimplemented(what);
  g_eax = 0;
}

bool sab_core_bind_imports(void) {
  pthread_mutex_lock(&g_pe_lock);
  if (!g_image_loaded) {
    pthread_mutex_unlock(&g_pe_lock);
    sab_log("PE: cannot bind imports before loading an image");
    return false;
  }
  size_t bound_count = 0;
  size_t unbound_count = 0;
  /* A previous bind may have restored the final (read-only) IAT pages.  Make
   * the whole load map writable again before touching the slots. */
  if (g_page_load != NULL) {
    apply_page_protections(g_page_load, g_image_base, g_page_count);
  }
  for (size_t i = 0; i < g_import_count; ++i) {
    struct sab_core_import* imp = &g_imports[i];
    uint32_t va = sab_lookup_export(imp->dll, imp->name, imp->ordinal);
    bool bound = va != 0;
    if (!bound) {
      char debug[256];
      if (imp->name != NULL) {
        snprintf(debug, sizeof(debug), "%s!%s", imp->dll, imp->name);
      } else {
        snprintf(debug, sizeof(debug), "%s!#%u", imp->dll, (unsigned)imp->ordinal);
      }
      va = sab_register_host_fn(debug, unimplemented_import_bridge, 0);
      if (va == 0) {
        pthread_mutex_unlock(&g_pe_lock);
        sab_log("PE: out of host-function slots while stubbing %s", debug);
        return false;
      }
      ++unbound_count;
    } else {
      ++bound_count;
    }
    imp->bound = bound;
    imp->bound_va = va;
    /* Be robust against a missing/wrong IAT data directory entry: make the
     * slot's page writable for the write, then restore final protections. */
    (void)sab_core_mem_protect(imp->slot_va & ~(PE_PAGE - 1u), PE_PAGE,
                               SAB_PAGE_READWRITE);
    sab_wr32(imp->slot_va, va);
  }
  if (g_page_final != NULL) {
    apply_page_protections(g_page_final, g_image_base, g_page_count);
  }

  sab_log("PE: %zu imports: %zu bound, %zu unbound", g_import_count, bound_count,
          unbound_count);
  for (size_t i = 0; i < g_import_count; ++i) {
    const struct sab_core_import* imp = g_imports + i;
    if (imp->bound) continue;
    if (imp->name != NULL) {
      sab_log("PE: unbound import %s!%s (stub 0x%08x)", imp->dll, imp->name,
              imp->bound_va);
    } else {
      sab_log("PE: unbound import %s!#%u (stub 0x%08x)", imp->dll,
              (unsigned)imp->ordinal, imp->bound_va);
    }
  }
  pthread_mutex_unlock(&g_pe_lock);
  return true;
}
