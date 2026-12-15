// fcp_sample: Stage B's training sample (docs/fit.md section 4, docs/planners/sample.md) from
// fcp_top16's list: each seed's plan list for fcp_fit, and their union for fcp_stageb. It times
// nothing and reads no model.
//
//   fcp_sample --top16 FILE --out DIR
//
// FILE is fcp_top16's plan list: the header `n id tree`, lines starting with `#` skipped, and 16
// plans of every length, each a train length. DIR must exist and hold none of the four files
// written there: seed1.tsv, seed2.tsv and seed3.tsv (each seed's 32 plans of every length) and
// union.tsv (the plans of the three, each once). A line per length and seed goes to standard
// output: the draws of the random plans and of the neighbours, those drawn again for having no
// plan or for a repeat, the places left empty, and the seconds taken.
//
// Exit codes: 0 written; 2 a usage error, an unreadable list, a length that is not a train length
// or has other than 16 plans, or a draw that failed; 8 a file exists already or could not be
// written. Either all four files are written or none.
#include "neighbours.hpp"
#include "plan_space.hpp"
#include "random_plans.hpp"
#include "sample.hpp"

#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace {

using namespace fcp::planner;
using namespace fcp::planner::sample;

int usage()
{
    std::cerr << "usage: fcp_sample --top16 FILE --out DIR\n";
    return 2;
}

// Writes text to path.partial, created here, then links it to path: link() fails if path exists.
bool write_new(const std::string &path, const std::string &text)
{
    const std::string tmp = path + ".partial";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        return false;
    }
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t w = ::write(fd, text.data() + done, text.size() - done);
        if (w <= 0) {
            break;
        }
        done += static_cast<std::size_t>(w);
    }
    const bool ok =
        ::close(fd) == 0 && done == text.size() && ::link(tmp.c_str(), path.c_str()) == 0;
    ::unlink(tmp.c_str());
    return ok;
}

} // namespace

int main(int argc, char **argv)
{
    std::string top16, dir;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (i + 1 >= argc) {
            return usage();
        }
        if (a == "--top16" && top16.empty()) {
            top16 = argv[++i];
        } else if (a == "--out" && dir.empty()) {
            dir = argv[++i];
        } else {
            return usage();
        }
    }
    if (top16.empty() || dir.empty()) {
        return usage();
    }
    const std::string names[4] = {"seed1.tsv", "seed2.tsv", "seed3.tsv", "union.tsv"};
    for (const std::string &name : names) {
        if (::access((dir + "/" + name).c_str(), F_OK) == 0) {
            std::cerr << "fcp_sample: " << dir << "/" << name << " exists already\n";
            return 8;
        }
    }

    // The top plans, by length in the list's order.
    std::vector<std::uint64_t> order;
    std::map<std::uint64_t, std::vector<listed>> tops;
    try {
        std::ifstream in(top16);
        if (!in) {
            std::cerr << "fcp_sample: cannot read " << top16 << "\n";
            return 2;
        }
        std::string line;
        bool header = false;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') {
                continue;
            }
            if (!header) {
                if (line != "n\tid\ttree") {
                    std::cerr << "fcp_sample: the list's header is not `n id tree`\n";
                    return 2;
                }
                header = true;
                continue;
            }
            const std::size_t a = line.find('\t');
            const std::size_t b = a == std::string::npos ? a : line.find('\t', a + 1);
            if (b == std::string::npos) {
                std::cerr << "fcp_sample: a line without three fields: " << line << "\n";
                return 2;
            }
            const std::uint64_t n = std::stoull(line.substr(0, a));
            if (std::to_string(n) != line.substr(0, a) ||
                fcp::prereg::split_of(n) != fcp::prereg::split::train) {
                std::cerr << "fcp_sample: " << line.substr(0, a) << " is not a train length\n";
                return 2;
            }
            if (tops.find(n) == tops.end()) {
                order.push_back(n);
            }
            tops[n].push_back({line.substr(a + 1, b - a - 1), from_text(line.substr(b + 1))});
        }
        if (!header || order.empty()) {
            std::cerr << "fcp_sample: no plans in " << top16 << "\n";
            return 2;
        }
    } catch (const std::exception &e) {
        std::cerr << "fcp_sample: " << top16 << ": " << e.what() << "\n";
        return 2;
    }

    std::ostringstream lists[4];
    for (int f = 1; f <= 3; ++f) {
        lists[f - 1] << "# Stage B's sample (docs/fit.md section 4), seed " << f
                     << ": the top 16 of " << top16
                     << ", 6 random plans and 10 neighbours per length, out of place.\n"
                     << "n\tid\ttree\n";
    }
    lists[3] << "# Stage B's sample (docs/fit.md section 4): the plans of seeds 1 to 3, each once, "
             << "from the top 16 of " << top16 << ", out of place.\n"
             << "n\tid\ttree\n";
    std::cout << "n\tseed\trandom_draws\trandom_no_plan\trandom_repeats\trandom_empty\t"
              << "near_draws\tnear_no_plan\tnear_repeats\tnear_empty\tshared\tseconds\n";
    space::plan_space s;
    const generator g = [](std::uint64_t start) -> std::function<std::uint64_t()> {
        return [st = fcp::ref::SplitMix64(start)]() mutable { return st.next(); };
    };
    try {
        for (const std::uint64_t n : order) {
            const auto t0 = std::chrono::steady_clock::now();
            const length_draw d = draw_length(s, n, tops[n], g);
            const std::chrono::duration<double> took = std::chrono::steady_clock::now() - t0;
            for (int f = 1; f <= 3; ++f) {
                for (const listed &l : seed_list(d, f)) {
                    lists[f - 1] << n << "\t" << l.id << "\t" << to_text(l.t) << "\n";
                }
                const seed_draw &sd = d.seeds[static_cast<std::size_t>(f - 1)];
                std::cout << n << "\t" << f << "\t" << sd.random_st.draws << "\t"
                          << sd.random_st.no_plan << "\t" << sd.random_st.repeats << "\t"
                          << sd.random_st.empty << "\t" << sd.near_st.draws << "\t"
                          << sd.near_st.no_plan << "\t" << sd.near_st.repeats << "\t"
                          << sd.near_st.empty << "\t" << d.shared << "\t" << std::fixed
                          << std::setprecision(2) << took.count() << std::endl;
            }
            for (const listed &l : union_list(d)) {
                lists[3] << n << "\t" << l.id << "\t" << to_text(l.t) << "\n";
            }
        }
    } catch (const std::exception &e) {
        std::cerr << "fcp_sample: " << e.what() << "; nothing written\n";
        return 2;
    }

    for (int i = 0; i < 4; ++i) {
        if (!write_new(dir + "/" + names[i], lists[i].str())) {
            std::cerr << "fcp_sample: cannot write " << dir << "/" << names[i]
                      << " (it may exist already)";
            for (int j = 0; j < i; ++j) {
                ::unlink((dir + "/" + names[j]).c_str());
            }
            std::cerr << "; nothing written\n";
            return 8;
        }
    }
    return 0;
}
