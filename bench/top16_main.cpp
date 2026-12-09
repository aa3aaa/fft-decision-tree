// fcp_top16: Stage B's top 16 plans of every train length (docs/fit.md section 4,
// docs/planners/top-plans.md), from a θ file such as fcp_prior writes. It times nothing and runs
// B2 on train lengths only.
//
//   fcp_top16 --theta THETA_FILE --out FILE [--n N]...
//
// FILE is a plan list as fcp_stageb reads it (docs/stage-b.md section 2): the header `n id tree`,
// then for each length its B1′ plans t01 to t08 and B2's plans t09 to t16. --n, repeated, takes
// those train lengths alone instead of all of them. A line per length goes to standard output.
//
// B2's features use feature_params' defaults, as fcp_fit does: the constants fcp_prior accepted
// when it wrote θ0 (b2.md's, or the bend-point rule's once a commit set them: docs/fit.md section
// 2). The θ file names them in a comment only.
//
// Exit codes: 0 written; 2 a usage error, an unreadable θ file, a length that is not a train
// length, or a search that failed (its step cap, or a cost that differs from its plan's); 8 FILE
// exists already or could not be written.
#include "b2_top.hpp"
#include "explain.hpp"
#include "lengths.hpp"
#include "plan_space.hpp"

#include "fcp/planner/tree.hpp"
#include "fit.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace {

int usage()
{
    std::cerr << "usage: fcp_top16 --theta THETA_FILE --out FILE [--n N]...\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp::planner;
    namespace bench = fcp::bench;
    namespace fit = fcp::model;
    std::string theta_file;
    std::string out;
    std::vector<std::uint64_t> only;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--theta" || a == "--out") && i + 1 < argc) {
            (a == "--theta" ? theta_file : out) = argv[++i];
        } else if (a == "--n" && i + 1 < argc) {
            const std::string v = argv[++i];
            if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos ||
                v.size() > 7) {
                return usage();
            }
            only.push_back(std::stoull(v));
        } else {
            return usage();
        }
    }
    if (theta_file.empty() || out.empty()) {
        return usage();
    }
    std::error_code exists_ec;
    if (std::filesystem::exists(out, exists_ec) || exists_ec) {
        std::cerr << "fcp_top16: " << out << " exists already or cannot be checked; nothing "
                  << "written\n";
        return 8;
    }

    model::theta theta{};
    std::vector<std::uint64_t> lengths;
    try {
        std::ifstream in(theta_file);
        if (!in) {
            std::cerr << "fcp_top16: cannot read " << theta_file << "\n";
            return 2;
        }
        theta = model::parse_theta(in);
        const bench::length_table &table = bench::length_table::builtin();
        if (only.empty()) {
            std::istringstream tsv{std::string(bench::builtin_lengths_text())};
            for (const fit::classed_length &c : fit::train_lengths(tsv)) {
                lengths.push_back(c.n);
            }
        } else {
            lengths = only;
        }
        for (std::size_t i = 0; i < lengths.size(); ++i) {
            const std::uint64_t n = lengths[i];
            if (std::find(lengths.begin(), lengths.begin() + static_cast<std::ptrdiff_t>(i), n) !=
                lengths.begin() + static_cast<std::ptrdiff_t>(i)) {
                std::cerr << "fcp_top16: " << n << " given twice\n";
                return 2;
            }
            if (table.of(n) != bench::split::train) {
                std::cerr << "fcp_top16: " << n << " is not a train length\n";
                return 2;
            }
        }
    } catch (const std::exception &e) {
        std::cerr << "fcp_top16: " << e.what() << "\n";
        return 2;
    }

    const model::fixed_theta q = model::to_fixed(theta);
    std::ostringstream list;
    list
        << "# Stage B's top 16 (docs/fit.md section 4): t01 to t08 by B1' op count, t09 to t16 by\n"
        << "# B2's prediction under the θ of " << theta_file << ", out of place. That θ:\n";
    std::istringstream theta_lines(model::theta_text(theta));
    for (std::string line; std::getline(theta_lines, line);) {
        list << "#   " << line << "\n";
    }
    list << "n\tid\ttree\n";
    std::cout << "n\tplans\tb1prime_steps\tb2_steps\tb2_no_plan\tb2_same_plan\tseconds\n";
    try {
        for (const std::uint64_t n : lengths) {
            const auto start = std::chrono::steady_clock::now();
            space::plan_space ps; // per length, as B2 builds its DP per length
            const model::top_plans t = model::stage_b_top(ps, n, q);
            const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
            for (const model::top_plan &p : t.plans) {
                list << n << "\t" << p.id << "\t" << to_text(p.f.chosen) << "\n";
            }
            std::cout << n << "\t" << t.plans.size() << "\t" << t.b1prime.steps << "\t"
                      << t.b2.steps << "\t" << t.b2.no_plan << "\t" << t.b2.same_plan << "\t"
                      << std::fixed << std::setprecision(2) << took.count() << std::endl;
        }
    } catch (const std::exception &e) {
        std::cerr << "fcp_top16: " << e.what() << "; nothing written\n";
        return 2;
    }

    // Written to FILE.partial, created here and nowhere else, then linked to FILE: link() fails if
    // FILE exists, so a file made while the searches ran is never replaced.
    const std::string tmp = out + ".partial";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        std::cerr << "fcp_top16: cannot create " << tmp << " (it may exist already)\n";
        return 8;
    }
    const std::string text = list.str();
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t w = ::write(fd, text.data() + done, text.size() - done);
        if (w <= 0) {
            break;
        }
        done += static_cast<std::size_t>(w);
    }
    const bool closed = ::close(fd) == 0;
    if (done != text.size() || !closed) {
        std::cerr << "fcp_top16: cannot write " << tmp << "\n";
        ::unlink(tmp.c_str());
        return 8;
    }
    if (::link(tmp.c_str(), out.c_str()) != 0) {
        std::cerr << "fcp_top16: cannot write " << out
                  << " (it may exist already); nothing written\n";
        ::unlink(tmp.c_str());
        return 8;
    }
    ::unlink(tmp.c_str());
    return 0;
}
