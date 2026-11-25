/* ADVAPI32 registry: the Gigawatt Studios install values. */
#include "internal.h"

#define HKEY_CLASSES_ROOT 0x80000000u
#define HKEY_CURRENT_USER 0x80000001u
#define HKEY_LOCAL_MACHINE 0x80000002u
#define HKEY_USERS 0x80000003u
#define HKEY_CURRENT_CONFIG 0x80000005u
#define REG_SZ 1u
#define REG_DWORD 4u
#define MAX_REG_KEYS 32
#define REG_HANDLE_BASE 0xDEAD0000u

struct reg_key {
  bool used;
  char path[512];
};

static struct reg_key g_keys[MAX_REG_KEYS];

static bool is_predefined(uint32_t handle) {
  return handle == HKEY_CLASSES_ROOT || handle == HKEY_CURRENT_USER ||
         handle == HKEY_LOCAL_MACHINE || handle == HKEY_USERS ||
         handle == HKEY_CURRENT_CONFIG;
}

static struct reg_key* key_from_handle(uint32_t handle) {
  if (handle < REG_HANDLE_BASE) return NULL;
  uint32_t index = (handle - REG_HANDLE_BASE) / 4u;
  if ((handle - REG_HANDLE_BASE) % 4u != 0 || index >= MAX_REG_KEYS) return NULL;
  if (!g_keys[index].used) return NULL;
  return &g_keys[index];
}

static void normalise_key(const char* in, char* out, size_t cap) {
  size_t o = 0;
  bool last_slash = false;
  while (*in && o + 1 < cap) {
    char c = *in++;
    if (c == '/') c = '\\';
    if (c == '\\') {
      if (o == 0 || last_slash) continue;
      last_slash = true;
      out[o++] = c;
      continue;
    }
    last_slash = false;
    out[o++] = c;
  }
  while (o > 0 && out[o - 1] == '\\') --o;
  out[o] = '\0';
}

static bool is_secretagent_key(const char* path) {
  static const char prefix[] = "SOFTWARE\\Gigawatt Studios";
  size_t n = sizeof(prefix) - 1;
  if (k32_strnicmp(path, prefix, n) != 0) return false;
  return path[n] == '\0' || path[n] == '\\';
}

static uint32_t allocate_key(const char* path) {
  for (uint32_t i = 0; i < MAX_REG_KEYS; ++i) {
    if (g_keys[i].used) continue;
    g_keys[i].used = true;
    snprintf(g_keys[i].path, sizeof(g_keys[i].path), "%s", path);
    return REG_HANDLE_BASE + i * 4u;
  }
  return 0;
}

void k32_RegOpenKeyExA(void) {
  uint32_t root = ARG(0);
  uint32_t subkey_va = ARG(1);
  uint32_t result_va = ARG(4);
  if (result_va == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = ERROR_INVALID_PARAMETER;
    return;
  }
  sab_wr32(result_va, 0);

  char base[512];
  base[0] = '\0';
  if (is_predefined(root)) {
    if (root != HKEY_LOCAL_MACHINE && root != HKEY_CURRENT_USER &&
        root != HKEY_CLASSES_ROOT) {
      k32_set_last_error(ERROR_FILE_NOT_FOUND);
      g_eax = ERROR_FILE_NOT_FOUND;
      return;
    }
  } else {
    struct reg_key* parent = key_from_handle(root);
    if (parent == NULL) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = ERROR_INVALID_HANDLE;
      return;
    }
    snprintf(base, sizeof(base), "%s", parent->path);
  }

  char sub[512];
  sub[0] = '\0';
  if (subkey_va != 0) {
    const char* s = (const char*)SAB_G2H(subkey_va);
    if (strlen(s) >= sizeof(sub) - 1) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = ERROR_INVALID_PARAMETER;
      return;
    }
    normalise_key(s, sub, sizeof(sub));
  }
  if (sub[0] == '\0' && base[0] == '\0') {
    k32_set_last_error(ERROR_FILE_NOT_FOUND);
    g_eax = ERROR_FILE_NOT_FOUND;
    return;
  }
  char full[512];
  if (base[0] == '\0') {
    if (strlen(sub) >= sizeof(full)) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = ERROR_INVALID_PARAMETER;
      return;
    }
    memcpy(full, sub, strlen(sub) + 1);
  } else if (sub[0] == '\0') {
    if (strlen(base) >= sizeof(full)) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = ERROR_INVALID_PARAMETER;
      return;
    }
    memcpy(full, base, strlen(base) + 1);
  } else {
    size_t lb = strlen(base);
    size_t ls = strlen(sub);
    if (lb + 1 + ls >= sizeof(full)) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = ERROR_INVALID_PARAMETER;
      return;
    }
    memcpy(full, base, lb);
    full[lb] = '\\';
    memcpy(full + lb + 1, sub, ls + 1);
  }
  normalise_key(full, full, sizeof(full));
  if (!is_secretagent_key(full)) {
    k32_set_last_error(ERROR_FILE_NOT_FOUND);
    g_eax = ERROR_FILE_NOT_FOUND;
    return;
  }
  uint32_t handle = allocate_key(full);
  if (handle == 0) {
    k32_set_last_error(ERROR_TOO_MANY_OPEN_FILES);
    g_eax = ERROR_TOO_MANY_OPEN_FILES;
    return;
  }
  sab_wr32(result_va, handle);
  k32_set_last_error(ERROR_SUCCESS);
  g_eax = ERROR_SUCCESS;
}

struct reg_value {
  const char* name;
  uint32_t type;
  const char* string;
  uint32_t dword;
};

static const struct reg_value g_values[] = {
    {"CDROM", REG_SZ, "D:\\SecretAgent\\", 0},
    {"PATH", REG_SZ, "C:\\SecretAgent\\", 0},
    {"SETUP", REG_DWORD, NULL, 3},
    {"LANGUAGE", REG_SZ, "ENG", 0},
    {"Publisher", REG_SZ, "Gigawatt Studios", 0},
    {"VERSION", REG_SZ, "1.00.00", 0},
};

void k32_RegQueryValueExA(void) {
  uint32_t handle = ARG(0);
  uint32_t name_va = ARG(1);
  uint32_t type_va = ARG(3);
  uint32_t data = ARG(4);
  uint32_t size_va = ARG(5);
  struct reg_key* key = key_from_handle(handle);
  if (key == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = ERROR_INVALID_HANDLE;
    return;
  }
  if (name_va == 0) {
    k32_set_last_error(ERROR_FILE_NOT_FOUND);
    g_eax = ERROR_FILE_NOT_FOUND;
    return;
  }
  const char* name = (const char*)SAB_G2H(name_va);
  const struct reg_value* value = NULL;
  for (size_t i = 0; i < sizeof(g_values) / sizeof(g_values[0]); ++i) {
    if (k32_stricmp(g_values[i].name, name) == 0) {
      value = &g_values[i];
      break;
    }
  }
  if (value == NULL) {
    k32_set_last_error(ERROR_FILE_NOT_FOUND);
    g_eax = ERROR_FILE_NOT_FOUND;
    return;
  }
  uint32_t required = value->type == REG_DWORD ? 4u
                                               : (uint32_t)strlen(value->string) + 1u;
  if (type_va != 0) sab_wr32(type_va, value->type);

  if (size_va == 0) {
    if (data != 0) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = ERROR_INVALID_PARAMETER;
      return;
    }
    k32_set_last_error(ERROR_SUCCESS);
    g_eax = ERROR_SUCCESS;
    return;
  }
  uint32_t capacity = sab_rd32(size_va);
  if (data == 0) {
    sab_wr32(size_va, required);
    k32_set_last_error(ERROR_SUCCESS);
    g_eax = ERROR_SUCCESS;
    return;
  }
  if (capacity < required) {
    sab_wr32(size_va, required);
    k32_set_last_error(ERROR_MORE_DATA);
    g_eax = ERROR_MORE_DATA;
    return;
  }
  if (value->type == REG_DWORD) {
    sab_wr32(data, value->dword);
  } else {
    memcpy(SAB_G2H(data), value->string, required);
  }
  sab_wr32(size_va, required);
  k32_set_last_error(ERROR_SUCCESS);
  g_eax = ERROR_SUCCESS;
}

void k32_RegCloseKey(void) {
  uint32_t handle = ARG(0);
  if (is_predefined(handle)) {
    k32_set_last_error(ERROR_SUCCESS);
    g_eax = ERROR_SUCCESS;
    return;
  }
  struct reg_key* key = key_from_handle(handle);
  if (key == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = ERROR_INVALID_HANDLE;
    return;
  }
  key->used = false;
  k32_set_last_error(ERROR_SUCCESS);
  g_eax = ERROR_SUCCESS;
}
