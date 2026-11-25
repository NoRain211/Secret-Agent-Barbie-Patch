/* secret-agent-barbie: host runtime entry point. */
#include "sab/guest.h"
#include "sab_core.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(const char* argv0) {
  fprintf(stderr,
          "usage: %s [--game-dir DIR] [--trace-icall]\n"
          "\n"
          "  --game-dir DIR   directory containing SecretAgent.exe\n"
          "                   (default: $SAB_GAME_DIR, then the executable's directory)\n"
          "  --trace-icall    log every indirect call target\n",
          argv0);
}

static bool executable_directory(char* out, size_t out_size) {
  char path[4096];
  ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
  if (n <= 0) return false;
  path[n] = '\0';
  char* slash = strrchr(path, '/');
  if (slash == NULL) return false;
  *slash = '\0';
  if (path[0] == '\0') snprintf(path, sizeof(path), "/");
  snprintf(out, out_size, "%s", path);
  return true;
}

int main(int argc, char** argv) {
  const char* game_dir = NULL;
  bool trace_icall = false;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--game-dir") == 0) {
      if (i + 1 >= argc) {
        fprintf(stderr, "%s: --game-dir needs an argument\n", argv[0]);
        return 2;
      }
      game_dir = argv[++i];
    } else if (strncmp(argv[i], "--game-dir=", 11) == 0) {
      game_dir = argv[i] + 11;
    } else if (strcmp(argv[i], "--trace-icall") == 0) {
      trace_icall = true;
    } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
      usage(argv[0]);
      return 0;
    } else {
      fprintf(stderr, "%s: ignoring unknown argument '%s'\n", argv[0], argv[i]);
    }
  }

  char exe_dir[4096];
  bool have_exe_dir = executable_directory(exe_dir, sizeof(exe_dir));
  if (game_dir == NULL || game_dir[0] == '\0') {
    const char* env = getenv("SAB_GAME_DIR");
    if (env != NULL && env[0] != '\0') {
      game_dir = env;
    } else if (have_exe_dir) {
      game_dir = exe_dir;
    } else {
      game_dir = ".";
    }
  }

  char resolved_dir[PATH_MAX];
  if (realpath(game_dir, resolved_dir) != NULL) {
    game_dir = resolved_dir;
  }

  if (sab_recomp_func_count == 0) {
    fprintf(stderr,
            "secret-agent-barbie: no recompiled game code was linked in.\n"
            "Re-run the installer/recompiler and configure with "
            "-DSAB_GEN_DIR=<generated sources>; see native/DESIGN.md.\n");
    return 2;
  }

  if (!sab_core_log_init(game_dir)) {
    fprintf(stderr,
            "secret-agent-barbie: continuing without a log file in %s\n",
            game_dir);
  }
  sab_log("secret-agent-barbie: starting (game dir %s)", game_dir);

  if (!sab_core_mem_init()) {
    sab_fatal("cannot initialize guest memory");
  }

  if (chdir(game_dir) != 0) {
    sab_fatal("cannot change to game directory %s: %s", game_dir, strerror(errno));
  }

  char error[512];
  if (!sab_core_load_game(game_dir, error, sizeof(error))) {
    sab_fatal("cannot load the game: %s", error);
  }
  sab_log("image: base 0x%08x size 0x%x entry 0x%08x", sab_core_image_base(),
          sab_core_image_size(), sab_core_entry_va());

  if (!sab_core_validate_func_table()) {
    sab_fatal("the generated function table is invalid");
  }
  if (sab_recomp_entry_va == 0) {
    sab_fatal("the generated function table has no entry point");
  }
  if (sab_core_entry_va() != sab_recomp_entry_va) {
    sab_fatal("generated entry 0x%08x does not match the PE entry 0x%08x",
              sab_recomp_entry_va, sab_core_entry_va());
  }
  if (sab_core_lookup_recomp(sab_recomp_entry_va) == NULL) {
    sab_fatal("the generated function table has no body for entry 0x%08x",
              sab_recomp_entry_va);
  }
  sab_log("dispatch: %zu recompiled functions", sab_recomp_func_count);

  sab_register_kernel32();
  sab_register_user32();
  sab_register_ddraw();
  sab_register_d3d();
  sab_register_dsound();
  sab_register_video();
  sab_register_dinput();

  if (!sab_core_bind_imports()) {
    sab_fatal("cannot bind the PE import address table");
  }
  if (!sab_core_process_init(NULL)) {
    sab_fatal("cannot initialize the guest TEB/PEB and stack");
  }

  sab_core_trace_icall(trace_icall);
  sab_log("entering guest code at 0x%08x", sab_recomp_entry_va);
  sab_push(0xFFFFFFFFu); /* the CRT entry point returns here if it ever does */
  sab_icall(sab_recomp_entry_va);
  sab_log("guest entry point returned (eax=0x%08x)", g_eax);
  return 0;
}
