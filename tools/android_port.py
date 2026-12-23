"""Android recipe (PROGRESS-android.md): engine files that need Android-specific code.

psx_fiber.c -> psx_fiber_android.c: Android's C library (bionic) has no getcontext /
makecontext / swapcontext, which the POSIX fiber backend uses. On Android the fibers switch
with a small hand-written context switch instead (x86_64 for the emulator, arm64 for
phones). Same cooperative single-thread design as the ucontext version: a switch saves the
callee-saved registers on the current stack, stores the stack pointer, loads the target's
and restores its registers. Windows and Linux never build this file.
"""
import sys

ANDROID_FIBERS = r'''
#elif defined(__ANDROID__) /* RR android_port.py: bionic has no ucontext switching */

#include <stdlib.h>
#include <stdint.h>

typedef struct psx_fiber_impl {
    void*           sp;       /* saved stack pointer while not running */
    void*           stack;    /* NULL for the thread-fiber */
    psx_fiber_entry entry;
    void*           arg;
} psx_fiber_impl;

static psx_fiber_impl* s_current = NULL;

/* void rr_ctx_switch(void **save_sp, void *load_sp) */
void rr_ctx_switch(void **save_sp, void *load_sp);
#if defined(__x86_64__)
__asm__(".text\n.globl rr_ctx_switch\n.type rr_ctx_switch,@function\nrr_ctx_switch:\n"
        "  pushq %rbp\n  pushq %rbx\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
        "  subq $8, %rsp\n  stmxcsr (%rsp)\n  fnstcw 4(%rsp)\n"
        "  movq %rsp, (%rdi)\n  movq %rsi, %rsp\n"
        "  ldmxcsr (%rsp)\n  fldcw 4(%rsp)\n  addq $8, %rsp\n"
        "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbx\n  popq %rbp\n  ret\n"
        ".size rr_ctx_switch, .-rr_ctx_switch\n");
#define RR_CTX_WORDS 8   /* fpu word + 6 registers + return address */
#elif defined(__aarch64__)
__asm__(".text\n.globl rr_ctx_switch\n.type rr_ctx_switch,%function\nrr_ctx_switch:\n"
        "  sub sp, sp, #176\n"
        "  stp x19, x20, [sp, #0]\n  stp x21, x22, [sp, #16]\n  stp x23, x24, [sp, #32]\n"
        "  stp x25, x26, [sp, #48]\n  stp x27, x28, [sp, #64]\n  stp x29, x30, [sp, #80]\n"
        "  stp d8, d9, [sp, #96]\n  stp d10, d11, [sp, #112]\n  stp d12, d13, [sp, #128]\n  stp d14, d15, [sp, #144]\n"
        "  mov x2, sp\n  str x2, [x0]\n  mov sp, x1\n"
        "  ldp x19, x20, [sp, #0]\n  ldp x21, x22, [sp, #16]\n  ldp x23, x24, [sp, #32]\n"
        "  ldp x25, x26, [sp, #48]\n  ldp x27, x28, [sp, #64]\n  ldp x29, x30, [sp, #80]\n"
        "  ldp d8, d9, [sp, #96]\n  ldp d10, d11, [sp, #112]\n  ldp d12, d13, [sp, #128]\n  ldp d14, d15, [sp, #144]\n"
        "  add sp, sp, #176\n  ret\n"
        ".size rr_ctx_switch, .-rr_ctx_switch\n");
#else
#error "android_port.py: fibers for x86_64 and arm64 only"
#endif

static void psx_fiber_trampoline(void)
{
    psx_fiber_impl* f = s_current;    /* set by psx_fiber_switch before the first switch */
    f->entry(f->arg);
    abort();   /* the BIOS thread entry never returns (see the ucontext version) */
}

psx_fiber_t psx_fiber_convert_thread(void)
{
    if (!s_current) {
        psx_fiber_impl* f = (psx_fiber_impl*)calloc(1, sizeof(*f));
        s_current = f;
    }
    return (psx_fiber_t)s_current;
}

psx_fiber_t psx_fiber_current(void) { return (psx_fiber_t)s_current; }

psx_fiber_t psx_fiber_create(size_t stack_size, psx_fiber_entry entry, void* arg)
{
    if (stack_size < 65536) stack_size = 65536;
    psx_fiber_impl* f = (psx_fiber_impl*)calloc(1, sizeof(*f));
    if (!f) return NULL;
    f->stack = malloc(stack_size);
    if (!f->stack) { free(f); return NULL; }
    f->entry = entry;
    f->arg   = arg;
    uintptr_t top = ((uintptr_t)f->stack + stack_size) & ~(uintptr_t)15;
#if defined(__x86_64__)
    uint64_t *sp = (uint64_t *)top;
    *--sp = 0;                                   /* fake return slot: entry sees rsp % 16 == 8 */
    *--sp = (uint64_t)(uintptr_t)psx_fiber_trampoline;   /* ret target */
    for (int i = 0; i < 6; i++) *--sp = 0;       /* rbp rbx r12 r13 r14 r15 */
    *--sp = 0x037F00001F80ull;                   /* mxcsr 0x1F80, x87 control word 0x037F */
    f->sp = sp;
#else
    uint64_t *sp = (uint64_t *)(top - 176);
    for (int i = 0; i < 22; i++) sp[i] = 0;
    sp[11] = (uint64_t)(uintptr_t)psx_fiber_trampoline;   /* x30 (lr) at [sp, #88] */
    f->sp = sp;
#endif
    return (psx_fiber_t)f;
}

void psx_fiber_switch(psx_fiber_t target)
{
    psx_fiber_impl* to   = (psx_fiber_impl*)target;
    psx_fiber_impl* from = s_current;
    if (!to || to == from) return;
    s_current = to;
    rr_ctx_switch(&from->sp, to->sp);
}

void psx_fiber_destroy(psx_fiber_t fiber)
{
    psx_fiber_impl* f = (psx_fiber_impl*)fiber;
    if (!f) return;
    free(f->stack);
    free(f);
}

#else /* POSIX: ucontext */
'''


def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'android_port: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)


def fibers(src):
    return _sub(src, '\n#else /* POSIX: ucontext */\n', '\n' + ANDROID_FIBERS)


if __name__ == '__main__':
    kind, inp, out = sys.argv[1], sys.argv[2], sys.argv[3]
    text = open(inp, encoding='utf-8').read()
    text = {'fibers': fibers}[kind](text)
    open(out, 'w', encoding='utf-8', newline='\n').write(text)
