// fcp_gate: the M4 gate of docs/prereg.md section 5 (docs/gate.md) on a times table, or the
// bootstrap alone on a table of r and a (fixture 3, which analysis/bootstrap.py checks).
//
//   fcp_gate --times FILE [--excluded FILE] [--expect pass|fail]
//   fcp_gate --ra FILE
//
// --times prints the report, whose last line is the verdict. With --expect, the exit code says
// whether the verdict is the one expected (0) or not (1), for the fixtures in CI. --ra prints the
// quantile lines. Exit 2: a usage error or a table that does not parse.
#include "gate.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int usage()
{
    std::cerr << "usage: fcp_gate --times FILE [--excluded FILE] [--expect pass|fail]\n"
                 "       fcp_gate --ra FILE\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp::analysis;
    std::string times, ra, excluded, expect;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (i + 1 >= argc) {
            return usage();
        }
        if (a == "--times") {
            times = argv[++i];
        } else if (a == "--ra") {
            ra = argv[++i];
        } else if (a == "--excluded") {
            excluded = argv[++i];
        } else if (a == "--expect") {
            expect = argv[++i];
        } else {
            return usage();
        }
    }
    if (times.empty() == ra.empty() || (!expect.empty() && expect != "pass" && expect != "fail") ||
        (!ra.empty() && (!excluded.empty() || !expect.empty()))) {
        return usage();
    }
    try {
        if (!ra.empty()) {
            std::ifstream in(ra);
            if (!in) {
                std::cerr << "fcp_gate: cannot read " << ra << "\n";
                return 2;
            }
            std::cout << quantile_lines(gate(parse_ra(in)));
            return 0;
        }
        std::ifstream in(times);
        if (!in) {
            std::cerr << "fcp_gate: cannot read " << times << "\n";
            return 2;
        }
        std::map<std::uint64_t, std::string> ex;
        if (!excluded.empty()) {
            std::ifstream e(excluded);
            if (!e) {
                std::cerr << "fcp_gate: cannot read " << excluded << "\n";
                return 2;
            }
            ex = parse_excluded(e);
        }
        const gate_set set = gate_set_of(parse_times(in), ex);
        const gate_stats st = gate(set.rows);
        std::cout << report(set, st);
        if (!expect.empty() && (expect == "pass") != st.pass) {
            std::cerr << "fcp_gate: the verdict is not the one expected (" << expect << ")\n";
            return 1;
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "fcp_gate: " << e.what() << "\n";
        return 2;
    }
}
