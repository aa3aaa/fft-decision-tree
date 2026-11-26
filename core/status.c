/* core_config.h is force-included by the build; this guard proves it. */
#ifndef FCP_CORE_CONFIG_H
#error "core_config.h was not force-included: build the core through core/CMakeLists.txt"
#endif
#include "fcp/fcp.h"

uint32_t fcp_abi_version(void)
{
    return FCP_ABI_VERSION;
}

const char *FCP_NULL_TERMINATED fcp_status_name(fcp_status s)
{
    /* The cases come from FCP_STATUS_LIST, so every code has exactly its own name, and a
     * duplicated code value is a "duplicate case value" compile error. The switch is on the
     * 32-bit value itself: casting to the enum first would truncate under -fshort-enums and name
     * 256 as FCP_OK. */
#define FCP_STATUS_CASE(name, value)                                                               \
    case name:                                                                                     \
        return #name;
    switch (s) {
        FCP_STATUS_LIST(FCP_STATUS_CASE)
    default:
        break;
    }
#undef FCP_STATUS_CASE
    return "FCP_UNKNOWN_STATUS";
}
