/* load_harness.c: CBMC's bounded proof of fcp_load (docs/plan.md section 5, item 8).
 *
 * tools/cbmc_load.py runs it once for each blob length FCP_CBMC_BLOB_LEN up to its bound. For
 * that length, every content of the blob and every arena size up to fcp_arena_size(blob_len),
 * CBMC proves that:
 *   - every access through the blob pointer is inside [0, blob_len), and fcp_load changes no byte
 *     of the blob;
 *   - with an arena of fcp_arena_size(blob_len) bytes, every access through the arena pointer is
 *     inside it;
 *   - a smaller arena is refused with FCP_E_ARENA_SIZE, and no byte of it is written;
 *   - no signed overflow, undefined shift, division by zero or out-of-bounds array index happens,
 *     and every loop ends within the bound the tool gives it;
 *   - fcp_load returns a plan exactly when the status is FCP_OK, and the plan is at the arena's
 *     start.
 * The blob and the arena are separate objects of exactly blob_len and fcp_arena_size(blob_len)
 * bytes, so CBMC's pointer checks are those two ranges. One byte, anywhere, stands for every byte
 * of the blob or the arena that must not change.
 *
 * The arena has the type struct cbmc_arena, which lays it out as load_layout_for in core/load.c
 * does, so that CBMC tracks the plan's fields one by one. That changes nothing about which accesses
 * are in bounds: the arena is one object of fcp_arena_size(blob_len) bytes either way, which the
 * harness asserts. In an untyped arena, the pointer that fcp_load stores in the plan (pl->arena),
 * and reads back for every later access, becomes 8 bytes CBMC cannot see through, and every access
 * a choice over the whole arena: too large to solve.
 *
 * With FCP_CBMC_REACH it adds one assertion that must fail: that no blob loads. CBMC's
 * counterexample is then a plan of FCP_CBMC_BLOB_LEN bytes that loads, which shows that the length
 * holds plans that pass every rule and that the assumptions below can all hold at once.
 *
 * With FCP_CBMC_PAST_ARENA it writes the byte just past fcp_arena_size(blob_len), which CBMC must
 * report: the typed arena ends where the loader's arena ends, so no access past it is hidden. */
#include <stddef.h>
#include <stdint.h>

#include "fcp/fcp.h"
#include "plan.h"

#ifndef FCP_CBMC_BLOB_LEN
#error "define FCP_CBMC_BLOB_LEN, the blob length this run covers"
#endif

/* load_layout_for's max_ops for this length (it caps at FCP_MAX_OPS, far above any bound here). */
#define CBMC_OPS                                                                                   \
    ((FCP_CBMC_BLOB_LEN) >= FCP_HEADER_BYTES                                                       \
         ? ((FCP_CBMC_BLOB_LEN) - FCP_HEADER_BYTES) / FCP_OP_BYTES                                 \
         : 0u)
#if CBMC_OPS > FCP_MAX_OPS
#error "FCP_CBMC_BLOB_LEN is too large for this model of the arena"
#endif

/* The plan, the blob's copy, the decoded ops and the interval pool, each from a multiple of 64
 * bytes; the struct's size is rounded up to 64 as well. A part of no bytes is left out. */
struct cbmc_arena {
    struct fcp_plan plan;
#if FCP_CBMC_BLOB_LEN > 0
    _Alignas(64) uint8_t blob[FCP_CBMC_BLOB_LEN];
#endif
#if CBMC_OPS > 0
    _Alignas(64) fcp_op_d ops[CBMC_OPS];
#endif
    _Alignas(64) uint64_t ivl[3u * (2u * CBMC_OPS + 2u)]; /* load_ivl is {set, lo, hi} */
};

/* CBMC's own models: malloc gives a fresh object of exactly that size, of the type the size names,
 * and a function with no body returns any value. */
void *malloc(size_t size);
uint64_t nondet_u64(void);

void harness(void)
{
    const uint64_t blob_len = FCP_CBMC_BLOB_LEN;
    const uint8_t *blob = malloc(blob_len);
    __CPROVER_assume(blob != NULL);
    const uint64_t i = nondet_u64();
    __CPROVER_assume(blob_len == 0 || i < blob_len);
    const uint8_t blob_byte = blob_len == 0 ? 0 : blob[i];

    struct cbmc_arena *arena = malloc(sizeof(struct cbmc_arena));
    __CPROVER_assume(arena != NULL);
    __CPROVER_assume((uintptr_t)arena % FCP_ARENA_ALIGN == 0u);
    const uint64_t need = fcp_arena_size(blob_len);
    __CPROVER_assert(need == sizeof(struct cbmc_arena),
                     "the arena is fcp_arena_size(blob_len) bytes");
    const uint64_t arena_size = nondet_u64();
    __CPROVER_assume(arena_size <= need);
    const uint64_t j = nondet_u64();
    __CPROVER_assume(j < need);
    const uint8_t arena_byte = ((const uint8_t *)arena)[j];
#ifdef FCP_CBMC_PAST_ARENA
    ((uint8_t *)arena)[need] = 0u;
    __CPROVER_assume(0);
#endif

    const fcp_plan *plan = NULL;
    const fcp_status s = fcp_load(blob_len, blob, arena_size, arena, &plan);
    __CPROVER_assert((s == FCP_OK) == (plan != NULL), "a plan exactly when the status is OK");
    __CPROVER_assert(plan == NULL || (const void *)plan == (const void *)arena,
                     "the plan starts the arena");
    __CPROVER_assert(blob_len == 0 || blob[i] == blob_byte, "the blob is unchanged");
    __CPROVER_assert(arena_size == need ||
                         (s == FCP_E_ARENA_SIZE && ((const uint8_t *)arena)[j] == arena_byte),
                     "a smaller arena is refused, and nothing in it is written");
#ifdef FCP_CBMC_REACH
    __CPROVER_assert(s != FCP_OK, "reach: no blob loads");
#endif
}
