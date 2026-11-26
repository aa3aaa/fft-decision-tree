#include <stdint.h>
#include <string.h>

#include "check.h"
#include "fcp/fcp.h"

FCPT_CASE(abi_version_matches_header)
{
    FCPT_CHECK(t, fcp_abi_version() == FCP_ABI_VERSION);
}

FCPT_CASE(every_status_has_its_own_name)
{
#define FCPT_STATUS_ROW(name, value) {name, #name},
    static const struct {
        fcp_status code;
        const char *name;
    } all[] = {FCP_STATUS_LIST(FCPT_STATUS_ROW)};
#undef FCPT_STATUS_ROW
    const size_t n = sizeof all / sizeof all[0];
    for (size_t i = 0; i < n; ++i) {
        const char *name = fcp_status_name(all[i].code);
        FCPT_CHECK(t, name != NULL);
        FCPT_CHECK(t, strcmp(name, all[i].name) == 0);
        FCPT_CHECK(t, strncmp(name, "FCP_", 4) == 0);
        FCPT_CHECK(t, strcmp(name, "FCP_UNKNOWN_STATUS") != 0);
        for (size_t j = 0; j < i; ++j)
            FCPT_CHECK(t, strcmp(name, fcp_status_name(all[j].code)) != 0);
    }
}

FCPT_CASE(unknown_status_has_a_name)
{
    FCPT_CHECK(t, strcmp(fcp_status_name(12345u), "FCP_UNKNOWN_STATUS") == 0);
    FCPT_CHECK(t, strcmp(fcp_status_name(UINT32_MAX), "FCP_UNKNOWN_STATUS") == 0);
    /* Codes that alias real ones modulo 256 or 65536 (a truncating cast would name them). */
    FCPT_CHECK(t, strcmp(fcp_status_name(256u), "FCP_UNKNOWN_STATUS") == 0);
    FCPT_CHECK(t, strcmp(fcp_status_name(257u), "FCP_UNKNOWN_STATUS") == 0);
    FCPT_CHECK(t, strcmp(fcp_status_name(0x10000u), "FCP_UNKNOWN_STATUS") == 0);
}
