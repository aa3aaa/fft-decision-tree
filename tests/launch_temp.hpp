// What the launcher's tests share: a temporary directory that removes itself, a file written
// whole, and a shell whose git has no global or system configuration.
#pragma once

#include "launch_git.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fcp::bench::launch {

struct temp_dir {
    std::string path;
    temp_dir()
    {
        const char *t = std::getenv("TMPDIR");
        std::string tmpl =
            std::string(t != nullptr && *t != '\0' ? t : "/tmp") + "/fcp_launch_test.XXXXXX";
        const char *p = mkdtemp(tmpl.data());
        EXPECT_NE(p, nullptr);
        path = p != nullptr ? p : "";
    }
    ~temp_dir()
    {
        if (!path.empty()) {
            run_process({"/bin/rm", "-rf", path}, {}, "");
        }
    }
    temp_dir(const temp_dir &) = delete;
    temp_dir &operator=(const temp_dir &) = delete;
};

inline void write_file(const std::string &path, const std::string &text)
{
    std::ofstream f(path, std::ios::binary);
    f << text;
}

// Git with no global or system configuration, as the tests' store runs it.
inline const env_list kGitEnv{{"GIT_CONFIG_GLOBAL", "/dev/null"}, {"GIT_CONFIG_NOSYSTEM", "1"}};

inline proc_result sh(const std::string &cmd, const std::string &cwd)
{
    return run_process({"/bin/sh", "-c", cmd}, kGitEnv, cwd);
}

} // namespace fcp::bench::launch
