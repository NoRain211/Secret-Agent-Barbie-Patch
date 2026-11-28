/* SEH: handler-chain dispatch, unwind order, and continuation resume. */
#include "test_common.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static void fake_entry(void) { g_esp += 4; }

const struct sab_func_entry sab_recomp_funcs[] = {
    {0x00401000u, fake_entry},
};
const size_t sab_recomp_func_count = 1;
const uint32_t sab_recomp_entry_va = 0x00401000u;

static uint32_t g_search_continue_va;
static uint32_t g_search_execute_va;
static uint32_t g_unwind_va;
static uint32_t g_resume_va;
static uint32_t g_msvc_handler_va;
static int g_continue_calls;
static int g_execute_calls;
static uint32_t g_unwind_order[4];
static int g_unwind_count;
static uint32_t g_expected_fault = 0x00401234u;

static uint32_t make_record(uint32_t code, uint32_t address) {
  uint32_t rec = sab_guest_alloc(0x100, 4);
  CHECK(rec != 0);
  memset(g_mem + rec, 0, 0x100);
  sab_wr32(rec + 0x00, code);
  sab_wr32(rec + 0x04, 0);
  sab_wr32(rec + 0x0c, address);
  return rec;
}

static uint32_t install_frame(uint32_t handler_va, uint32_t prev) {
  static uint32_t cursor = SAB_STACK_BASE + 0x7F0000;
  uint32_t frame = cursor;
  cursor += 0x40;
  CHECK(cursor < SAB_STACK_TOP);
  memset(g_mem + frame, 0, 0x40);
  sab_wr32(frame + 0x00, prev);
  sab_wr32(frame + 0x04, handler_va);
  return frame;
}

static void handler_search_continue(void) {
  ++g_continue_calls;
  CHECK(ARG(0) != 0);
  uint32_t frame = ARG(1);
  uint32_t ctx = ARG(2);
  CHECK(ctx != 0);
  CHECK(sab_rd32(ctx + 0x00) != 0); /* ContextFlags */
  CHECK(sab_rd32(ctx + 0xB8) == g_expected_fault);
  CHECK(sab_rd32(frame + 0x04) == g_search_continue_va);
  g_eax = 1; /* ExceptionContinueSearch */
}

static void handler_search_execute(void) {
  ++g_execute_calls;
  CHECK(ARG(0) != 0);
  CHECK(ARG(1) != 0);
  CHECK(ARG(2) != 0);
  g_eax = 0; /* ExceptionContinueExecution */
}

static void handler_unwind(void) {
  CHECK((sab_rd32(ARG(0) + 0x04) & 2u) != 0); /* EXCEPTION_UNWINDING */
  CHECK(g_unwind_count < 4);
  g_unwind_order[g_unwind_count++] = ARG(1);
  g_eax = 1;
}

static int g_resume_stage;
static uint32_t g_resume_prev;

static void handler_resume(void) {
  if ((sab_rd32(ARG(0) + 0x04) & 2u) != 0) {
    g_eax = 1;
    return;
  }
  uint32_t frame = ARG(1);
  sab_wr32(frame + 0x18, 0x00401100u);
  sab_wr32(frame + 0x1c, 0x017FF000u);
  sab_wr32(frame + 0x20, 0xCAFEBABEu);
  sab_seh_resume_frame(frame);
}

static int g_pending_stage;

static void handler_like_msvc(void) {
  if ((sab_rd32(ARG(0) + 0x04) & 2u) != 0) {
    g_eax = 1;
    return;
  }
  uint32_t frame = ARG(1);
  sab_wr32(frame + 0x18, 0x00401200u);
  sab_wr32(frame + 0x1c, 0x017FE000u);
  sab_wr32(frame + 0x20, 0xBEEF1234u);
  /* This mirrors _except_handler3: filter dispatch already stored the
   * continuation, then _local_unwind2 calls RtlUnwind and the wrapper jumps
   * through the continuation slot. */
  sab_seh_unwind(frame, ARG(0));
  sab_ijump(0x00401200u);
}

static void seh_pending_body(void) {
  struct sab_seh_host_frame hf;
  uint32_t prev = sab_rd32(g_fs_base);
  uint32_t frame = install_frame(g_msvc_handler_va, prev);
  sab_wr32(g_fs_base, frame);
  if (SAB_SEH_TRY(hf, 0x00401000u)) {
    CHECK(sab_seh_resume_eip() == 0x00401200u);
    CHECK(sab_seh_resume_esp() == 0x017FE000u);
    CHECK(sab_seh_resume_ebp() == 0xBEEF1234u);
    g_pending_stage = 2;
    sab_seh_host_leave(&hf);
    sab_wr32(g_fs_base, prev);
    return;
  }
  sab_seh_host_bind(&hf);
  g_pending_stage = 1;
  sab_seh_raise(make_record(0xC0000005u, 0x00401234u));
  g_pending_stage = 3;
}

static void seh_resume_body(void) {
  struct sab_seh_host_frame hf;
  g_resume_prev = sab_rd32(g_fs_base);
  uint32_t frame = install_frame(g_resume_va, g_resume_prev);
  sab_wr32(g_fs_base, frame);

  if (SAB_SEH_TRY(hf, 0x00401000u)) {
    CHECK(sab_seh_resume_eip() == 0x00401100u);
    CHECK(sab_seh_resume_esp() == 0x017FF000u);
    CHECK(sab_seh_resume_ebp() == 0xCAFEBABEu);
    g_resume_stage = 2;
    sab_seh_host_leave(&hf);
    sab_wr32(g_fs_base, g_resume_prev);
    return;
  }

  sab_seh_host_bind(&hf);
  g_resume_stage = 1;
  uint32_t rec = make_record(0xC0000005u, 0x00401234u);
  sab_seh_raise(rec);
  g_resume_stage = 3; /* only reached if the handler failed to resume */
}

/* A C++ catch continuation: the registration is an EH node whose +0x18 bytes
 * are ordinary locals of the frame, and the jump supplies esp/ebp itself. */
static uint32_t g_cxx_va;
static int g_cxx_stage;

static void handler_cxx(void) {
  if ((sab_rd32(ARG(0) + 0x04) & 2u) != 0) {
    g_eax = 1;
    return;
  }
  uint32_t frame = ARG(1);
  sab_wr32(frame + 0x18, 0x5A5A5A5Au); /* a guest local that must survive */
  sab_seh_resume_to(frame, 0x00401300u, 0x017FD000u, frame + 0xCu);
}

static void seh_cxx_body(void) {
  struct sab_seh_host_frame hf;
  uint32_t prev = sab_rd32(g_fs_base);
  uint32_t frame = install_frame(g_cxx_va, prev);
  sab_wr32(g_fs_base, frame);
  if (SAB_SEH_TRY(hf, 0x00401000u)) {
    CHECK(sab_seh_resume_eip() == 0x00401300u);
    CHECK(sab_seh_resume_esp() == 0x017FD000u);
    CHECK(sab_seh_resume_ebp() == frame + 0xCu);
    CHECK(sab_rd32(frame + 0x18) == 0x5A5A5A5Au);
    g_cxx_stage = 2;
    sab_seh_host_leave(&hf);
    sab_wr32(g_fs_base, prev);
    return;
  }
  sab_seh_host_bind(&hf);
  g_cxx_stage = 1;
  sab_seh_raise(make_record(0xE06D7363u, 0x00401234u));
  g_cxx_stage = 3;
}

static void unhandled_child(void) {
  sab_wr32(g_fs_base, 0xFFFFFFFFu);
  uint32_t rec = make_record(0xC0000005u, 0x00401234u);
  sab_seh_raise(rec);
  _exit(0);
}

static void unhandled_filter(void) { _exit(77); }

static void filtered_child(void) {
  g_unhandled_exception_filter = sab_register_host_fn("unhandled_filter",
                                                      unhandled_filter, 4);
  sab_wr32(g_fs_base, 0xFFFFFFFFu);
  uint32_t rec = make_record(0xC0000005u, 0x00401234u);
  sab_seh_raise(rec);
  _exit(0);
}

static int wait_exit_code(pid_t pid) {
  int status = 0;
  CHECK(waitpid(pid, &status, 0) == pid);
  CHECK(WIFEXITED(status));
  return WEXITSTATUS(status);
}

int main(void) {
  test_core_init();
  CHECK(sab_core_process_init(NULL));

  g_search_continue_va = sab_register_host_fn("search_continue",
                                              handler_search_continue, 16);
  g_search_execute_va = sab_register_host_fn("search_execute",
                                             handler_search_execute, 16);
  g_unwind_va = sab_register_host_fn("unwind", handler_unwind, 16);
  g_resume_va = sab_register_host_fn("resume", handler_resume, 16);
  g_msvc_handler_va = sab_register_host_fn("msvc_handler", handler_like_msvc, 16);
  g_cxx_va = sab_register_host_fn("cxx_handler", handler_cxx, 16);

  /* Continue-search reaches the next frame and the second handler stops the
   * search with ExceptionContinueExecution. */
  sab_wr32(g_fs_base, 0xFFFFFFFFu);
  uint32_t outer = install_frame(g_search_execute_va, 0xFFFFFFFFu);
  uint32_t inner = install_frame(g_search_continue_va, outer);
  sab_wr32(g_fs_base, inner);
  uint32_t rec = make_record(0xC0000005u, g_expected_fault);
  sab_seh_raise(rec);
  CHECK(g_continue_calls == 1);
  CHECK(g_execute_calls == 1);
  CHECK(sab_rd32(g_fs_base) == inner);
  sab_wr32(g_fs_base, 0xFFFFFFFFu);
  sab_guest_free(rec);

  /* RtlUnwind calls handlers above the target with EXCEPTION_UNWINDING and
   * leaves fs:[0] at the target. */
  uint32_t frame_a = install_frame(g_unwind_va, 0xFFFFFFFFu);
  uint32_t frame_b = install_frame(g_unwind_va, frame_a);
  sab_wr32(g_fs_base, frame_b);
  rec = make_record(0xC0000005u, g_expected_fault);
  g_unwind_count = 0;
  sab_seh_unwind(frame_a, rec);
  CHECK(g_unwind_count == 1);
  CHECK(g_unwind_order[0] == frame_b);
  CHECK(sab_rd32(g_fs_base) == frame_a);
  CHECK(sab_rd32(rec + 0x04) == 0); /* flags restored */

  /* Unwind everything. */
  g_unwind_count = 0;
  sab_seh_unwind(0, rec);
  CHECK(g_unwind_count == 1);
  CHECK(g_unwind_order[0] == frame_a);
  CHECK(sab_rd32(g_fs_base) == 0xFFFFFFFFu);
  sab_guest_free(rec);

  /* A handler installs the continuation fields and jumps home via a host
   * setjmp, the mechanism the recompiler uses for __except/catch blocks. */
  g_resume_stage = 0;
  seh_resume_body();
  CHECK(g_resume_stage == 2);
  CHECK(sab_rd32(g_fs_base) == g_resume_prev);

  /* The RtlUnwind-then-jump sequence of the real MSVC handler is caught by
   * the pending-continuation fallback in sab_ijump. */
  g_pending_stage = 0;
  seh_pending_body();
  CHECK(g_pending_stage == 2);

  g_cxx_stage = 0;
  seh_cxx_body();
  CHECK(g_cxx_stage == 2);

  /* Unhandled exception terminates with the exception code in the low byte. */
  pid_t pid = fork();
  CHECK(pid >= 0);
  if (pid == 0) unhandled_child();
  CHECK(wait_exit_code(pid) == (int)(0xC0000005u & 0xffu));

  /* SetUnhandledExceptionFilter runs before termination. */
  pid = fork();
  CHECK(pid >= 0);
  if (pid == 0) filtered_child();
  CHECK(wait_exit_code(pid) == 77);
  g_unhandled_exception_filter = 0;

  puts("seh_test: ok");
  return 0;
}
