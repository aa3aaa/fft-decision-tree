// The harness of the planner bug injection (tools/planner_bugs.py, docs/planner-bugs.tsv): each
// request of a fixed list, lowered by the planner, loaded by the core and run against the
// reference. The tool builds it with bugs in copies of the planner's sources, each behind a switch
// that this file sets; CMake builds it with today's planner, where it is the control (ctest
// planner_bugs_control).
//
// Usage: fcp_planner_bugs [--bug N] [--blobs DIR]
//
// One line per request, five fields separated by tabs:
//   - the request: the tree's text (tree.hpp), or "plan N" for M1's plan(), then its direction and
//     placement;
//   - the planner with its own checks of a finished plan: "plan", or "refused: " and why;
//   - the core, given the blob the planner makes without those checks: "rejected: " and the status
//     fcp_load returns, "right" or "wrong answer" for one that loads and runs (right: within 8*u*L
//     on the pre-registered accuracy inputs), or "refused: " when the planner makes no blob;
//   - that blob's file in DIR, or "-";
//   - for a wrong answer, its error as a fraction of the bound, or why there is none; else "-".
// It exits 1 when bug N is 0 (the control, and the default) and a request does not plan and run
// right, and 2 for a request that is wrong in itself, such as a pre-registered test length.
#include "check_plan.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/rader.hpp"
#include "fcp/planner/tree.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// The switches the tool's copies of the planner read (FCP_PLANNER_BUG, FCP_PLANNER_CHECKS_OFF).
// Today's planner reads neither.
namespace fcp::planner_bugs {
unsigned active();
bool checks_off();
} // namespace fcp::planner_bugs

namespace {

unsigned g_bug = 0;
bool g_checks_off = false;

} // namespace

unsigned fcp::planner_bugs::active()
{
    return g_bug;
}

bool fcp::planner_bugs::checks_off()
{
    return g_checks_off;
}

namespace {

using namespace fcp;
using namespace fcp::planner;

struct request {
    tree t; // its n, the lengths it uses, and its accuracy depth L
    bool inverse;
    bool in_place;
    bool m1; // plan(t.n, ...) of M1, whose tree t is, instead of lower(t, ...)
};

tree text(const char *s)
{
    return with_kernel_depths(from_text(s));
}

tree m1_tree(std::uint64_t n)
{
    const std::vector<unsigned> radices = greedy_desc(n);
    return stockham_tree(n, radices, split_order::dit, false);
}

// Each entry point's lowering and the general emitter, out of place and in place, in both
// directions, with the shapes that reach each bug of tools/planner_bugs.py: one, two, three and
// four Stockham passes; each Good-Thomas variant; Rader in both forms and with a nested block;
// Bluestein with GENERIC and Stockham transforms; and composed trees that put a Bluestein or a
// Rader block, a split on several vectors, an adapter and an in-place chain of three passes in the
// general emitter. No node may have a pre-registered test or stress length, which rules out radix 8
// (the check is golden_gen.cpp's).
std::vector<request> requests()
{
    rader_options padded;
    padded.form = rader_form::b;
    padded.m = 48;
    const rader_options unpadded;
    const bluestein_options chirp;
    return {
        {m1_tree(16), false, false, true},
        {m1_tree(42), true, true, true},
        {m1_tree(63), false, false, true},
        {text("stockham 16 dit [4 4]"), false, false, false},
        {text("stockham 16 dif [4 4]"), true, true, false},
        {text("stockham 140 dif [5 4 7]"), true, false, false},
        {text("stockham 70 dit [7 5 2]"), false, true, false},
        {text("stockham 256 dit [4 4 4 4]"), true, true, false},
        {good_thomas_tree(7, 3, gt_variant::scratch), false, false, false},
        {good_thomas_tree(7, 3, gt_variant::scratch), true, true, false},
        {good_thomas_tree(4, 3, gt_variant::direct), false, false, false},
        {good_thomas_tree(5, 7, gt_variant::rotated), true, true, false},
        {good_thomas_ct_tree(3, 5, 16), false, false, false},
        {rader_tree(43, unpadded), false, false, false},
        {rader_tree(23, padded), true, true, false},
        {rader_tree(607, unpadded), false, false, false},
        {bluestein_tree(31, chirp), false, false, false},
        {bluestein_tree(47, chirp), true, true, false},
        {text("gt 192 scratch (codelet 3) (stockham 64 dit [4 4 4])"), false, false, false},
        {text("gt 33 scratch (codelet 3) (bluestein 11 M=21 (direct 21) (direct 21))"), true, true,
         false},
        {text("stockham 178 dit [89 2] (rader 89 a M=88 (stockham 88 dit [11 4 2]) (stockham 88 "
              "dit [11 4 2]))"),
         false, false, false},
        {text("adapter 48 in_place_by_copy (stockham 48 dit [4 4 3])"), true, true, false},
        {text("stockham 132 dit [11 4 3] (bluestein 11 M=21 (direct 21) (direct 21))"), false, true,
         false},
        {text("stockham 132 dit [3 4 11] (codelet 3) (codelet 4) (bluestein 11 M=21 (direct 21) "
              "(direct 21))"),
         true, true, false},
    };
}

std::string name_of(const request &r)
{
    return (r.m1 ? "plan " + std::to_string(r.t.n) : to_text(r.t)) +
           (r.inverse ? ", inverse" : ", forward") + (r.in_place ? ", in place" : "");
}

// A request may use no pre-registered test or stress length (docs/prereg.md section 2), as the
// golden plans may not (golden_gen.cpp).
void require_lengths(const tree &t)
{
    for (const std::uint64_t n : {t.n, t.m}) {
        const prereg::split s = prereg::split_of(n);
        if (n != 0 && s != prereg::split::train && s != prereg::split::unlisted) {
            throw std::invalid_argument(std::to_string(n) +
                                        " is a pre-registered test or stress length");
        }
    }
    for (const tree &child : t.children) {
        require_lengths(child);
    }
}

std::string one_line(std::string s)
{
    for (char &c : s) {
        if (c == '\t' || c == '\n') {
            c = ' ';
        }
    }
    return s;
}

// The plan, or "refused: " and why.
std::string lower_request(const request &r, format::plan &out)
{
    try {
        out =
            r.m1 ? planner::plan(r.t.n, r.inverse, r.in_place) : lower(r.t, r.inverse, r.in_place);
    } catch (const std::exception &e) {
        return "refused: " + one_line(e.what());
    }
    return "plan";
}

struct verdict {
    std::string core;
    std::string detail = "-";
};

verdict run_blob(const request &r, const std::vector<std::uint8_t> &blob,
                 const test::reference_set &inputs)
{
    const test::loaded_plan lp(blob);
    if (lp.status() != FCP_OK) {
        return {std::string("rejected: ") + fcp_status_name(lp.status())};
    }
    const std::string header = test::load_error(lp, r.t.n, r.inverse, r.in_place);
    if (!header.empty()) {
        return {"wrong answer", header};
    }
    double err = 0;
    try {
        err = test::max_error(lp, inputs, r.inverse);
    } catch (const std::exception &e) {
        return {"wrong answer", one_line(e.what())};
    }
    const double fraction = err / ref::error_bound(accuracy_depth(r.t));
    if (fraction <= 1) {
        return {"right"};
    }
    if (std::isnan(fraction)) {
        return {"wrong answer", "NaN"};
    }
    char said[64];
    std::snprintf(said, sizeof said, "%.3g of the bound", fraction);
    return {"wrong answer", said};
}

void write_blob(const std::string &path, const std::vector<std::uint8_t> &blob)
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char *>(blob.data()), static_cast<std::streamsize>(blob.size()));
    if (!f) {
        throw std::runtime_error("cannot write " + path);
    }
}

int run(unsigned bug, const std::string &blobs)
{
    int status = 0;
    const std::vector<request> list = requests();
    std::set<std::string> names;
    for (const request &r : list) {
        try {
            require_lengths(r.t);
        } catch (const std::invalid_argument &e) {
            throw std::invalid_argument(name_of(r) + ": " + e.what());
        }
        if (!names.insert(name_of(r)).second) {
            throw std::invalid_argument("two requests are both " + name_of(r));
        }
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const request &r = list[i];
        format::plan p;
        g_bug = bug;
        g_checks_off = false;
        const std::string planner = lower_request(r, p);
        g_checks_off = true;
        const std::string unchecked = lower_request(r, p);
        g_bug = 0;
        g_checks_off = false;

        verdict v{unchecked};
        std::string file = "-";
        if (unchecked == "plan") {
            const std::vector<std::uint8_t> blob = format::serialize(p);
            if (!blobs.empty()) {
                file = std::to_string(i) + ".fcp";
                write_blob(blobs + "/" + file, blob);
            }
            v = run_blob(r, blob, test::reference_set(r.t.n));
        }
        if (bug == 0 && (planner != "plan" || v.core != "right")) {
            status = 1;
        }
        std::cout << name_of(r) << '\t' << planner << '\t' << v.core << '\t' << file << '\t'
                  << v.detail << std::endl;
    }
    return status;
}

} // namespace

int main(int argc, char **argv)
{
    unsigned bug = 0;
    std::string blobs;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--bug") == 0 && i + 1 < argc) {
            bug = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--blobs") == 0 && i + 1 < argc) {
            blobs = argv[++i];
        } else {
            std::fprintf(stderr, "usage: fcp_planner_bugs [--bug N] [--blobs DIR]\n");
            return 2;
        }
    }
    try {
        return run(bug, blobs);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "fcp_planner_bugs: %s\n", e.what());
        return 2;
    }
}
