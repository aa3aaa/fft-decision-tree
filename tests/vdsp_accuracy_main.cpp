// fcp_vdsp_accuracy: vDSP's error column (docs/vdsp.md section 4), untimed. It prints no duration
// of any kind.
//
//   fcp_vdsp_accuracy --rehearsal --vdsp dft|fft-else-dft --n N[,N...] --out FILE
//   fcp_vdsp_accuracy --eval --out FILE
//
// --rehearsal takes train lengths. --eval is step 2 of the model freeze: every test length that
// vDSP takes, by the rule in the commit the checkout is at, once step 1 is on GitHub
// (bench/freeze.hpp). The output has one line per length, ascending: n, the entry point and the
// largest error over section 4's four inputs, forward and out of place. Exit status: 0 done, 2 a
// usage error or a refusal, 3 the file cannot be written.
#include "freeze.hpp"
#include "vdsp_accuracy.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;

int usage(const std::string &why)
{
    std::cerr << "fcp_vdsp_accuracy: " << why
              << "\nusage: fcp_vdsp_accuracy --rehearsal --vdsp dft|fft-else-dft --n N[,N...] "
                 "--out FILE\n"
                 "       fcp_vdsp_accuracy --eval --out FILE\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    std::string out, rule, ns;
    bool eval = false, rehearsal = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--eval") {
            eval = true;
        } else if (a == "--rehearsal") {
            rehearsal = true;
        } else if ((a == "--out" || a == "--vdsp" || a == "--n") && i + 1 < argc) {
            (a == "--out" ? out : a == "--vdsp" ? rule : ns) = argv[++i];
        } else {
            return usage("unknown argument " + a);
        }
    }
    if (eval == rehearsal || out.empty() || (eval ? !(rule + ns).empty() : ns.empty())) {
        return usage("it takes --rehearsal, --vdsp, --n and --out, or --eval and --out");
    }
    const length_table &table = length_table::builtin();
    std::vector<std::uint64_t> lengths;
    slot::vdsp_rule by = slot::vdsp_rule::none;
    std::string from = "a rehearsal";
    if (eval) {
        launch::git_store g;
        freeze::step1 f;
        if (std::string why; !freeze::read_step1(g, f, why)) {
            return usage(why);
        }
        by = f.vdsp;
        from = "commit " + f.commit;
        for (const slot::slot_id s : {slot::slot_id::e1, slot::slot_id::t1}) {
            const std::vector<std::uint64_t> of = slot::eval_lengths(table, s);
            lengths.insert(lengths.end(), of.begin(), of.end());
        }
    } else {
        if (!slot::parse_vdsp_rule(rule, by) || by == slot::vdsp_rule::none) {
            return usage("--vdsp takes dft or fft-else-dft");
        }
        std::stringstream ss(ns);
        std::string item;
        while (std::getline(ss, item, ',')) {
            if (item.empty() || item.size() > 9 ||
                item.find_first_not_of("0123456789") != std::string::npos ||
                table.of(std::stoull(item)) != split::train) {
                return usage("\"" + item + "\" is not a train length");
            }
            lengths.push_back(std::stoull(item));
        }
    }
    std::sort(lengths.begin(), lengths.end());
    try {
        std::string lines;
        for (const std::uint64_t n : lengths) {
            lines += test::vdsp_error_line(n, by == slot::vdsp_rule::fft_else_dft);
        }
        const std::string text =
            "# fcp_vdsp_accuracy (docs/vdsp.md section 4): forward, out of place\n# vDSP rule " +
            slot::name_of(by) + ", from " + from + "\n" + test::vdsp_error_header() + lines;
        std::FILE *f = std::fopen(out.c_str(), "wx"); // never overwritten
        const bool ok = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
        if (f == nullptr || std::fclose(f) != 0 || !ok) {
            std::cerr << "fcp_vdsp_accuracy: cannot write " << out << "\n";
            return 3;
        }
    } catch (const std::exception &e) {
        return usage(e.what());
    }
    return 0;
}
