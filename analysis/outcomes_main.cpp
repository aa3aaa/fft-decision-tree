// fcp_outcomes: the outcomes of docs/prereg.md section 6 (docs/outcomes.md) for one set of three
// sessions, from its plans and times tables.
//
//   fcp_outcomes --plans FILE --times FILE [--planning FILE]
//                [--test-a-plans FILE --test-a-times FILE] [--without n8|root18]
//                [--replicates K]
//
// The sessions in the times table say the set: E1 to E3 (test-A) or T1 to T3 (test-B). --planning
// is E0's (T0's) planning.tsv, for planning time and break-even calls. For test-B, test-A's tables
// add the confirmation of G, and --without leaves out N = 8 (prereg section 2), or the 18 lengths
// of deviation 10. K is 10 000 unless given (a positive multiple of 40). Exit 2: a usage error or a
// table that does not parse.
#include "outcomes.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int usage()
{
    std::cerr << "usage: fcp_outcomes --plans FILE --times FILE [--planning FILE] "
                 "[--test-a-plans FILE --test-a-times FILE] [--without n8|root18] "
                 "[--replicates K]\n";
    return 2;
}

fcp::analysis::outcomes::dataset load(const std::string &plans, const std::string &times)
{
    using namespace fcp::analysis::outcomes;
    std::ifstream p(plans);
    std::ifstream t(times);
    if (!p || !t) {
        throw std::invalid_argument("cannot read " + (!p ? plans : times));
    }
    return dataset_of(parse_plans(p), parse_times(t));
}

} // namespace

int main(int argc, char **argv)
{
    using namespace fcp::analysis::outcomes;
    std::string plans, times, planning, a_plans, a_times, leave;
    int replicates = fcp::analysis::kReplicates;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (i + 1 >= argc) {
            return usage();
        }
        const std::string v = argv[++i];
        if (a == "--plans") {
            plans = v;
        } else if (a == "--times") {
            times = v;
        } else if (a == "--planning") {
            planning = v;
        } else if (a == "--test-a-plans") {
            a_plans = v;
        } else if (a == "--test-a-times") {
            a_times = v;
        } else if (a == "--without") {
            leave = v;
        } else if (a == "--replicates" && !v.empty() && v.size() <= 7 &&
                   v.find_first_not_of("0123456789") == std::string::npos) {
            replicates = std::stoi(v);
        } else {
            return usage();
        }
    }
    if (plans.empty() || times.empty() || a_plans.empty() != a_times.empty()) {
        return usage();
    }
    try {
        dataset d = load(plans, times);
        if (!leave.empty()) {
            if (d.set != 'T') {
                throw std::invalid_argument("--without is for test-B, T1 to T3");
            }
            d = without(d, fcp::analysis::left_out_of_b(leave));
            std::cout << "# without " << leave << "\n";
        }
        planning_table table;
        if (!planning.empty()) {
            std::ifstream in(planning);
            if (!in) {
                throw std::invalid_argument("cannot read " + planning);
            }
            table = planning_of(parse_planning(in), d);
        }
        const planning_table *p = planning.empty() ? nullptr : &table;
        if (a_plans.empty()) {
            std::cout << report(d, replicates, nullptr, p);
            return 0;
        }
        const dataset a = load(a_plans, a_times);
        if (d.set != 'T' || a.set != 'E') {
            std::cerr << "fcp_outcomes: the confirmation needs test-B's tables (T1 to T3) and "
                         "test-A's (E1 to E3)\n";
            return 2;
        }
        std::cout << report(d, replicates, &a, p);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "fcp_outcomes: " << e.what() << "\n";
        return 2;
    }
}
