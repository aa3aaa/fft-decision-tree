// Plan format v1 (docs/format.md) as plain C++ data, and its byte encoding.
//
// This is the untrusted side. serialize() lays out bytes and derives offsets; it checks nothing a
// plan's meaning depends on, so a wrong plan serializes fine and the core's verifier (fcp_load)
// rejects it. parse() is the inverse of serialize() for well-formed bytes, and refuses anything
// it cannot lay out again exactly (it is not a verifier either).
//
// The layout is written a second time here, independently of core/plan.h and core/load.c: the
// core must not trust the planner's idea of the format, and tests/planner_test.cpp checks the
// bytes against tools/fmt_model.py, the format's executable specification.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::format {

inline constexpr std::uint32_t kHeaderSize = 64;
inline constexpr std::uint32_t kBufferEntrySize = 16;
inline constexpr std::uint32_t kTableEntrySize = 24;
inline constexpr std::uint32_t kOpRecordSize = 128;
inline constexpr std::uint32_t kSlotSize = 32;
inline constexpr unsigned kMaxDims = 4;

inline constexpr std::uint32_t kFlagInverse = 1u << 0;
inline constexpr std::uint32_t kFlagInPlace = 1u << 1;

enum : std::uint8_t { kBufIn = 0, kBufOut = 1, kBufScratch = 2 }; // buffer kinds
enum : std::uint8_t { kInId = 0, kOutId = 1 };                    // buffer ids of IN and OUT
enum : std::uint8_t { kTabComplex = 1, kTabIndexU32 = 2 };        // table kinds
inline constexpr std::uint8_t kTabPerm = 1u << 0;                 // INDEX_U32 flag
enum : std::uint8_t { kOpDft = 1, kOpCmul = 2, kOpCopy = 3, kOpZero = 4, kOpSum = 5, kOpAddb = 6 };
inline constexpr std::uint8_t kDftTwIn = 1u << 0;
inline constexpr std::uint8_t kDftTwOut = 1u << 1;
inline constexpr std::uint8_t kDftGeneric = 1u << 2;
enum : std::uint8_t { kSlotNone = 0, kSlotAffine = 1, kSlotIndexed = 2 };

struct slot {
    std::uint8_t kind = kSlotNone;
    std::uint8_t target = 0; // a buffer id, or a COMPLEX table id (AUX of DFT and CMUL)
    std::uint8_t index = 0;  // INDEXED: the INDEX_U32 table id
    std::uint32_t off = 0;
    std::uint32_t inner = 0; // the stride between the elements of one invocation
    std::array<std::uint32_t, kMaxDims> strides{};
    friend bool operator==(const slot &, const slot &) = default;
};

struct op {
    std::uint8_t opcode = 0;
    std::uint8_t radix = 0;
    std::uint8_t op_flags = 0;
    std::uint8_t ndims = 0;
    std::array<std::uint32_t, kMaxDims> counts{1, 1, 1, 1}; // count 1 at and above ndims
    slot dst;
    slot src;
    slot aux;
    friend bool operator==(const op &, const op &) = default;
};

struct buffer {
    std::uint8_t kind = kBufScratch;
    std::uint32_t len = 0;
    std::uint32_t work_off = 0;
    friend bool operator==(const buffer &, const buffer &) = default;
};

// COMPLEX tables use re and im (equal lengths); INDEX_U32 tables use entries and bound.
struct table {
    std::uint8_t kind = kTabComplex;
    std::uint8_t flags = 0;
    std::uint32_t bound = 0;
    std::vector<double> re;
    std::vector<double> im;
    std::vector<std::uint32_t> entries;
    std::uint32_t len() const;
    friend bool operator==(const table &, const table &) = default;
};

struct plan {
    std::uint32_t n = 0;
    std::uint32_t flags = 0;
    std::uint32_t work_elems = 0;
    std::vector<buffer> buffers;
    std::vector<table> tables;
    std::vector<op> ops;
    friend bool operator==(const plan &, const plan &) = default;
};

// The canonical blob of p. Throws std::length_error when a count does not fit its field (more
// than 255 buffers or tables, 65535 ops, or a blob past 2^64).
std::vector<std::uint8_t> serialize(const plan &p);

// The plan whose canonical blob is `blob`, so serialize(parse(b)) == b whenever parse succeeds.
// Throws std::invalid_argument for bytes that are not such a blob: a bad magic, version or
// header size, nonzero reserved bytes, offsets or a length other than serialize() would write.
plan parse(std::span<const std::uint8_t> blob);

} // namespace fcp::format
