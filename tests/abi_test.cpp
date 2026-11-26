// The planner is C++ and links the C core, so the C header has to work unchanged from C++20.
#include "fcp/fcp.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>
#include <type_traits>

namespace {

TEST(Abi, VersionMatchesHeader)
{
    EXPECT_EQ(fcp_abi_version(), FCP_ABI_VERSION);
}

TEST(Abi, StatusIsAFixedWidthInteger)
{
    // A plain uint32_t, so C++ can hold codes this header does not name without UB.
    static_assert(std::is_same_v<fcp_status, std::uint32_t>);
}

TEST(Abi, StatusNamesFromCpp)
{
    EXPECT_EQ(std::string_view{fcp_status_name(FCP_OK)}, "FCP_OK");
    EXPECT_EQ(std::string_view{fcp_status_name(FCP_E_UNIMPLEMENTED)}, "FCP_E_UNIMPLEMENTED");
    // A code from a newer core: well-defined in C++ because fcp_status is not the enum type.
    EXPECT_EQ(std::string_view{fcp_status_name(fcp_status{999})}, "FCP_UNKNOWN_STATUS");
}

} // namespace
