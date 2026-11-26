/* core_config.h is force-included by the build. */
#include "fcp/fcp.h"

uint32_t fcp_abi_version(void)
{
    return FCP_ABI_VERSION;
}

const char *FCP_NULL_TERMINATED fcp_status_name(fcp_status s)
{
    /* The cases come from FCP_STATUS_LIST, so every code has exactly its own name, and a
     * duplicated code value is a "duplicate case value" compile error. */
#define FCP_STATUS_CASE(name, value)                                                               \
    case name:                                                                                     \
        return #name;
    switch ((enum fcp_status_code)s) {
        FCP_STATUS_LIST(FCP_STATUS_CASE)
    }
#undef FCP_STATUS_CASE
    return "FCP_UNKNOWN_STATUS";
}
