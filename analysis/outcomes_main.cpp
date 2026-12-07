// fcp_outcomes: the outcomes of docs/prereg.md section 6 (docs/outcomes.md) for one set of three
// sessions, from its plans and times tables.
//
//   fcp_outcomes --plans FILE --times FILE [--test-a-plans FILE --test-a-times FILE]
//                [--replicates K]
//
// The sessions in the times table say the set: E1 to E3 (test-A, bootstrap 'FCPBSTR1') or T1 to
// T3 (test-B, 'FCPBSTR2'). For test-B, test-A's tables add the confirmation of G. K is 10 000
// unless given (a positive multiple of 40). Exit 2: a usage error or a table that does not parse.
#include "outcomes.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int usage()
{
    std::cerr << "usage: fcp_outcomes --plans FILE --times FILE "
                 "[--test-a-plans FILE --test-a-times FILE] [--replicates K]\n";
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
    std::string plans, times, a_plans, a_times;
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
        } else if (a == "--test-a-plans") {
            a_plans = v;
        } else if (a == "--test-a-times") {
            a_times = v;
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
        const dataset d = load(plans, times);
        if (a_plans.empty()) {
            std::cout << report(d, replicates);
            return 0;
        }
        const dataset a = load(a_plans, a_times);
        if (d.set != 'T' || a.set != 'E') {
            std::cerr << "fcp_outcomes: the confirmation needs test-B's tables (T1 to T3) and "
                         "test-A's (E1 to E3)\n";
            return 2;
        }
        std::cout << report(d, replicates, &a);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "fcp_outcomes: " << e.what() << "\n";
        return 2;
    }
}
