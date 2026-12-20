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

// elems doubles at a 128 B-aligned offset drawn from rng (one below(kOffsetSlots)), in a fresh
// allocation stored in pool, which the caller frees with std::free; slot is the offset in 128 B
// units. Throws std::bad_alloc. Every instance the harness times places its buffers this way.
double *place_buffer(void *&pool, std::uint64_t &slot, std::uint64_t elems, ref::SplitMix64 &rng);

// The input every instance of length n gets, fixed per n and not drawn from the session RNG:
// SplitMix64 from 'FCPINPUT' ^ n, re[j] then im[j] for each j, uniform in [-1, 1).
void fill_input(std::uint64_t n, double *re, double *im);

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

// docs/prereg.md §3 (Memory): "Each blob is kept in a file and read in before each of its
// batches." This factory's make() reads the file at path whole, refuses it unless it holds exactly
// size bytes, loads it as plan_factory does and frees the bytes read: fcp_load works on its own
// copy in the arena. So no blob outlives the instance it built. It throws std::runtime_error,
// naming the path, when the file cannot be read or has another size.
factory plan_file_factory(std::string path, std::uint64_t size);

// Writes blob to dir/name, a file that must not exist yet, and returns its path. Throws
// std::runtime_error if it exists, or if it cannot be written whole; the part written is removed.
std::string write_blob_file(const std::string &dir, const std::string &name,
                            const std::vector<std::uint8_t> &blob);

// A fresh directory for one run's blob files, made with mkdtemp under $TMPDIR (or /tmp), and
// removed with the files written into it through write() when the object goes away. The files are
// scratch: what was timed is the plan the ledger names, not the file.
class blob_dir {
  public:
    blob_dir();
    ~blob_dir();
    blob_dir(const blob_dir &) = delete;
    blob_dir &operator=(const blob_dir &) = delete;
    const std::string &path() const
    {
        return path_;
    }
    // write_blob_file(path(), name, blob), remembered for the removal.
    std::string write(const std::string &name, const std::vector<std::uint8_t> &blob);
    // plan_file_factory over dir/name, a file of its own that goes when the factory and its last
    // copy do, not when the directory does. For plans timed one after another and never again: one
    // part of E0 times hundreds of thousands of pieces, over 1 TB of files at the largest lengths
    // if each stayed (docs/planners/b3m.md section 9). The factory must not outlive the directory.
    factory transient(const std::string &name, const std::vector<std::uint8_t> &blob) const;

  private:
    std::string path_;
    std::vector<std::string> files_;
};

} // namespace fcp::bench
