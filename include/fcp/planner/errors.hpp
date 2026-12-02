// The two ways a planner entry point can decline to give a plan without that being a bug in the
// caller. Every other exception a planner throws is a bug (std::invalid_argument for a malformed
// request, std::logic_error for a broken planner invariant) and the tests report it as one.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

namespace fcp::planner {

// An entry point M2 has declared but not built yet: the stubs throw it until their PR lands
// (include/fcp/planner/baselines.hpp keeps the list of baselines still pending). A logic_error,
// because calling a stub is a gap in this build, never a property of the input.
class not_implemented : public std::logic_error {
  public:
    explicit not_implemented(const std::string &what) : std::logic_error(what) {}
};

// The format v1 limit an unlowerable tree runs into (docs/format.md sections 1, 2 and 5).
enum class v1_limit : std::uint8_t {
    ops,          // more than 4096 ops
    buffers,      // more than 14 SCRATCH buffers
    tables,       // more than 64 tables
    dims,         // an op needs more than 4 loop dimensions
    work_elems,   // the work area would pass 2^28 elements
    work,         // W(P) would pass 2^34 (rule W1)
    blob_bytes,   // the blob would pass 2^31 bytes
    indexed_base, // a slot would need an INDEXED base offset, which v1 left out
    scope,        // a shape outside v1's composition scope (docs/lowerings/composition.md, M2)
};

// The tree is a correct DFT algorithm, but it has no plan: it would pass a cap of plan format v1,
// or its shape is one that the lowering does not write (v1_limit::scope). It derives from
// std::runtime_error, and from neither std::logic_error nor std::invalid_argument, on purpose:
//   - it is a documented property of the input, decided by the format's caps and by that scope,
//     and callers (the DP, the baselines, the exit test) are expected to catch it and skip or
//     fall back;
//   - not_implemented, std::invalid_argument (a malformed request) and the validator's
//     std::logic_error are all logic_errors, so `catch (const std::logic_error &)` takes every
//     bug and every stub and never an unlowerable tree, and the reverse holds too.
class unlowerable : public std::runtime_error {
  public:
    unlowerable(v1_limit limit, const std::string &what) : std::runtime_error(what), limit_(limit)
    {
    }
    v1_limit limit() const noexcept
    {
        return limit_;
    }

  private:
    v1_limit limit_;
};

} // namespace fcp::planner
