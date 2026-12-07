// fcp_fit: the fits of B2_f and B1′-fit_f (bench/fits.hpp, docs/stage-b.md section 5) from
// fcp_stageb's cells.tsv, seed f's training plans and the Stage A prior, written as θ files that
// fcp_explain and the planners read. It times nothing and plans only the train lengths of the
// list: the features come from the plans, the times from the file.
//
//   fcp_fit --cells CELLS_TSV --plans LIST --prior THETA --seed F --out-b2 FILE --out-b1fit FILE
//
// Exit codes: 0 both written; 2 a usage error, an unreadable or malformed input, a list the fits
// refuse, or an incomplete sample (more than 25% of the plans missing or not run); 8 an output
// exists already or could not be written. The report goes to standard output.
#include "explain.hpp"
#include "fits.hpp"
#include "lengths.hpp"
#include "stageb.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

namespace {

int usage()
{
    std::cerr << "usage: fcp_fit --cells CELLS_TSV --plans LIST --prior THETA --seed F "
                 "--out-b2 FILE --out-b1fit FILE\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp;
    std::map<std::string, std::string> arg{{"--cells", ""}, {"--plans", ""},  {"--prior", ""},
                                           {"--seed", ""},  {"--out-b2", ""}, {"--out-b1fit", ""}};
    for (int i = 1; i < argc; ++i) {
        const auto it = arg.find(argv[i]);
        if (it == arg.end() || i + 1 >= argc || !it->second.empty()) {
            return usage();
        }
        it->second = argv[++i];
    }
    for (const auto &kv : arg) {
        if (kv.second.empty()) {
            return usage();
        }
    }
    const std::string &seed = arg["--seed"];
    if (seed != "1" && seed != "2" && seed != "3") {
        return usage();
    }
    const std::string &out_b2 = arg["--out-b2"];
    const std::string &out_b1fit = arg["--out-b1fit"];
    if (out_b2 == out_b1fit) {
        return usage();
    }
    for (const std::string *o : {&out_b2, &out_b1fit}) {
        if (std::filesystem::exists(*o)) {
            std::cerr << "fcp_fit: " << *o << " exists already; nothing written\n";
            return 8;
        }
    }
    planner::model::theta prior{};
    bench::fits::fit_pair r;
    try {
        std::ifstream cells(arg["--cells"]);
        std::ifstream plans(arg["--plans"]);
        std::ifstream theta(arg["--prior"]);
        if (!cells || !plans || !theta) {
            std::cerr << "fcp_fit: cannot read --cells, --plans or --prior\n";
            return 2;
        }
        prior = planner::model::parse_theta(theta);
        r = bench::fits::fit_seed(bench::length_table::builtin(), seed[0] - '0',
                                  bench::stageb::read_plans(plans), bench::fits::parse_cells(cells),
                                  prior);
    } catch (const std::exception &e) {
        std::cerr << "fcp_fit: " << e.what() << "\n";
        return 2;
    }
    std::cout << bench::fits::report(r, prior);
    if (r.incomplete) {
        std::cerr << "fcp_fit: the sample is incomplete (more than 25% of its plans missing or "
                     "not run); nothing written\n";
        return 2;
    }
    const std::string from = "# from " + arg["--cells"] + " and " + arg["--plans"] + ": " +
                             std::to_string(r.used) + " of " + std::to_string(r.listed) +
                             " plans, on " + std::to_string(r.lengths) + " lengths\n";
    const std::pair<const std::string *, std::string> outs[] = {
        {&out_b2, "# B2_" + seed + " (docs/prereg.md section 5), ns per unit of each feature\n" +
                      from + planner::model::theta_text(r.b2)},
        {&out_b1fit, "# B1'-fit_" + seed +
                         " (docs/prereg.md section 5), ns per unit of each feature\n" + from +
                         planner::model::theta_text(r.b1fit)}};
    for (const auto &[path, text] : outs) {
        std::ofstream o(*path);
        o << text;
        o.close();
        if (!o) {
            std::cerr << "fcp_fit: cannot write " << *path << "\n";
            return 8;
        }
    }
    return 0;
}
