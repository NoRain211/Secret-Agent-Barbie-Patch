/* Public entry points of the kernel32 module that core may call. */
#ifndef SAB_KERNEL32_H
#define SAB_KERNEL32_H

#ifdef __cplusplus
extern "C" {
#endif

/* Sets the host directory that backs C:\SecretAgent and D:\.
 * Called by core after reading SAB_GAME_DIR (or before booting the game).
 * Passing NULL restores the environment/default behaviour. */
void sab_kernel32_set_game_dir(const char* host_dir);

#ifdef __cplusplus
}
#endif
#endif
