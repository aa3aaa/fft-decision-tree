/* san_probe.c: see san_probe.h. Never part of a release build. */
#include "san_probe.h"

uint32_t fcp_san_probe_shl1(uint32_t x)
{
    return x << 1; /* the planted bug: shifts bits out of an unsigned value */
}
