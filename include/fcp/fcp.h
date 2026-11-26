/* fcp.h: the C ABI of the trusted core.
 *
 * M0 ships only the version and status entry points. fcp_load (the plan verifier) and
 * fcp_execute (the executor) arrive in M1; see docs/plan.md section 2.
 */
#ifndef FCP_FCP_H
#define FCP_FCP_H

#include <stdint.h>

#include "fcp/annot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FCP_ABI_VERSION_MAJOR 0u
#define FCP_ABI_VERSION_MINOR 0u
#define FCP_ABI_VERSION ((FCP_ABI_VERSION_MAJOR << 16) | FCP_ABI_VERSION_MINOR)

/* Every rejection the core can report has its own code, so a test can name the rule it expects
 * to fire. Codes are stable once format v1 is frozen (M2). This list is the only place a code is
 * written down: the enumerators, the names and the tests are all generated from it. */
#define FCP_STATUS_LIST(X)                                                                         \
    X(FCP_OK, 0)                                                                                   \
    X(FCP_E_UNIMPLEMENTED, 1) /* the entry point exists but its milestone has not landed */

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

#ifdef __cplusplus
}
#endif

#endif /* FCP_FCP_H */
