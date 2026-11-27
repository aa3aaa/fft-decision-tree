// The ExitFull convention of fcp_m2_tests (tests/CMakeLists.txt): a suite whose name ends in
// ExitFull gets the label exit-full, which only the presets dev-exit-full and ci-linux-exit-full
// run. This case is the convention's canary until M2 PR P12 adds real ExitFull cases: CI's
// linux-clang job fails unless ctest --preset ci-linux-exit-full registers it and
// ctest --preset ci-linux does not (ci.yml), so the split cannot break silently. It plans nothing,
// and a run of it checks nothing more than that it ran.
#include <gtest/gtest.h>

namespace {

TEST(ScaffoldExitFull, IsRegisteredUnderExitFullOnly)
{
    SUCCEED();
}

} // namespace
