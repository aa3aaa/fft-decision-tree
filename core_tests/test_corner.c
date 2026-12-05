/* test_corner.c: O3's arithmetic (core/corner.h) on every input, at widths small enough for that.
 *
 * load.c uses FCP_DEFINE_CORNER at uint64_t. The same source is defined here for narrow unsigned
 * types, and compared with the sum worked out in 64 bits, where it cannot wrap: the result must be
 * the corner when that fits the type, and "bad" must be set when it does not, and never otherwise.
 *   - 8 bits: every (off, count, stride) in each of the five terms, the others left at count 1.
 *   - 12 bits: every (count, stride) in one term, with ten offsets from 0 to 4095. The ctest cases
 *     corner_12_bits_full_0 to _15 (label exit-full) take every offset, each a sixteenth of them.
 *   - 2 bits: every input of all five terms together.
 */
#include <stdint.h>
#include <stdlib.h>

#include "check.h"
#include "corner.h"

/* _BitInt is C23; clang has it in C17 as an extension. */
#pragma clang diagnostic ignored "-Wbit-int-extension"
typedef unsigned _BitInt(2) u2;
typedef unsigned _BitInt(8) u8;
typedef unsigned _BitInt(12) u12;
FCP_DEFINE_CORNER(corner2, u2)
FCP_DEFINE_CORNER(corner8, u8)
FCP_DEFINE_CORNER(corner12, u12)

static int one_is_right(uint64_t got, uint32_t bad, uint64_t want, unsigned bits)
{
    const uint64_t limit = UINT64_C(1) << bits;
    return want < limit ? bad == 0 && got == want : bad == 1 && got == 0;
}

FCPT_CASE(corner_8_bits)
{
    uint64_t wrong = 0;
    uint64_t tried = 0;
    for (unsigned term = 0; term < FCP_CORNER_TERMS; ++term) {
        u8 count[FCP_CORNER_TERMS] = {1, 1, 1, 1, 1};
        u8 stride[FCP_CORNER_TERMS] = {255, 255, 255, 255, 255}; /* 0 times any stride is 0 */
        for (uint64_t off = 0; off < 256; ++off)
            for (uint64_t c = 1; c < 256; ++c)
                for (uint64_t s = 0; s < 256; ++s) {
                    count[term] = (u8)c;
                    stride[term] = (u8)s;
                    uint32_t bad = 0;
                    const uint64_t got = (uint64_t)corner8((u8)off, count, stride, &bad);
                    wrong += !one_is_right(got, bad, off + (c - 1) * s, 8);
                    ++tried;
                }
    }
    FCPT_CHECK(t, wrong == 0);
    FCPT_CHECK(t, tried == UINT64_C(5) * 256 * 255 * 256);
}

/* FCP_CORNER_SLICE=k takes the offsets k, k + 16, k + 32, ... */
FCPT_CASE(corner_12_bits)
{
    uint64_t first = 0;
    uint64_t step = 455; /* 4095 / 9 */
    uint64_t offsets = 10;
    const char *slice = getenv("FCP_CORNER_SLICE");
    if (slice != NULL) {
        char *end = NULL;
        first = strtoull(slice, &end, 10);
        FCPT_CHECK(t, end != slice && *end == '\0' && first < 16);
        step = 16;
        offsets = 256;
    }
    uint64_t wrong = 0;
    uint64_t tried = 0;
    u12 count[FCP_CORNER_TERMS] = {1, 1, 1, 1, 1};
    u12 stride[FCP_CORNER_TERMS] = {0};
    for (uint64_t off = first; off < 4096; off += step)
        for (uint64_t c = 1; c < 4096; ++c)
            for (uint64_t s = 0; s < 4096; ++s) {
                count[0] = (u12)c;
                stride[0] = (u12)s;
                uint32_t bad = 0;
                const uint64_t got = (uint64_t)corner12((u12)off, count, stride, &bad);
                wrong += !one_is_right(got, bad, off + (c - 1) * s, 12);
                ++tried;
            }
    FCPT_CHECK(t, wrong == 0);
    FCPT_CHECK(t, tried == offsets * 4095 * 4096);
}

/* Five terms at once: the sum of several terms can pass the width where no single one does. */
FCPT_CASE(corner_five_terms)
{
    uint64_t wrong = 0;
    uint64_t tried = 0;
    uint64_t fits = 0;
    for (uint32_t v = 0; v < UINT32_C(1) << 22; ++v) {
        u2 count[FCP_CORNER_TERMS];
        u2 stride[FCP_CORNER_TERMS];
        uint64_t want = v & 3u;
        uint32_t bits = v >> 2;
        int valid = 1;
        for (unsigned k = 0; k < FCP_CORNER_TERMS; ++k, bits >>= 4) {
            valid &= (bits & 3u) != 0; /* O1: every count is at least 1 */
            count[k] = (u2)(bits & 3u);
            stride[k] = (u2)(bits >> 2 & 3u);
            want += ((uint64_t)(bits & 3u) - 1) * (bits >> 2 & 3u);
        }
        if (!valid)
            continue;
        uint32_t bad = 0;
        const uint64_t got = (uint64_t)corner2((u2)(v & 3u), count, stride, &bad);
        wrong += !one_is_right(got, bad, want, 2);
        fits += want < 4;
        ++tried;
    }
    FCPT_CHECK(t, wrong == 0);
    FCPT_CHECK(t, tried == UINT64_C(4) * 12 * 12 * 12 * 12 * 12);
    FCPT_CHECK(t, fits > 0 && fits < tried);
}
