// Which lengths the harness may time outside eval mode (docs/prereg.md §2). The table is the
// pre-registered results/prereg/lengths.tsv, compiled in: CMake checks its SHA-256 against the
// one docs/prereg.md states and stops the build if they differ. A table that does not parse
// refuses every length.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace fcp::bench {

enum class split { unlisted, train, test_a, test_b, stress };

class length_table {
  public:
    // The compiled-in copy, checked against its expected row counts.
    static const length_table &builtin();
    // Parses a lengths.tsv. ok() is false unless every row is well formed and no N repeats.
    static length_table parse(std::string_view tsv);

    bool ok() const
    {
        return ok_;
    }
    split of(std::uint64_t n) const;
    std::size_t count(split s) const;

    // Dev mode, the only mode before model-v1: train, stress and unlisted lengths may be timed;
    // test-A and test-B may not, and nothing may if the table did not parse.
    bool dev_may_time(std::uint64_t n) const;

  private:
    bool ok_ = false;
    std::unordered_map<std::uint64_t, split> rows_;
};

// The SHA-256 of the compiled-in table, as hex.
std::string_view builtin_lengths_sha256();

// The compiled-in table's text, as results/prereg/lengths.tsv holds it (model::train_lengths reads
// the classes from it).
std::string_view builtin_lengths_text();

} // namespace fcp::bench
