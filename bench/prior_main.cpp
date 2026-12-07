// fcp_prior: the Stage A prior (bench/prior.hpp, docs/fit.md section 2) from a run's cases.tsv,
// written as a θ file that fcp_explain and the fits read. It times nothing and plans no length:
// the features come from Stage A's own plans, the times from the file.
//
//   fcp_prior --cases results/dev/stage-a-1/cases.tsv --out FILE
//
// Exit codes: 0 written; 2 a usage error, an unreadable or malformed cases.tsv, or an incomplete
// run (more than 25% of its cases missing: docs/stage-a.md, "The run of record"); 8 FILE exists
// already or could not be written. The report goes to standard output.
#include "explain.hpp"
#include "lengths.hpp"
#include "prior.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int usage()
{
    std::cerr << "usage: fcp_prior --cases CASES_TSV --out THETA_FILE\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp;
    std::string cases;
    std::string out;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--cases" || a == "--out") && i + 1 < argc) {
            (a == "--cases" ? cases : out) = argv[++i];
        } else {
            return usage();
        }
    }
    if (cases.empty() || out.empty()) {
        return usage();
    }
    if (std::filesystem::exists(out)) {
        std::cerr << "fcp_prior: " << out << " exists already; nothing written\n";
        return 8;
    }
    bench::prior::prior_result r;
    try {
        std::ifstream in(cases);
        if (!in) {
            std::cerr << "fcp_prior: cannot read " << cases << "\n";
            return 2;
        }
        r = bench::prior::stage_a_prior(bench::length_table::builtin(),
                                        bench::prior::parse_cases(in));
    } catch (const std::exception &e) {
        std::cerr << "fcp_prior: " << e.what() << "\n";
        return 2;
    }
    std::cout << bench::prior::report(r);
    if (r.incomplete) {
        std::cerr << "fcp_prior: the run is incomplete (more than 25% of its cases missing); "
                     "nothing written\n";
        return 2;
    }
    std::ofstream o(out);
    o << "# The Stage A prior (docs/fit.md section 2), ns per unit of each feature\n"
      << "# from " << cases << ": " << r.used << " of " << r.plan_cases << " plan cases\n"
      << planner::model::theta_text(r.theta);
    o.close();
    if (!o) {
        std::cerr << "fcp_prior: cannot write " << out << "\n";
        return 8;
    }
    return 0;
}
