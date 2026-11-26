/* core_config.h: build-time guards for the trusted core.
 *
 * core/CMakeLists.txt force-includes this header (-include) into every core translation unit, so
 * the guards and the poison list below come before the first line of each core file.
 */
#ifndef FCP_CORE_CONFIG_H
#define FCP_CORE_CONFIG_H

#if !defined(__clang__)
#error "the core is built with clang only"
#endif

/* The executor reads the blob's little-endian table data in place. */
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the core needs a little-endian target"
#endif

#if __STDC_HOSTED__
#error "the core is freestanding: build it with -ffreestanding"
#endif

/* The accuracy bound in docs/plan.md section 3 assumes IEEE-754 double arithmetic, rounded at
 * every operation, with NaN, infinity, signed zeros and subnormals honoured. Fused multiply-adds
 * are written explicitly with __builtin_fma.
 *
 * The control is the command line: core/CMakeLists.txt puts -fno-fast-math -fno-math-errno
 * -ffp-contract=off -fdenormal-fp-math=ieee after every other flag, which resets any fast-math
 * sub-flag given earlier (CMAKE_C_FLAGS included), and configure fails if a core source carries
 * flags of its own. This header adds what it can for builds outside CMake: #errors for the modes
 * that announce themselves, and pragmas that turn reassociation, reciprocals and contraction off.
 * It cannot see or undo -fno-honor-nans, -fno-honor-infinities, -fno-signed-zeros or
 * -fapprox-func given after the core flags, so such a build must use the core flags as given.
 *
 * float_control(precise, on) would undo those too, but it also brings back math-errno semantics:
 * __builtin_sqrt and __builtin_fma then compile to calls to libm's sqrt and fma, which the core
 * may not make. tools/selftest.sh checks that both stay instructions. */
#if defined(__FAST_MATH__)
#error "the core must not be built with -ffast-math"
#endif
#if defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
#error "the core must not assume finite math (-ffinite-math-only)"
#endif
#if !defined(__FLT_EVAL_METHOD__) || __FLT_EVAL_METHOD__ != 0
#error "the core needs FLT_EVAL_METHOD == 0 (no extended-precision intermediates)"
#endif
#if defined(__x86_64__) && !defined(__FMA__)
#error "x86-64 core needs -mfma: without it __builtin_fma is a call to libm's fma"
#endif
#pragma clang fp reassociate(off) reciprocal(off)
#pragma STDC FP_CONTRACT OFF

/* Identifiers the core may never use, as a fast compile-time error: any appearance after this
 * point fails, including split calls, macros that expand to them, taking their address, and using
 * the name for a variable, field or attribute argument (write __attribute__((__malloc__)), not
 * malloc). The list covers the common names; the guarantee that the built core calls nothing else
 * is tools/check_freestanding.sh. Copies and fills use __builtin_memcpy / __builtin_memset; fused
 * multiply-adds use __builtin_fma (one instruction on arm64, and on x86-64 with -mfma, which the
 * build adds). */
/* dynamic stack allocation: the stack bound must come from the frame sizes alone */
#pragma clang poison alloca __builtin_alloca __builtin_alloca_with_align
#pragma clang poison __builtin_alloca_uninitialized __builtin_alloca_with_align_uninitialized
/* heap */
#pragma clang poison malloc calloc realloc free aligned_alloc posix_memalign __builtin_malloc
#pragma clang poison __builtin_calloc __builtin_realloc __builtin_free
/* stdio and process control */
#pragma clang poison printf fprintf sprintf snprintf vprintf puts putchar fputs fwrite fopen
#pragma clang poison perror __builtin_printf abort exit _Exit quick_exit atexit __builtin_abort
#pragma clang poison setjmp longjmp _setjmp sigsetjmp siglongjmp
/* libc string routines by name */
#pragma clang poison memcpy memset memmove
/* libm: the common names, with float and long double variants where listed */
#pragma clang poison fma fmaf fmal sin sinf sinl cos cosf cosl tan tanf tanl sincos sincosf
#pragma clang poison sqrt sqrtf sqrtl cbrt cbrtf exp expf expl exp2 exp2f log logf logl log2
#pragma clang poison log2f log10 log10f pow powf powl hypot hypotf atan atanf atan2 atan2f
#pragma clang poison floor floorf ceil ceilf fabs fabsf round roundf trunc truncf fmod fmodf
#pragma clang poison copysign copysignf ldexp ldexpf frexp modf asin asinf acos acosf sinh cosh
#pragma clang poison tanh asinh acosh atanh expm1 log1p erf erfc tgamma lgamma remainder nextafter
#pragma clang poison scalbn nearbyint rint lround llround
/* builtins that lower to libm calls */
#pragma clang poison __builtin_sin __builtin_sinf __builtin_sinl __builtin_cos __builtin_cosf
#pragma clang poison __builtin_cosl __builtin_tan __builtin_tanf __builtin_sincos __builtin_exp
#pragma clang poison __builtin_expf __builtin_exp2 __builtin_log __builtin_logf __builtin_log2
#pragma clang poison __builtin_log10 __builtin_pow __builtin_powf __builtin_atan __builtin_atan2
#pragma clang poison __builtin_hypot __builtin_cbrt __builtin_fmod __builtin_fmodf
#pragma clang poison __builtin_ldexp __builtin_frexp __builtin_modf
/* custom sections and assembly could place writable state where check_freestanding.sh's section
 * test does not look, or hide calls from its symbol test */
#pragma clang poison section __section__ asm __asm __asm__
/* opting a function out of the sanitizers or the stack protector would hide it from the fuzz and
 * sanitizer builds */
#pragma clang poison no_sanitize __no_sanitize__ no_sanitize_address __no_sanitize_address__
#pragma clang poison no_address_safety_analysis __no_address_safety_analysis__
#pragma clang poison no_sanitize_memory __no_sanitize_memory__ no_sanitize_thread
#pragma clang poison __no_sanitize_thread__ no_sanitize_undefined __no_sanitize_undefined__
#pragma clang poison no_sanitize_coverage __no_sanitize_coverage__ no_stack_protector
#pragma clang poison __no_stack_protector__ disable_sanitizer_instrumentation
#pragma clang poison __disable_sanitizer_instrumentation__

#endif /* FCP_CORE_CONFIG_H */
