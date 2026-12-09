// fcp_prior: the Stage A prior (bench/prior.hpp, docs/fit.md section 2) from a run's cases.tsv,
// written as a θ file that fcp_explain and the fits read. It times nothing and plans no length:
// the features come from Stage A's own plans, the times from the file.
//
//   fcp_prior --cases results/dev/stage-a-1/cases.tsv --out FILE
//
// It first applies the bend-point rule (bench/bends.hpp) to the run's bw.copy cases, and fits θ0
// with the constants it gives. Every other tool takes the constants from feature_params' defaults
// (planner/features.hpp), so θ0 is written only when those defaults are the rule's constants.
//
// Exit codes: 0 written; 2 a usage error, an unreadable or malformed cases.tsv, or an incomplete
// run (more than 25% of its cases missing: docs/stage-a.md, "The run of record"); 3 the rule's
// constants are not feature_params' defaults: set the defaults to them, rebuild and run again;
// 8 FILE exists already or could not be written. Nothing is written unless the code is 0. The
// report goes to standard output.
#include "bends.hpp"
#include "explain.hpp"
#include "lengths.hpp"
#include "prior.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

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
    bench::bends::bend_result bends;
    bench::prior::prior_result r;
    try {
        std::ifstream in(cases);
        if (!in) {
            std::cerr << "fcp_prior: cannot read " << cases << "\n";
            return 2;
        }
        const std::vector<bench::prior::case_line> rows = bench::prior::parse_cases(in);
        const bench::length_table &table = bench::length_table::builtin();
        bends = bench::bends::bend_points(table, rows);
        r = bench::prior::stage_a_prior(table, rows, bends.params);
    } catch (const std::exception &e) {
        std::cerr << "fcp_prior: " << e.what() << "\n";
        return 2;
    }
    std::cout << bench::bends::report(bends) << bench::prior::report(r);
    if (r.incomplete) {
        std::cerr << "fcp_prior: the run is incomplete (more than 25% of its cases missing); "
                     "nothing written\n";
        return 2;
    }
    const planner::model::feature_params built{};
    if (bends.params != built) {
        std::cerr << "fcp_prior: the bend-point rule gives T1 = " << bends.params.l2_bytes
                  << " and T2 = " << bends.params.dram_bytes
                  << " bytes, but feature_params' defaults (planner/features.hpp) are "
                  << built.l2_bytes << " and " << built.dram_bytes
                  << ": set them to the rule's, rebuild and run again; nothing written\n";
        return 3;
    }
    std::ofstream o(out);
    o << "# The Stage A prior (docs/fit.md section 2), ns per unit of each feature\n"
      << "# from " << cases << ": " << r.used << " of " << r.plan_cases << " plan cases\n"
      << "# feature constants: T1 = " << built.l2_bytes << " bytes ("
      << (bends.t1_from_rule ? "bend point" : "b2.md") << "), T2 = " << built.dram_bytes
      << " bytes (" << (bends.t2_from_rule ? "bend point" : "b2.md") << "), H = " << built.far_elems
      << ", S_conf = " << built.conflict_stride << ", S_page = " << built.page_stride
      << " elements\n"
      << planner::model::theta_text(r.theta);
    o.close();
    if (!o) {
        std::cerr << "fcp_prior: cannot write " << out << "\n";
        return 8;
    }
    return 0;
}
