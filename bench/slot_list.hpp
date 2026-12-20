// fcp_slotlist's logic (bench/slotlist_main.cpp): a slot's plan list (docs/slot.md §2), made by
// planning every length of the slot with every planner it times. It plans and lowers; it times
// nothing. docs/slot.md §8 gives the tool.
//
// This is the planning half of the launcher's preflight step (docs/prereg.md §2, the model freeze):
// "the chosen plan of every model-v1 planner, and every audit plan". The other half, the check of
// each plan's SHA-256 against results/prereg/accuracy-model-v1.tsv, is bench/accuracy_file.hpp's.
// Like fcp_slot's rehearsals, it makes rehearsal lists only: every length must be a train length,
// and it checks that before any planner runs, since no fitted planner (B2, B2⁻, B1′-fit, Stage A's
// prior) runs on a test length before step 1 of §2.
//
// What a list holds, by slot (docs/prereg.md §3, Candidates):
//   - S1-S3: B1′-fit_1..3 and B2_1..3 (fcp_slot adds the twin);
//   - E1-E3, T1-T3: those, and B0, B1, B1′, B2⁻ (B2_1's coefficients, the length as its state),
//     the audit sample, and vDSP at every length it accepts. B3m and B4's plans come from E0 and
//     T0, which plan by timing: they are not this tool's.
//   - the null control of docs/prereg.md §5, a rehearsal of S1: B2_1..3 and copy_1..3, each b2_f's
//     line again.
// A planner with no plan at a length (it throws planner::unlowerable) gets no line there, and a
// note says so: fcp_slot then has no candidate for that role, as for any role a list leaves out.
#pragma once

#include "lengths.hpp"
#include "slot.hpp"

#include "features.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::slot {

// Which vDSP entry point a list names at n. model-v1 fixes the rule from train timings
// (docs/prereg.md §2); until then the list's maker says which:
//   - none: no vDSP line;
//   - dft: the DFT routine wherever vDSP takes it;
//   - fft-else-dft: the FFT routine where vDSP takes it (the powers of two), else the DFT routine.
enum class vdsp_rule : std::uint8_t { none, dft, fft_else_dft };

bool parse_vdsp_rule(const std::string &s, vdsp_rule &out);
std::string name_of(vdsp_rule r);

struct list_request {
    slot_id slot = slot_id::s1;
    std::vector<std::uint64_t> lengths;
    std::array<std::optional<planner::model::theta>, 3> b2;    // B2_f's θ, f = 1..3
    std::array<std::optional<planner::model::theta>, 3> b1fit; // B1′-fit_f's θ, f = 1..3
    vdsp_rule vdsp = vdsp_rule::none;
    std::size_t audit = 0; // audit places 0 .. audit-1 of each length's sample
    // A list that leaves candidates out: some θ not given, fewer than all 64 audit places, or no
    // vDSP in an E or T slot. For smoke runs and tests; no slot of record times one.
    bool partial = false;
    // The null control's list (docs/gate.md §6): B2_1..3, and copy_f with B2_f's plan again.
    bool null_control = false;
    // A slot of record's list (docs/prereg.md §2, the model freeze): every test-A length for S and
    // E slots, every test-B length for T, and no other. Whoever sets it has read the θ and the vDSP
    // rule from step 1's commit (bench/freeze.hpp).
    bool eval = false;
};

// "" when q may be made, else why not, before anything is planned:
//   - not E0 or T0, which take no list;
//   - at least one length, each a train length of t, and each once; in eval mode, exactly the
//     slot's set (eval_lengths), and neither partial nor the null control;
//   - an S slot: no audit place and no vDSP rule;
//   - the null control: S1, all three θ of B2, none of B1′-fit, and not partial;
//   - at most kAuditPlans audit places;
//   - unless partial: all six θ, and in an E or T slot all kAuditPlans audit places and a vDSP
//   rule.
std::string request_refusal(const length_table &t, const list_request &q);

struct made_list {
    std::vector<list_row> rows;     // by ascending length, and within one in role order
    std::vector<std::string> notes; // each role left without a line at a length, and why
};

// One model-v1 planner as a call for n, forward and out of place: its tree (K recorded) and plan,
// or planner::unlowerable when it has no plan at n.
struct named_planner {
    std::string role;
    std::function<std::pair<planner::tree, format::plan>(std::uint64_t n)> plan;
};

// The planners q's list holds, in its role order: b0, b1 and b1prime (not in an S slot), each
// b1fit_f and b2_f given, and b2minus (not in an S slot, and only with B2_1's θ, whose
// coefficients it plans with). Each holds a copy of its θ.
std::vector<named_planner> planners_of(const list_request &q);

// The list q asks for. Role order within a length: b0, b1, b1prime, b1fit_1..3, b2_1..3, b2minus,
// audit_00 .. , vdsp, or in the null control's b2_1..3, copy_1..3. Every planner plans forward and
// out of place, as fcp_slot times its plans. Throws std::invalid_argument for a request that
// request_refusal refuses; std::logic_error when a planner's tree, written as text and read back,
// does not lower to the bytes of the planner's own plan; and what the planners throw besides
// planner::unlowerable. It lowers one plan at a time and keeps no blob.
made_list make_list(const length_table &t, const list_request &q);

// p's tree at n as text, or "no plan: <why>" when it has none.
std::string tree_or_why(const named_planner &p, std::uint64_t n);

// What fcp_accuracy checks at step 2 of the model freeze (§2), as its input "n role tree": at each
// of q's lengths the ten model-v1 planners' trees and all 64 audit places, or "no plan: <why>" for
// a planner with none and for a place past the length's last plan. Throws std::invalid_argument
// when one of the six θ is missing or a length is not a train length of t. With q.eval it is step
// 2's own: q names no length, and the lengths are all of test-A and test-B. q's slot, audit places
// and vDSP rule are not read.
std::string accuracy_plans(const length_table &t, const list_request &q);

// B3m's and B4's lines (role b3m or b4: E0's or T0's choices, fcp_read's choices.tsv) put into m at
// their lengths, after the other roles. Throws std::invalid_argument for another role, or a length
// that m has no line of.
void add_choices(made_list &m, const std::vector<list_row> &choices);

struct accuracy_line; // bench/accuracy_file.hpp

// m without the lines that accuracy-model-v1.tsv leaves out (a plan that failed §4), each with a
// note; a planner or audit place with no plan has no line already. drops gets every (n, role) of
// the file at m's lengths that did not pass. Throws std::logic_error when the file has no line for
// one of m's, or another plan: the planners gave step 2 something else. B3m's, B4's and vDSP's
// lines have none there and stay.
void drop_failures(made_list &m, const std::vector<accuracy_line> &file, drop_set &drops);

// A list's text: each comment as a "# " line, then the header "n role tree sha256", then the rows.
// Throws std::invalid_argument for a comment with a line break.
std::string list_text(const std::vector<std::string> &comments, const std::vector<list_row> &rows);

} // namespace fcp::bench::slot
