/* san_probe.c: see san_probe.h. Never part of a release build. */
#ifndef FCP_CORE_CONFIG_H
#error "core_config.h was not force-included: build the core through core/CMakeLists.txt"
#endif
#include "san_probe.h"

int32_t fcp_san_probe_add(int32_t a, int32_t b)
{
    return a + b;
}

uint32_t fcp_san_probe_inc(uint32_t x)
{
    return x + 1u;
}

uint8_t fcp_san_probe_narrow(uint32_t x)
{
    uint8_t r = 0;
    r += x; /* compound assignment: -Wconversion is silent, the sanitizer is not */
    return r;
}

uint32_t fcp_san_probe_shl1(uint32_t x)
{
    return x << 1;
}
