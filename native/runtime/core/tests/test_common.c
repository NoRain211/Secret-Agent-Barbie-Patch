#include "test_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

void test_core_init(void) {
  if (g_mem == NULL) {
    CHECK(sab_core_mem_init());
    (void)sab_core_log_init(NULL);
  }
  if (g_esp == 0) {
    CHECK(sab_core_mem_commit(SAB_STACK_BASE, SAB_STACK_TOP - SAB_STACK_BASE,
                              SAB_PAGE_READWRITE));
    g_esp = SAB_STACK_INITIAL_ESP;
  }
}

void test_expect_signal(void (*fn)(void), int signal_number) {
  pid_t pid = fork();
  if (pid < 0) {
    perror("fork");
    exit(1);
  }
  if (pid == 0) {
    fn();
    _exit(0);
  }
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) {
    perror("waitpid");
    exit(1);
  }
  if (!WIFSIGNALED(status) || WTERMSIG(status) != signal_number) {
    fprintf(stderr, "expected signal %d, got status 0x%x\n", signal_number,
            status);
    exit(1);
  }
}

char* test_make_temp_dir(void) {
  const char* tmp = getenv("TMPDIR");
  if (tmp == NULL || tmp[0] == '\0') tmp = "/tmp";
  size_t len = strlen(tmp) + 32;
  char* path = malloc(len);
  CHECK(path != NULL);
  snprintf(path, len, "%s/sab-core-XXXXXX", tmp);
  CHECK(mkdtemp(path) != NULL);
  return path;
}
