/* core_config.h: build-time guards for the trusted core. Every core .c file includes it first. */
#ifndef FCP_CORE_CONFIG_H
#define FCP_CORE_CONFIG_H

#if !defined(__clang__)
#error "the core is built with clang only"
#endif

#if __STDC_HOSTED__
#error "the core is freestanding: build it with -ffreestanding"
#endif

/* The accuracy bound in docs/plan.md section 3 assumes IEEE-754 double arithmetic, rounded at
 * every operation. Fused multiply-adds are written explicitly with __builtin_fma. */
#if defined(__FAST_MATH__)
#error "the core must not be built with -ffast-math"
#endif
#if !defined(__FLT_EVAL_METHOD__) || __FLT_EVAL_METHOD__ != 0
#error "the core needs FLT_EVAL_METHOD == 0 (no extended-precision intermediates)"
#endif
#pragma STDC FP_CONTRACT OFF

#endif /* FCP_CORE_CONFIG_H */
