#include <string.h>

#include "check.h"
#include "fcp/fcp.h"

FCPT_CASE(abi_version_matches_header)
{
    FCPT_CHECK(t, fcp_abi_version() == FCP_ABI_VERSION);
}

FCPT_CASE(every_status_has_its_own_name)
{
    static const fcp_status all[] = {FCP_OK, FCP_E_UNIMPLEMENTED};
    const size_t n = sizeof all / sizeof all[0];
    for (size_t i = 0; i < n; ++i) {
        const char *name = fcp_status_name(all[i]);
        FCPT_CHECK(t, name != NULL);
        FCPT_CHECK(t, strncmp(name, "FCP_", 4) == 0);
        FCPT_CHECK(t, strcmp(name, "FCP_UNKNOWN_STATUS") != 0);
        for (size_t j = 0; j < i; ++j)
            FCPT_CHECK(t, strcmp(name, fcp_status_name(all[j])) != 0);
    }
}

FCPT_CASE(unknown_status_has_a_name)
{
    FCPT_CHECK(t, strcmp(fcp_status_name((fcp_status)12345), "FCP_UNKNOWN_STATUS") == 0);
    FCPT_CHECK(t, strcmp(fcp_status_name((fcp_status)-1), "FCP_UNKNOWN_STATUS") == 0);
}
