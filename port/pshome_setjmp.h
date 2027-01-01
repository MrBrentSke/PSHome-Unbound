/* pshome_setjmp.h -- the title's setjmp/longjmp (0x421E10 / 0x421F34) over the host stack.
 * The lifted bodies save and restore the guest registers; what they cannot do is
 * unwind the C++ frames in between, so the host jump is paired with them here.
 * Windows: a null frame makes longjmp restore the registers without SEH unwinding.
 * (The compiler builtins are no option there: clang restores a wrong frame pointer.) */
#pragma once
#include <setjmp.h>
#include <stdint.h>
struct alignas(16) PshJmp { jmp_buf env; };
extern PshJmp* pshome_jmp_env(uint32_t guest_buf, int create);
#ifdef _WIN32
#define PSH_HOST_SETJMP(j) _setjmp((j)->env, nullptr)
#define PSH_HOST_LONGJMP(j) longjmp((j)->env, 1)
#else
#define PSH_HOST_SETJMP(j) _setjmp((j)->env)
#define PSH_HOST_LONGJMP(j) _longjmp((j)->env, 1)
#endif
#define PSHOME_SETJMP(ctx, lrv) do { \
        const uint32_t b_ = ((uint32_t)(ctx)->gpr[3] + 15u) & ~15u; \
        (ctx)->lr = (lrv); func_00421E10(ctx); DRAIN_TRAMPOLINE(ctx); \
        if (PSH_HOST_SETJMP(pshome_jmp_env(b_, 1))) { /* back from longjmp: guest registers are already restored */ } \
    } while (0)
#define PSHOME_LONGJMP(ctx, lrv) do { \
        const uint32_t b_ = ((uint32_t)(ctx)->gpr[3] + 15u) & ~15u; \
        (ctx)->lr = (lrv); func_00421F34(ctx); DRAIN_TRAMPOLINE(ctx); \
        PSH_HOST_LONGJMP(pshome_jmp_env(b_, 0)); \
    } while (0)
