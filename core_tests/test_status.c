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

/* A caller compiled against an older header compares numbers, so a code never changes its meaning.
 * core_tests/golden/MANIFEST.tsv writes down the codes that a blob can give (0 and 16 to 38). These
 * are the others, as numbers on purpose. A new code gets a row here or a golden blob. */
FCPT_CASE(codes_no_blob_gives_are_the_ones_written_here)
{
    static const struct {
        uint32_t code;
        const char *name;
    } pinned[] = {
        {1, "FCP_E_UNIMPLEMENTED"}, {2, "FCP_E_NULL"},         {3, "FCP_E_ARENA_ALIGN"},
        {4, "FCP_E_ARENA_SIZE"},    {5, "FCP_E_BLOB_SIZE"},    {6, "FCP_E_INTERNAL"},
        {64, "FCP_E_EXEC_PLAN"},    {65, "FCP_E_EXEC_LENGTH"}, {66, "FCP_E_EXEC_ALIGN"},
        {67, "FCP_E_EXEC_ALIAS"},
    };
    const size_t n = sizeof pinned / sizeof pinned[0];
    for (size_t i = 0; i < n; ++i)
        FCPT_CHECK(t, strcmp(fcp_status_name(pinned[i].code), pinned[i].name) == 0);

#define FCPT_STATUS_CODE(name, value) name,
    static const uint32_t all[] = {FCP_STATUS_LIST(FCPT_STATUS_CODE)};
#undef FCPT_STATUS_CODE
    for (size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
        int written = all[i] == 0 || (all[i] >= 16 && all[i] <= 38); /* in the manifest */
        for (size_t j = 0; j < n; ++j)
            written |= all[i] == pinned[j].code;
        FCPT_CHECK(t, written);
    }
}
