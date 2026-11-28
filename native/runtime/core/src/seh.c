/* Win32 x86 structured exception handling over the fs:[0] chain.
 *
 * The guest's MSVC 6 CRT handler is recompiled code.  It evaluates filters,
 * calls RtlUnwind, and finishes by restoring esp/ebp from its registration
 * record and jumping to the continuation address stored at registration+0x18
 * (the __except/catch block).  A recompiled C function cannot be resumed by
 * that jump, so the recompiler installs a host setjmp per guest SEH frame and
 * dispatches on sab_seh_resume_eip() after it fires (see sab_core.h and
 * CONTRACT_REQUESTS.md).  sab_seh_resume_frame() performs the transfer here.
 */
#include "internal.h"

#include <stdlib.h>
#include <string.h>

#define EXCEPTION_UNWINDING 0x02u
#define EXCEPTION_CONTINUE_EXECUTION 0
#define EXCEPTION_CONTINUE_SEARCH 1

/* x86 CONTEXT offsets. */
#define CTX_FLAGS 0x00
#define CTX_GS 0x8C
#define CTX_FS 0x90
#define CTX_ES 0x94
#define CTX_DS 0x98
#define CTX_EDI 0x9C
#define CTX_ESI 0xA0
#define CTX_EBX 0xA4
#define CTX_EDX 0xA8
#define CTX_ECX 0xAC
#define CTX_EAX 0xB0
#define CTX_EBP 0xB4
#define CTX_EIP 0xB8
#define CTX_CS 0xBC
#define CTX_EFLAGS 0xC0
#define CTX_ESP 0xC4
#define CTX_SS 0xC8
#define CONTEXT_SIZE 0x2CCu

#define EXCEPTION_RECORD_CODE 0x00
#define EXCEPTION_RECORD_FLAGS 0x04
#define EXCEPTION_RECORD_ADDRESS 0x0C

#define REG_PREV 0x00
#define REG_HANDLER 0x04
#define REG_CONTINUATION 0x18
#define REG_SAVED_ESP 0x1C
#define REG_SAVED_EBP 0x20

static struct sab_seh_host_frame* g_host_top;

static uint32_t g_resume_eip;
static uint32_t g_resume_esp;
static uint32_t g_resume_ebp;

static bool g_pending;
static uint32_t g_pending_frame;
static uint32_t g_pending_eip;
static uint32_t g_pending_esp;
static uint32_t g_pending_ebp;

static unsigned g_seh_depth;

static bool frame_plausible(uint32_t frame) {
  return frame >= SAB_STACK_BASE && frame + 8 <= SAB_STACK_TOP &&
         (frame & 3u) == 0;
}

static uint32_t build_context(uint32_t record_va) {
  uint32_t ctx = sab_guest_alloc(CONTEXT_SIZE, 16);
  if (ctx == 0) sab_fatal("seh: out of guest memory building a CONTEXT");
  memset(g_mem + ctx, 0, CONTEXT_SIZE);
  sab_wr32(ctx + CTX_FLAGS, 0x00010007u); /* CONTEXT_i386|CONTROL|INTEGER|SEGMENTS */
  sab_wr32(ctx + CTX_EDI, g_edi);
  sab_wr32(ctx + CTX_ESI, g_esi);
  sab_wr32(ctx + CTX_EBX, g_ebx);
  sab_wr32(ctx + CTX_EDX, g_edx);
  sab_wr32(ctx + CTX_ECX, g_ecx);
  sab_wr32(ctx + CTX_EAX, g_eax);
  sab_wr32(ctx + CTX_EBP, g_seh_ebp);
  sab_wr32(ctx + CTX_EIP,
           record_va != 0 ? sab_rd32(record_va + EXCEPTION_RECORD_ADDRESS) : 0);
  sab_wr32(ctx + CTX_CS, 0x1Bu);
  sab_wr32(ctx + CTX_EFLAGS, 0x00000202u);
  sab_wr32(ctx + CTX_ESP, g_esp);
  sab_wr32(ctx + CTX_SS, 0x23u);
  sab_wr32(ctx + CTX_FS, g_fs_base);
  sab_wr32(ctx + CTX_DS, 0x23u);
  sab_wr32(ctx + CTX_ES, 0x23u);
  sab_wr32(ctx + CTX_GS, 0);
  return ctx;
}

static uint32_t build_dispatcher_context(uint32_t record_va, uint32_t ctx_va) {
  uint32_t dc = sab_guest_alloc(0x20, 4);
  if (dc == 0) sab_fatal("seh: out of guest memory building a dispatcher context");
  memset(g_mem + dc, 0, 0x20);
  sab_wr32(dc + 0x00,
           record_va != 0 ? sab_rd32(record_va + EXCEPTION_RECORD_ADDRESS) : 0);
  sab_wr32(dc + 0x04, sab_core_image_base());
  sab_wr32(dc + 0x10, ctx_va);
  return dc;
}

static void remove_host_frame(uint32_t frame_va) {
  if (frame_va == 0) return;
  struct sab_seh_host_frame** pp = &g_host_top;
  while (*pp != NULL) {
    if ((*pp)->frame_va == frame_va) {
      *pp = (*pp)->prev;
    } else {
      pp = &(*pp)->prev;
    }
  }
}

/* ── Host-frame stack used by generated code ───────────────────────────── */

void sab_seh_host_push(struct sab_seh_host_frame* hf, uint32_t func_va) {
  if (hf == NULL) sab_fatal("seh: null host frame");
  hf->func_va = func_va;
  hf->frame_va = 0;
  hf->entry_esp = g_esp;
  hf->bound_esp = g_esp;
  hf->prev = g_host_top;
  g_host_top = hf;
}

void sab_seh_host_bind(struct sab_seh_host_frame* hf) {
  if (hf == NULL) return;
  uint32_t frame = sab_rd32(g_fs_base);
  hf->frame_va = frame == 0xFFFFFFFFu ? 0 : frame;
  hf->bound_esp = g_esp;
}

void sab_seh_host_leave(struct sab_seh_host_frame* hf) {
  if (hf == NULL) return;
  struct sab_seh_host_frame** pp = &g_host_top;
  while (*pp != NULL) {
    if (*pp == hf) {
      *pp = hf->prev;
      hf->prev = NULL;
      hf->frame_va = 0;
      return;
    }
    pp = &(*pp)->prev;
  }
}

uint32_t sab_seh_resume_eip(void) { return g_resume_eip; }
uint32_t sab_seh_resume_esp(void) { return g_resume_esp; }
uint32_t sab_seh_resume_ebp(void) { return g_resume_ebp; }
bool sab_seh_resume_is_pending(void) { return g_pending; }

static struct sab_seh_host_frame* find_host_frame(uint32_t eip, uint32_t esp,
                                                  uint32_t registration) {
  if (registration != 0) {
    for (struct sab_seh_host_frame* hf = g_host_top; hf != NULL; hf = hf->prev) {
      if (hf->frame_va == registration) return hf;
    }
  }
  uint32_t func_va = sab_core_nearest_recomp(eip);
  if (func_va != 0) {
    for (struct sab_seh_host_frame* hf = g_host_top; hf != NULL; hf = hf->prev) {
      if (hf->func_va == func_va) return hf;
    }
  }
  for (struct sab_seh_host_frame* hf = g_host_top; hf != NULL; hf = hf->prev) {
    if (hf->bound_esp != 0 && hf->entry_esp != 0 && esp >= hf->bound_esp &&
        esp <= hf->entry_esp) {
      return hf;
    }
  }
  if (g_host_top != NULL && g_host_top->prev == NULL) return g_host_top;
  return NULL;
}

static _Noreturn void transfer_to_frame(uint32_t registration, uint32_t eip,
                                        uint32_t esp, uint32_t ebp) {
  if (eip == 0) {
    sab_fatal("seh: continuation for frame 0x%08x has a null EIP", registration);
  }
  if (!sab_core_va_is_code(eip)) {
    sab_fatal("seh: continuation 0x%08x is outside executable guest code", eip);
  }
  struct sab_seh_host_frame* hf = find_host_frame(eip, esp, registration);
  if (hf == NULL) {
    sab_fatal("seh: no host frame for continuation 0x%08x (esp=0x%08x, frame=0x%08x)",
              eip, esp, registration);
  }
  /* C frames inner to the resumed function are gone. */
  g_host_top = hf;
  g_resume_eip = eip;
  g_resume_esp = esp;
  g_resume_ebp = ebp;
  g_pending = false;
  g_seh_depth = 0;
  longjmp(hf->jb, 1);
}

static _Noreturn void resume_at(uint32_t registration, uint32_t eip, uint32_t esp,
                                uint32_t ebp) {
  if (registration != 0 && frame_plausible(registration)) {
    /* The continuation is single-use; a later normal unwind must not mistake
     * these stale fields for a new transfer. */
    sab_wr32(registration + REG_CONTINUATION, 0);
    sab_wr32(registration + REG_SAVED_ESP, 0);
    sab_wr32(registration + REG_SAVED_EBP, 0);
  }
  transfer_to_frame(registration, eip, esp, ebp);
}

/* C++ catch continuations: the registration is a C++ EH node, whose +0x18..
 * bytes are ordinary locals of the frame, so nothing is cleared. */
_Noreturn void sab_seh_resume_to(uint32_t registration_va, uint32_t eip, uint32_t esp,
                                 uint32_t ebp) {
  transfer_to_frame(registration_va, eip, esp, ebp);
}

_Noreturn void sab_seh_resume_frame(uint32_t registration_va) {
  if (!frame_plausible(registration_va)) {
    sab_fatal("seh: invalid exception registration 0x%08x", registration_va);
  }
  uint32_t eip = sab_rd32(registration_va + REG_CONTINUATION);
  uint32_t esp = sab_rd32(registration_va + REG_SAVED_ESP);
  uint32_t ebp = sab_rd32(registration_va + REG_SAVED_EBP);
  if (eip == 0) {
    sab_fatal("seh: handler frame 0x%08x has no continuation address",
              registration_va);
  }
  if (esp < SAB_STACK_BASE || esp > SAB_STACK_TOP) {
    sab_fatal("seh: continuation stack 0x%08x for frame 0x%08x is outside the stack",
              esp, registration_va);
  }
  resume_at(registration_va, eip, esp, ebp);
}

_Noreturn void sab_seh_resume_pending(void) {
  if (!g_pending) sab_fatal("seh: no pending resume");
  uint32_t frame = g_pending_frame;
  uint32_t eip = g_pending_eip;
  uint32_t esp = g_pending_esp;
  uint32_t ebp = g_pending_ebp;
  g_pending = false;
  resume_at(frame, eip, esp, ebp);
}

bool sab_core_seh_take_pending(uint32_t va) {
  /* Do not clear a pending continuation on an unrelated call: the CRT
   * handler may execute helper calls between RtlUnwind and its final jump.
   * The next raise or a successful resume clears it. */
  return g_pending && va == g_pending_eip;
}

/* ── Dispatch ───────────────────────────────────────────────────────────── */

static uint32_t call_handler(uint32_t handler, uint32_t record_va, uint32_t frame,
                             uint32_t ctx_va, uint32_t dc_va) {
  uint32_t args[4] = {record_va, frame, ctx_va, dc_va};
  return sab_call_guest(handler, 4, args);
}

void sab_seh_raise(uint32_t record_va) {
  if (g_mem == NULL) sab_fatal("seh: guest memory is not initialized");
  if (g_fs_base == 0) sab_fatal("seh: FS base is not initialized");
  if (record_va == 0) sab_fatal("seh: raise with a null EXCEPTION_RECORD");
  if (++g_seh_depth > 16) sab_fatal("seh: exception nesting is too deep");

  g_pending = false;
  uint32_t flags = sab_rd32(record_va + EXCEPTION_RECORD_FLAGS);
  sab_wr32(record_va + EXCEPTION_RECORD_FLAGS, flags & ~EXCEPTION_UNWINDING);

  uint32_t ctx = build_context(record_va);
  uint32_t dc = build_dispatcher_context(record_va, ctx);
  uint32_t frame = sab_rd32(g_fs_base);
  unsigned frames = 0;

  while (frame != 0xFFFFFFFFu) {
    if (!frame_plausible(frame)) {
      sab_log("seh: broken handler chain at 0x%08x", frame);
      break;
    }
    if (++frames > 4096) sab_fatal("seh: handler chain does not terminate");
    uint32_t prev = sab_rd32(frame + REG_PREV);
    uint32_t handler = sab_rd32(frame + REG_HANDLER);
    if (handler == 0 || handler == 0xFFFFFFFFu) {
      frame = prev;
      continue;
    }
    uint32_t disposition = call_handler(handler, record_va, frame, ctx, dc);
    if (disposition == EXCEPTION_CONTINUE_EXECUTION) {
      sab_log("seh: code 0x%08x handled at frame 0x%08x (continue execution)",
              sab_rd32(record_va + EXCEPTION_RECORD_CODE), frame);
      /* The handler chose not to transfer through the continuation slot. */
      if (frame_plausible(frame)) {
        sab_wr32(frame + REG_CONTINUATION, 0);
        sab_wr32(frame + REG_SAVED_ESP, 0);
        sab_wr32(frame + REG_SAVED_EBP, 0);
      }
      g_pending = false;
      --g_seh_depth;
      sab_guest_free(dc);
      sab_guest_free(ctx);
      return;
    }
    if (disposition != EXCEPTION_CONTINUE_SEARCH) {
      sab_log("seh: handler 0x%08x at frame 0x%08x returned disposition %u",
              handler, frame, disposition);
    }
    frame = prev;
  }

  uint32_t code = sab_rd32(record_va + EXCEPTION_RECORD_CODE);
  uint32_t address = sab_rd32(record_va + EXCEPTION_RECORD_ADDRESS);
  uint32_t filter = g_unhandled_exception_filter;
  if (filter != 0) {
    uint32_t pointers = sab_guest_alloc(8, 4);
    if (pointers != 0) {
      sab_wr32(pointers + 0, record_va);
      sab_wr32(pointers + 4, ctx);
      uint32_t args[1] = {pointers};
      (void)sab_call_guest(filter, 1, args);
      sab_guest_free(pointers);
    }
  }
  sab_log("seh: unhandled exception 0x%08x at 0x%08x; terminating", code, address);
  exit((int)(code & 0xffu));
}

void sab_seh_unwind(uint32_t target_frame_va, uint32_t record_va) {
  if (g_mem == NULL) sab_fatal("seh: guest memory is not initialized");
  if (g_fs_base == 0) sab_fatal("seh: FS base is not initialized");
  if (++g_seh_depth > 16) sab_fatal("seh: unwind nesting is too deep");

  g_pending = false;
  uint32_t top_at_entry = sab_rd32(g_fs_base);
  uint32_t owned_record = 0;
  uint32_t original_flags = 0;
  if (record_va == 0) {
    record_va = sab_guest_alloc(0x100, 4);
    if (record_va == 0) sab_fatal("seh: out of guest memory for an unwind record");
    owned_record = record_va;
    memset(g_mem + record_va, 0, 0x100);
    sab_wr32(record_va + EXCEPTION_RECORD_CODE, 0xC0000027u); /* STATUS_UNWIND */
    original_flags = EXCEPTION_UNWINDING;
  } else {
    original_flags = sab_rd32(record_va + EXCEPTION_RECORD_FLAGS);
  }
  sab_wr32(record_va + EXCEPTION_RECORD_FLAGS, original_flags | EXCEPTION_UNWINDING);

  uint32_t ctx = build_context(record_va);
  uint32_t dc = build_dispatcher_context(record_va, ctx);
  uint32_t frame = top_at_entry;
  uint32_t stop = target_frame_va == 0 ? 0xFFFFFFFFu : target_frame_va;

  while (frame != 0xFFFFFFFFu && frame != stop) {
    if (!frame_plausible(frame)) {
      sab_log("seh: unwind found a broken frame at 0x%08x", frame);
      frame = 0xFFFFFFFFu;
      break;
    }
    uint32_t prev = sab_rd32(frame + REG_PREV);
    uint32_t handler = sab_rd32(frame + REG_HANDLER);
    if (handler != 0 && handler != 0xFFFFFFFFu) {
      uint32_t disposition = call_handler(handler, record_va, frame, ctx, dc);
      if (disposition != EXCEPTION_CONTINUE_SEARCH) {
        sab_log("seh: unwind handler 0x%08x at frame 0x%08x returned %u", handler,
                frame, disposition);
      }
    }
    remove_host_frame(frame);
    sab_wr32(g_fs_base, prev);
    frame = prev;
  }

  if (frame == 0xFFFFFFFFu && stop != 0xFFFFFFFFu) {
    sab_log("seh: RtlUnwind target 0x%08x was not in the chain", stop);
  }
  sab_wr32(g_fs_base, frame);
  sab_wr32(record_va + EXCEPTION_RECORD_FLAGS, original_flags);

  /* `_local_unwind2` calls RtlUnwind with the frame that is currently at the
   * top of the chain and then jumps to its continuation.  Record that
   * continuation so a `jmp [reg+0x18]` emitted as sab_ijump/sab_icall can
   * resume the owning C frame even if the recompiler uses the generic path. */
  if (target_frame_va != 0 && target_frame_va != 0xFFFFFFFFu &&
      target_frame_va == top_at_entry && frame_plausible(target_frame_va)) {
    uint32_t eip = sab_rd32(target_frame_va + REG_CONTINUATION);
    if (eip != 0 && sab_core_va_is_code(eip)) {
      g_pending = true;
      g_pending_frame = target_frame_va;
      g_pending_eip = eip;
      g_pending_esp = sab_rd32(target_frame_va + REG_SAVED_ESP);
      g_pending_ebp = sab_rd32(target_frame_va + REG_SAVED_EBP);
    }
  }

  --g_seh_depth;
  sab_guest_free(dc);
  sab_guest_free(ctx);
  if (owned_record != 0) sab_guest_free(owned_record);
}
