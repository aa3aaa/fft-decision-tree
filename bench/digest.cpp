#include "digest.hpp"

#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace fcp::bench {

namespace {

std::string hex_of(const unsigned char (&d)[CC_SHA256_DIGEST_LENGTH])
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * CC_SHA256_DIGEST_LENGTH);
    for (const unsigned char c : d) {
        out.push_back(kDigits[c >> 4]);
        out.push_back(kDigits[c & 15]);
    }
    return out;
}

} // namespace

std::string sha256_hex(std::span<const std::uint8_t> bytes)
{
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    // CC_LONG is 32 bits wide, so the bytes go in chunks.
    constexpr std::size_t kChunk = std::size_t{1} << 30;
    for (std::size_t off = 0; off < bytes.size(); off += kChunk) {
        const std::size_t k = std::min(kChunk, bytes.size() - off);
        CC_SHA256_Update(&ctx, bytes.data() + off, static_cast<CC_LONG>(k));
    }
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(d, &ctx);
    return hex_of(d);
}

bool sha256_file(const std::string &path, std::string &hex, std::string &why)
{
    errno = 0;
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) {
        why = "cannot open " + path + ": " + std::strerror(errno);
        return false;
    }
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    std::array<unsigned char, std::size_t{1} << 16> buf{};
    std::size_t k = 0;
    while ((k = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
        CC_SHA256_Update(&ctx, buf.data(), static_cast<CC_LONG>(k));
    }
    const bool failed = std::ferror(f) != 0;
    std::fclose(f);
    if (failed) {
        why = "cannot read " + path + " whole";
        return false;
    }
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(d, &ctx);
    hex = hex_of(d);
    return true;
}

} // namespace fcp::bench
