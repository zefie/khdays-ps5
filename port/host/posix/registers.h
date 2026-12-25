/* The registers a crash or stall report reads of an interrupted thread (diag.c, io_guard.c), by system
 * and processor. The frame chain is the same on both processors: at the frame pointer, the caller's
 * frame pointer, then the return address. */
#ifndef KHDAYS_POSIX_REGISTERS_H
#define KHDAYS_POSIX_REGISTERS_H

#include <stdint.h>
#include <ucontext.h>

#if defined(__aarch64__)
#define KHDAYS_REGISTER_PC(context) ((uintptr_t)(context)->uc_mcontext.pc)
#define KHDAYS_REGISTER_LR(context) ((uintptr_t)(context)->uc_mcontext.regs[30])
#define KHDAYS_REGISTER_FP(context) ((uintptr_t)(context)->uc_mcontext.regs[29])
#elif defined(__x86_64__) && defined(__FreeBSD__) /* the PS5 */
/* FreeBSD has the registers 0x10 into the context; the console's own frame may pad the signal mask to 0x40.
 * The user code selector tells which (seen in the WebTV NXT port). */
static inline const mcontext_t *khdays_machine_context(const void *context)
{
    const mcontext_t *plain = (const mcontext_t *)((const char *)context + 0x10);
    const mcontext_t *padded = (const mcontext_t *)((const char *)context + 0x40);
    return plain->mc_cs == 0x43 ? plain : padded->mc_cs == 0x43 ? padded : 0;
}
static inline uintptr_t khdays_register(const void *context, int frame)
{
    const mcontext_t *m = khdays_machine_context(context);
    return m == 0 ? 0 : (uintptr_t)(frame ? m->mc_rbp : m->mc_rip);
}
#define KHDAYS_REGISTER_PC(context) khdays_register((context), 0)
#define KHDAYS_REGISTER_LR(context) ((uintptr_t)0) /* none: the return address is in the frame chain */
#define KHDAYS_REGISTER_FP(context) khdays_register((context), 1)
#elif defined(__x86_64__) && defined(__linux__)
/* by number: <ucontext.h> names them only under _GNU_SOURCE */
#define KHDAYS_REGISTER_PC(context) ((uintptr_t)(context)->uc_mcontext.gregs[16])
#define KHDAYS_REGISTER_LR(context) ((uintptr_t)0)
#define KHDAYS_REGISTER_FP(context) ((uintptr_t)(context)->uc_mcontext.gregs[10])
#else
#error "registers.h: this system's or processor's registers are not named here"
#endif

#endif
