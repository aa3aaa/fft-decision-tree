/* plan.h: the loaded plan, internal to the core (load.c builds it, exec.c runs it).
 *
 * Arena layout, every part 64-byte aligned, every size a function of blob_len alone
 * (fcp_arena_size):
 *   [0]          struct fcp_plan
 *   [blob_off]   the blob copy, blob_len bytes; every later read of the blob reads this
 *   [ops_off]    the decoded op records, fcp_op_d[max_ops]
 *   [ivl_off]    I1's written-interval pool, load_ivl[2 * max_ops + 2], used only while loading
 * where max_ops = min(4096, (blob_len - 64) / 128), the most op records a blob of that length can
 * hold (format.md section 2.1: off_data = 64 + 16 n_buffers + 24 n_tables + 128 n_ops <= len).
 */
#ifndef FCP_CORE_PLAN_H
#define FCP_CORE_PLAN_H

#include <stdint.h>

#include "fcp/annot.h"
#include "fcp/fcp.h"

#define FCP_MAX_BUFFERS 16u
#define FCP_MAX_TABLES 64u
#define FCP_MAX_OPS 4096u
#define FCP_MAX_DIMS 4u
#define FCP_MAX_WORK (UINT64_C(1) << 34)
/* O1 caps every count, slot stride and inner at 2^28 (format.md section 5). */
#define FCP_MAX_FIELD (UINT32_C(1) << 28)
/* The most elements an invocation has in one slot: the largest radix of a GENERIC DFT. */
#define FCP_MAX_RADIX 64u
/* The staging area past the plan's SCRATCH for a GENERIC or INDEXED DFT op: two blocks of
 * FCP_MAX_RADIX elements (exec.c). */
#define FCP_STAGE_ELEMS (2u * FCP_MAX_RADIX)

#define FCP_HEADER_BYTES 64u
#define FCP_BUFFER_BYTES 16u
#define FCP_TABLE_BYTES 24u
#define FCP_OP_BYTES 128u
#define FCP_SLOT_BYTES 32u

enum fcp_buf_kind { FCP_BUF_IN = 0, FCP_BUF_OUT = 1, FCP_BUF_SCRATCH = 2 };
enum fcp_tab_kind { FCP_TAB_COMPLEX = 1, FCP_TAB_INDEX_U32 = 2 };
enum fcp_tab_flag { FCP_TAB_PERM = 1 };
enum fcp_slot_kind { FCP_SLOT_NONE = 0, FCP_SLOT_AFFINE = 1, FCP_SLOT_INDEXED = 2 };
enum fcp_opcode {
    FCP_OP_DFT = 1,
    FCP_OP_CMUL = 2,
    FCP_OP_COPY = 3,
    FCP_OP_ZERO = 4, /* 5 is no opcode */
    FCP_OP_ADDB = 6
};
enum fcp_dft_flag { FCP_DFT_TW_IN = 1, FCP_DFT_TW_OUT = 2, FCP_DFT_GENERIC = 4 };

typedef struct fcp_buf_d {
    uint32_t kind;
    uint32_t len;
    uint32_t work_off;
} fcp_buf_d;

typedef struct fcp_tab_d {
    uint32_t kind;
    uint32_t flags;
    uint32_t len;
    uint32_t bound;
    uint64_t data; /* byte offset of the table's data within the blob copy */
} fcp_tab_d;

typedef struct fcp_slot_d {
    uint32_t kind;
    uint32_t target;
    uint32_t index;
    uint32_t off;
    uint32_t inner;
    uint32_t strides[FCP_MAX_DIMS];
} fcp_slot_d;

typedef struct fcp_op_d {
    uint32_t opcode;
    uint32_t radix;
    uint32_t op_flags;
    uint32_t ndims;
    uint32_t pad; /* keeps the record a multiple of 8 bytes; always 0 */
    uint32_t counts[FCP_MAX_DIMS];
    fcp_slot_d dst;
    fcp_slot_d src;
    fcp_slot_d aux;
} fcp_op_d;

#define FCP_PLAN_TAG UINT64_C(0x31504C504346ACE5)

struct fcp_plan {
    uint64_t tag;
    const struct fcp_plan *self; /* where fcp_load built it; a moved arena fails fcp_execute */
    uint64_t arena_size;
    uint8_t *FCP_SIZED_BY(arena_size) arena; /* the whole arena, this struct included */
    uint64_t blob_off;
    uint64_t blob_len;
    uint64_t ops_off;
    uint64_t ivl_off;
    uint64_t max_ops;
    uint64_t work; /* W(P) */
    uint32_t n;
    uint32_t flags;
    uint32_t work_elems;      /* the header's */
    uint32_t exec_work_elems; /* what fcp_execute needs: work_elems, plus the staging area */
    uint32_t n_buffers;
    uint32_t n_tables;
    uint32_t n_ops;
    fcp_buf_d buffers[FCP_MAX_BUFFERS];
    fcp_tab_d tables[FCP_MAX_TABLES];
};

#endif /* FCP_CORE_PLAN_H */
