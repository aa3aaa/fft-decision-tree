/* fcp.h: the C ABI of the trusted core.
 *
 * fcp_load checks a plan blob against docs/format.md and builds a plan in caller memory (the
 * arena); fcp_execute runs a loaded plan. Neither allocates, and the core keeps no state of its
 * own. docs/threat-model.md states what each call guarantees and what it assumes.
 */
#ifndef FCP_FCP_H
#define FCP_FCP_H

#include <stdint.h>

#include "fcp/annot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FCP_ABI_VERSION_MAJOR 0u
#define FCP_ABI_VERSION_MINOR 1u
#define FCP_ABI_VERSION ((FCP_ABI_VERSION_MAJOR << 16) | FCP_ABI_VERSION_MINOR)

/* Every rejection the core can report has its own code, so a test can name the rule it expects
 * to fire. Codes are stable: format v1 is frozen (M2). The enumerators and the names are
 * generated from this list. core_tests/golden/MANIFEST.tsv writes the codes of fcp_load's rules
 * (0 and 16 to 38) down a second time, and core_tests/test_status.c the others, so that a change of
 * one here is seen. */
#define FCP_STATUS_LIST(X)                                                                         \
    X(FCP_OK, 0)                                                                                   \
    X(FCP_E_UNIMPLEMENTED, 1) /* the entry point exists but its milestone has not landed */        \
    X(FCP_E_NULL, 2)          /* a required pointer argument is NULL */                            \
    X(FCP_E_ARENA_ALIGN, 3)   /* the arena is not FCP_ARENA_ALIGN-aligned */                       \
    X(FCP_E_ARENA_SIZE, 4)    /* the arena is smaller than fcp_arena_size(blob_len) */             \
    X(FCP_E_BLOB_SIZE, 5)     /* blob_len is above FCP_MAX_BLOB_BYTES */                           \
    X(FCP_E_INTERNAL, 6)      /* a core bug: read past the blob copy, full pool, or no codelet */  \
    X(FCP_E_H1_HEADER, 16)    /* short blob, or bad magic, version or header_size */               \
    X(FCP_E_H2_SIZE_FLAGS,                                                                         \
      17)                  /* total_size != blob_len, or reserved header bytes or flag bits set */ \
    X(FCP_E_H3_LIMITS, 18) /* n, work_elems or a section count out of range */                     \
    X(FCP_E_H4_OFFSETS, 19)         /* a section offset is not where format.md puts it */          \
    X(FCP_E_B1_BUFFER, 20)          /* buffer kind, length or reserved field invalid */            \
    X(FCP_E_S1_SCRATCH_RANGE, 21)   /* a SCRATCH range is outside the work area */                 \
    X(FCP_E_S2_SCRATCH_OVERLAP, 22) /* two SCRATCH ranges overlap */                               \
    X(FCP_E_T1_TABLE, 23)       /* table kind, flags, length, bound or reserved field invalid */   \
    X(FCP_E_T2_TABLE_DATA, 24)  /* table data not contiguous from off_data, or padding not zero */ \
    X(FCP_E_T3_INDEX_BOUND, 25) /* an INDEX_U32 entry is not below its bound */                    \
    X(FCP_E_T4_PERM, 26)        /* a PERM table is not a permutation */                            \
    X(FCP_E_O1_OP,                                                                                 \
      27) /* unknown opcode, or radix, op_flags, ndims or counts invalid or not canonical */       \
    X(FCP_E_O2_SLOT, 28)   /* a slot's kind or target does not fit the opcode */                   \
    X(FCP_E_O3_BOUNDS, 29) /* a slot's largest address is outside its target */                    \
    X(FCP_E_O4_INDEX_TARGET,                                                                       \
      30)                      /* an INDEXED slot's table can name elements outside its buffer */  \
    X(FCP_E_D1_DENSE, 31)      /* a DST does not tile an interval densely */                       \
    X(FCP_E_D2_SCATTER, 32)    /* an INDEXED DST does not scatter through a whole PERM table */    \
    X(FCP_E_D3_DST_TARGET, 33) /* a DST names IN */                                                \
    X(FCP_E_A1_ALIAS, 34)      /* DST and SRC overlap without being the same slot */               \
    X(FCP_E_A2_AUX_ALIAS, 35)  /* AUX overlaps DST */                                              \
    X(FCP_E_I1_UNINIT, 36)     /* an op reads an element that no earlier op wrote */               \
    X(FCP_E_W1_WORK, 37)       /* the plan's work W(P) is above 2^34 element-steps */              \
    X(FCP_E_F1_OUT, 38)        /* the ops leave part of OUT unwritten */                           \
    X(FCP_E_EXEC_PLAN, 64)     /* not a plan that fcp_load returned, or its arena moved */         \
    X(FCP_E_EXEC_LENGTH, 65) /* n differs from the plan's n, or work_elems is below the plan's */  \
    X(FCP_E_EXEC_ALIGN, 66)  /* a buffer pointer is not 8-byte aligned */                          \
    X(FCP_E_EXEC_ALIAS,                                                                            \
      67) /* buffers overlap, or in and out do not match the plan's IN_PLACE flag */

/* A status crosses the ABI as a plain 32-bit integer, not as the enum type. C++ may then hold any
 * value, including a code this header does not name (one from a newer core), without undefined
 * behaviour, and -fshort-enums cannot change its size. */
typedef uint32_t fcp_status;

#define FCP_STATUS_ENUMERATOR(name, value) name = (value),
enum fcp_status_code { FCP_STATUS_LIST(FCP_STATUS_ENUMERATOR) };
#undef FCP_STATUS_ENUMERATOR

/* The ABI version the library was built with; compare it with FCP_ABI_VERSION. */
uint32_t fcp_abi_version(void);

/* A static, NUL-terminated name for s, such as "FCP_OK". Values that are not a status code
 * return "FCP_UNKNOWN_STATUS". Never returns NULL. */
const char *FCP_NULL_TERMINATED fcp_status_name(fcp_status s);

/* Limits of plan format v1 (docs/format.md sections 1 and 5). */
#define FCP_MAX_N (1u << 28)
#define FCP_MAX_BLOB_BYTES (UINT64_C(1) << 31)
/* fcp_load needs the arena aligned to this many bytes. */
#define FCP_ARENA_ALIGN 64u

/* A loaded plan. The type is incomplete: only fcp_load makes one. It lives in the arena, which
 * must stay untouched and in place for as long as the plan is used. */
typedef struct fcp_plan fcp_plan;

/* The arena size fcp_load needs for a blob of blob_len bytes, or 0 if blob_len is above
 * FCP_MAX_BLOB_BYTES. It depends on blob_len alone and never reads a blob, so there is no
 * window between asking for the size and loading. */
uint64_t fcp_arena_size(uint64_t blob_len);

/* Copies the blob into the arena once, checks only that copy against every rule of
 * docs/format.md section 6, and on success sets *plan to the plan built in the arena. On any
 * failure *plan is NULL and the status names the first rule that failed. */
fcp_status fcp_load(uint64_t blob_len, const uint8_t *FCP_SIZED_BY(blob_len) blob,
                    uint64_t arena_size, void *FCP_SIZED_BY(arena_size) arena,
                    const fcp_plan **plan);

/* Header values of a loaded plan. */
uint32_t fcp_plan_n(const fcp_plan *plan);
uint32_t fcp_plan_flags(const fcp_plan *plan); /* FCP_PLAN_INVERSE, FCP_PLAN_IN_PLACE */
uint32_t fcp_plan_work_elems(const fcp_plan *plan);
/* W(P): the element-steps one fcp_execute performs (docs/format.md section 5). */
uint64_t fcp_plan_work(const fcp_plan *plan);

#define FCP_PLAN_INVERSE 1u
#define FCP_PLAN_IN_PLACE 2u

/* Runs a loaded plan: out = DFT(in) in the plan's direction, unnormalised. Every array is n (or
 * work_elems) doubles, 8-byte aligned. Without IN_PLACE the six arrays must be pairwise
 * disjoint; with it, in_re == out_re and in_im == out_im, and the work arrays are disjoint from
 * those and from each other. work_re and work_im may be NULL when work_elems is 0.
 *
 * Threads: fcp_execute writes to neither the plan nor its arena, so any number of threads may run
 * one plan at the same time. Each needs output and work arrays of its own; they may share the
 * input. Several fcp_load may also run at once, each with its own arena, even from one blob. The
 * caller sees to it that fcp_load has returned before another thread uses its plan. */
fcp_status fcp_execute(const fcp_plan *plan, uint64_t n, const double *FCP_COUNTED_BY(n) in_re,
                       const double *FCP_COUNTED_BY(n) in_im, double *FCP_COUNTED_BY(n) out_re,
                       double *FCP_COUNTED_BY(n) out_im, uint64_t work_elems,
                       double *FCP_COUNTED_BY(work_elems) work_re,
                       double *FCP_COUNTED_BY(work_elems) work_im);

#ifdef __cplusplus
}
#endif

#endif /* FCP_FCP_H */
