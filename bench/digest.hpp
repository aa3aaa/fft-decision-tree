// SHA-256 of bytes and of files, through CommonCrypto. A start record (docs/prereg.md §3) names
// the binary and every file it reads by their SHA-256, and a slot's plan list names each plan by
// the SHA-256 of its blob. tests/sha256.hpp is a separate implementation (FIPS 180-4) that the
// tests hold this one to.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace fcp::bench {

// 64 lowercase hex digits.
std::string sha256_hex(std::span<const std::uint8_t> bytes);

// The SHA-256 of a file's bytes, read in chunks. false, with why, when it cannot be opened or
// read whole.
bool sha256_file(const std::string &path, std::string &hex, std::string &why);

} // namespace fcp::bench
