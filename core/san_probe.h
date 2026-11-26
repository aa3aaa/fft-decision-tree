/* san_probe.h: planted bugs inside the core, built only into sanitizer and fuzz builds.
 *
 * The canaries in core_tests/ and fuzz/ are separate files, so they prove only that the toolchain
 * reports bugs. These functions are compiled with the core's own flags, and each one trips one
 * group of UBSan checks the core depends on. A report from each proves that group reached the
 * core target: the default -fsanitize=undefined group (signed overflow) and each core-only check
 * in FCP_CORE_SAN (unsigned wrap, implicit conversion, unsigned shift base). CMake refuses
 * per-source flags on core files, so what reaches this file reaches every core file.
 */
#ifndef FCP_SAN_PROBE_H
#define FCP_SAN_PROBE_H

#include <stdint.h>

/* signed-integer-overflow (the default UBSan group) for a + b out of range */
int32_t fcp_san_probe_add(int32_t a, int32_t b);
/* unsigned-integer-overflow for x == UINT32_MAX */
uint32_t fcp_san_probe_inc(uint32_t x);
/* implicit-conversion (integer truncation) for x > 255 */
uint8_t fcp_san_probe_narrow(uint32_t x);
/* unsigned-shift-base for x >= 2^31 */
uint32_t fcp_san_probe_shl1(uint32_t x);

#endif /* FCP_SAN_PROBE_H */
