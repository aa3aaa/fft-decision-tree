// fcp_fit: the fits of B2_f and B1′-fit_f (bench/fits.hpp, docs/stage-b.md section 5) from
// fcp_stageb's cells.tsv, seed f's training plans and the Stage A prior, written as θ files that
// fcp_explain and the planners read. It times nothing and plans only the train lengths of the
// list: the features come from the plans, the times from the file.
//
//   fcp_fit --cells CELLS_TSV --plans LIST --prior THETA --seed F --out-b2 FILE --out-b1fit FILE
//
// For a run timed in parts, --cells is given once for each part's cells.tsv, in order. The fits
// then read the lengths each part finished, and need the config.tsv and tries.tsv next to it: they
// refuse files that are not the parts of one run.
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
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int usage()
{
    std::cerr << "usage: fcp_fit --cells CELLS_TSV [--cells CELLS_TSV]... --plans LIST "
                 "--prior THETA --seed F --out-b2 FILE --out-b1fit FILE\n";
    return 2;
}

// One cells.tsv's rows, or those of the lengths that the parts of one run finished. Throws
// std::invalid_argument.
std::vector<fcp::bench::stageb::cell_line> read_cells(const std::vector<std::string> &files)
{
    namespace stageb = fcp::bench::stageb;
    std::vector<stageb::earlier_part> parts;
    for (const std::string &file : files) {
        std::ifstream cells(file);
        if (!cells) {
            throw std::invalid_argument("cannot read " + file);
        }
        if (files.size() == 1) {
            return stageb::parse_cells(cells);
        }
        const std::filesystem::path dir = std::filesystem::path(file).parent_path();
        std::ifstream config(dir / "config.tsv"), tries(dir / "tries.tsv");
        if (!config || !tries) {
            throw std::invalid_argument("cannot read config.tsv and tries.tsv next to " + file);
        }
        parts.push_back(stageb::parse_part(dir.string(), config, cells, tries));
    }
    if (const std::string why = stageb::same_run(parts); !why.empty()) {
        throw std::invalid_argument(why);
    }
    return stageb::finished_cells(parts);
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp;
    std::map<std::string, std::string> arg{
        {"--plans", ""}, {"--prior", ""}, {"--seed", ""}, {"--out-b2", ""}, {"--out-b1fit", ""}};
    std::vector<std::string> cells_files;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--cells" && i + 1 < argc) {
            cells_files.emplace_back(argv[++i]);
            continue;
        }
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
    if (cells_files.empty()) {
        return usage();
    }
    std::string cells_names;
    for (const std::string &f : cells_files) {
        cells_names += (cells_names.empty() ? "" : ", ") + f;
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
        std::ifstream plans(arg["--plans"]);
        std::ifstream theta(arg["--prior"]);
        if (!plans || !theta) {
            std::cerr << "fcp_fit: cannot read --plans or --prior\n";
            return 2;
        }
        prior = planner::model::parse_theta(theta);
        r = bench::fits::fit_seed(bench::length_table::builtin(), seed[0] - '0',
                                  bench::stageb::read_plans(plans), read_cells(cells_files), prior);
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
    const std::string from = "# from " + cells_names + " and " + arg["--plans"] + ": " +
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
