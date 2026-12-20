// fcp_freeze: the model freeze's two small files, and the check before its tag (docs/freeze.md;
// docs/prereg.md section 2). It times nothing.
//
//   fcp_freeze args --vdsp RULE --time-limit-s S --watchdog-s S [--max-load15 L] --out FILE
//   fcp_freeze builds --release FILE --release-b2 FILE --out FILE
//   fcp_freeze check [--remote NAME]
//
// args writes results/prereg/eval-args.tsv: every slot's options, with the paths of
// bench/freeze.hpp. builds writes results/prereg/builds.tsv from the outputs of
// tools/check_builds.sh for the two presets. check says, from the commit the checkout is at, what
// the tag model-v1 still needs: one line each, "ok" or "left".
//
// Exit status: 0 written, or nothing is left; 1 something is left; 2 a usage error, an unreadable
// input or a value refused; 3 the file cannot be written.
#include "freeze.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

namespace {

using namespace fcp::bench;

int usage(const std::string &why)
{
    std::fprintf(stderr,
                 "fcp_freeze: %s\n"
                 "usage: fcp_freeze args --vdsp RULE --time-limit-s S --watchdog-s S "
                 "[--max-load15 L] --out FILE\n"
                 "       fcp_freeze builds --release FILE --release-b2 FILE --out FILE\n"
                 "       fcp_freeze check [--remote NAME]\n",
                 why.c_str());
    return 2;
}

int write_new(const std::string &out, const std::string &text)
{
    std::FILE *f = std::fopen(out.c_str(), "wx");
    if (f == nullptr) {
        std::fprintf(stderr, "fcp_freeze: cannot create %s: %s\n", out.c_str(),
                     std::strerror(errno));
        return 3;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !written) {
        std::fprintf(stderr, "fcp_freeze: writing %s failed\n", out.c_str());
        return 3;
    }
    return 0;
}

std::string read_file(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in) {
        throw std::invalid_argument("cannot read " + path);
    }
    return ss.str();
}

} // namespace

int main(int argc, char **argv)
{
    std::signal(SIGPIPE, SIG_IGN);
    const std::string what = argc > 1 ? argv[1] : "";
    const std::map<std::string, std::set<std::string>> takes{
        {"args", {"--vdsp", "--time-limit-s", "--watchdog-s", "--max-load15", "--out"}},
        {"builds", {"--release", "--release-b2", "--out"}},
        {"check", {"--remote"}}};
    const auto options = takes.find(what);
    if (options == takes.end()) {
        return usage("it takes args, builds or check");
    }
    std::map<std::string, std::string> v;
    for (int i = 2; i < argc; i += 2) {
        if (options->second.count(argv[i]) == 0 || i + 1 >= argc ||
            !v.emplace(argv[i], argv[i + 1]).second) {
            return usage(std::string(argv[i]) +
                         " has no value, is there twice, or is not an "
                         "option of " +
                         what);
        }
    }
    for (const std::string &o : options->second) {
        if (o != "--max-load15" && o != "--remote" && v.count(o) == 0) {
            return usage(what + " needs " + o);
        }
    }
    try {
        if (what == "args") {
            return write_new(v["--out"], freeze::args_text({v["--vdsp"], v["--time-limit-s"],
                                                            v["--watchdog-s"], v["--max-load15"]}));
        }
        if (what == "builds") {
            return write_new(v["--out"], freeze::builds_text(read_file(v["--release"]),
                                                             read_file(v["--release-b2"])));
        }
        launch::git_store g;
        if (v.count("--remote") != 0) {
            g.remote = v["--remote"];
        }
        bool left = false;
        freeze::check_freeze(g, length_table::builtin(), [&left](const freeze::item &i) {
            std::printf("%-4s %s\n", i.ok ? "ok" : "left", i.what.c_str());
            std::fflush(stdout);
            left = left || !i.ok;
        });
        std::printf(left ? "not yet: model-v1 needs every line ok\n"
                         : "the commit is ready for the tag model-v1\n");
        return left ? 1 : 0;
    } catch (const std::exception &e) {
        return usage(e.what());
    }
}
