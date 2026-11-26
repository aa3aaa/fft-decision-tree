// The planner is C++ and links the C core, so the C header has to work unchanged from C++20.
#include "fcp/fcp.h"

#include <gtest/gtest.h>

#include <string_view>
#include <type_traits>

namespace {

TEST(Abi, VersionMatchesHeader)
{
    EXPECT_EQ(fcp_abi_version(), FCP_ABI_VERSION);
}

TEST(Abi, StatusIsIntSized)
{
    // The status crosses the C/C++ boundary by value.
    static_assert(sizeof(fcp_status) == sizeof(int));
    static_assert(std::is_enum_v<fcp_status>);
}

TEST(Abi, StatusNamesFromCpp)
{
    EXPECT_EQ(std::string_view{fcp_status_name(FCP_OK)}, "FCP_OK");
    EXPECT_EQ(std::string_view{fcp_status_name(FCP_E_UNIMPLEMENTED)}, "FCP_E_UNIMPLEMENTED");
    EXPECT_EQ(std::string_view{fcp_status_name(static_cast<fcp_status>(999))},
              "FCP_UNKNOWN_STATUS");
}

} // namespace
