#include "core_config.h"

#include "fcp/fcp.h"

uint32_t fcp_abi_version(void)
{
    return FCP_ABI_VERSION;
}

const char *FCP_NULL_TERMINATED fcp_status_name(fcp_status s)
{
    /* No default case: -Wswitch-enum with -Werror makes a new status code without a name a
     * build error. */
    switch (s) {
    case FCP_OK:
        return "FCP_OK";
    case FCP_E_UNIMPLEMENTED:
        return "FCP_E_UNIMPLEMENTED";
    }
    return "FCP_UNKNOWN_STATUS";
}
