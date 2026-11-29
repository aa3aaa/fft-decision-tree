// Harness instances for a plan blob (docs/prereg.md §3, Memory): every make() loads the blob into
// a fresh arena and allocates the plan's buffers at 128 B-aligned offsets drawn from the session
// RNG; release() frees all of it, so at most one instance of a candidate is alive at a time.
#pragma once

#include "harness.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fcp::bench {

// The buffers' offsets are 128 * below(kOffsetSlots) bytes into their allocations.
inline constexpr std::uint64_t kOffsetSlots = 32;

// One allocation of an instance, for its layout: the base address the allocator returned and,
// for a placed buffer, its offset slot (the buffer starts 128 * slot bytes in); slot is -1 for the
// arena, which has no offset.
struct alloc_record {
    std::string name;
    const void *base = nullptr;
    int slot = -1;
};

// An instance's layout, for the ledger's layout column: its allocations in order, separated by
// ';', each written name@0x<base in hex> and, for a placed buffer, +s<slot>. plan_factory lists
// the arena, then in_re, in_im, out_re, out_im and, when the plan has work buffers, w_re and w_im:
//     arena@0x1340c8000;in_re@0x1340d0000+s3;in_im@0x1340d4000+s17;...
// In an in-place plan the input is written to out_re and out_im, and in_re and in_im's
// allocations go unused.
std::string layout_text(const std::vector<alloc_record> &allocs);

// A factory for the plan in blob. It throws std::runtime_error from make() if the blob does not
// load, and run() aborts if fcp_execute ever fails, since a timed call that did nothing would
// be data. The input is fixed per n (SplitMix64 from 'FCPINPUT' ^ n), not drawn from rng.
factory plan_factory(std::shared_ptr<const std::vector<std::uint8_t>> blob);

} // namespace fcp::bench
