/* san_probe.h: a planted bug inside the core, built only into sanitizer and fuzz builds.
 *
 * The canaries in core_tests/ and fuzz/ are separate files, so they prove only that the toolchain
 * reports bugs. This function is compiled with the core's own flags; calling it with x >= 2^31
 * must produce UBSan's "left shift of ... cannot be represented" report, which exists only if the
 * core-only check unsigned-shift-base (FCP_CORE_SAN) reached the core target.
 */
#ifndef FCP_SAN_PROBE_H
#define FCP_SAN_PROBE_H

#include <stdint.h>

uint32_t fcp_san_probe_shl1(uint32_t x);

#endif /* FCP_SAN_PROBE_H */
