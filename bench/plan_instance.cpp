#include "plan_instance.hpp"

#include "fcp/fcp.h"
#include "rng.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>

#include <unistd.h>

namespace fcp::bench {

namespace {

constexpr std::uint64_t kInputSeed = 0x464350494E505554ULL; // 'FCPINPUT'

struct plan_ctx {
    void *arena = nullptr;
    const fcp_plan *plan = nullptr;
    std::uint64_t n = 0;
    std::uint64_t w = 0;
    void *pools[6] = {};
    std::uint64_t slots[6] = {}; // each pool's offset, in 128 B units
    double *in_re = nullptr, *in_im = nullptr, *out_re = nullptr, *out_im = nullptr;
    double *w_re = nullptr, *w_im = nullptr;
};

void free_ctx(plan_ctx *c)
{
    for (void *p : c->pools) {
        std::free(p);
    }
    std::free(c->arena);
    delete c;
}

void run_plan(void *ctx)
{
    const auto *c = static_cast<const plan_ctx *>(ctx);
    const fcp_status s = fcp_execute(c->plan, c->n, c->in_re, c->in_im, c->out_re, c->out_im, c->w,
                                     c->w_re, c->w_im);
    if (s != FCP_OK) {
        std::abort();
    }
}

} // namespace

double *place_buffer(void *&pool, std::uint64_t &slot, std::uint64_t elems, ref::SplitMix64 &rng)
{
    slot = rng.below(kOffsetSlots);
    const std::uint64_t off = 128 * slot;
    const std::uint64_t bytes = (off + 8 * elems + 127) / 128 * 128;
    pool = std::aligned_alloc(128, static_cast<std::size_t>(bytes));
    if (pool == nullptr) {
        throw std::bad_alloc();
    }
    return reinterpret_cast<double *>(static_cast<char *>(pool) + off);
}

void fill_input(std::uint64_t n, double *re, double *im)
{
    ref::SplitMix64 in(kInputSeed ^ n);
    for (std::uint64_t j = 0; j < n; ++j) {
        re[j] = ref::uniform_pm1(in.next());
        im[j] = ref::uniform_pm1(in.next());
    }
}

std::string layout_text(const std::vector<alloc_record> &allocs)
{
    std::string out;
    for (const auto &a : allocs) {
        char buf[48];
        if (a.slot < 0) {
            std::snprintf(buf, sizeof buf, "@0x%" PRIxPTR,
                          reinterpret_cast<std::uintptr_t>(a.base));
        } else {
            std::snprintf(buf, sizeof buf, "@0x%" PRIxPTR "+s%d",
                          reinterpret_cast<std::uintptr_t>(a.base), a.slot);
        }
        out += (out.empty() ? "" : ";") + a.name + buf;
    }
    return out;
}

namespace {

// One instance of the plan in blob[0, len): what plan_factory and plan_file_factory build.
instance make_instance(const std::uint8_t *blob, std::uint64_t len, ref::SplitMix64 &rng)
{
    auto *c = new plan_ctx;
    std::string layout;
    try {
        const std::uint64_t size = fcp_arena_size(len);
        c->arena = size != 0 ? std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(size))
                             : nullptr;
        if (c->arena == nullptr) {
            throw std::runtime_error("plan_factory: no arena for this blob");
        }
        const fcp_status s = fcp_load(len, blob, size, c->arena, &c->plan);
        if (s != FCP_OK) {
            throw std::runtime_error(std::string("plan_factory: fcp_load: ") + fcp_status_name(s));
        }
        c->n = fcp_plan_n(c->plan);
        c->w = fcp_plan_work_elems(c->plan);
        c->in_re = place_buffer(c->pools[0], c->slots[0], c->n, rng);
        c->in_im = place_buffer(c->pools[1], c->slots[1], c->n, rng);
        c->out_re = place_buffer(c->pools[2], c->slots[2], c->n, rng);
        c->out_im = place_buffer(c->pools[3], c->slots[3], c->n, rng);
        if (c->w != 0) {
            c->w_re = place_buffer(c->pools[4], c->slots[4], c->w, rng);
            c->w_im = place_buffer(c->pools[5], c->slots[5], c->w, rng);
        }
        // The layout is read back from what was allocated: it draws nothing and allocates
        // nothing the transform uses.
        static const char *const kNames[6] = {"in_re", "in_im", "out_re", "out_im", "w_re", "w_im"};
        std::vector<alloc_record> allocs{{"arena", c->arena, -1}};
        for (std::size_t i = 0; i < (c->w != 0 ? 6u : 4u); ++i) {
            allocs.push_back({kNames[i], c->pools[i], static_cast<int>(c->slots[i])});
        }
        layout = layout_text(allocs);
        if ((fcp_plan_flags(c->plan) & FCP_PLAN_IN_PLACE) != 0) {
            c->in_re = c->out_re;
            c->in_im = c->out_im;
        }
        fill_input(c->n, c->in_re, c->in_im);
    } catch (...) {
        free_ctx(c);
        throw;
    }
    instance inst;
    inst.run = run_plan;
    inst.ctx = c;
    inst.release = [c] { free_ctx(c); };
    inst.layout = std::move(layout);
    return inst;
}

std::vector<std::uint8_t> read_whole(const std::string &path, std::uint64_t size)
{
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) {
        throw std::runtime_error("plan_file_factory: cannot open " + path);
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    const std::size_t got = size != 0 ? std::fread(bytes.data(), 1, bytes.size(), f) : 0;
    const bool more = std::fgetc(f) != EOF;
    const bool bad = std::ferror(f) != 0;
    std::fclose(f);
    if (bad || got != bytes.size() || more) {
        throw std::runtime_error("plan_file_factory: " + path + " does not hold exactly " +
                                 std::to_string(size) + " bytes");
    }
    return bytes;
}

} // namespace

factory plan_factory(std::shared_ptr<const std::vector<std::uint8_t>> blob)
{
    return [blob](ref::SplitMix64 &rng) { return make_instance(blob->data(), blob->size(), rng); };
}

factory plan_file_factory(std::string path, std::uint64_t size)
{
    return [path = std::move(path), size](ref::SplitMix64 &rng) {
        const std::vector<std::uint8_t> bytes = read_whole(path, size);
        return make_instance(bytes.data(), bytes.size(), rng);
    };
}

std::string write_blob_file(const std::string &dir, const std::string &name,
                            const std::vector<std::uint8_t> &blob)
{
    const std::string path = dir + "/" + name;
    // "wbx": C11's exclusive mode, so an existing file is never overwritten.
    std::FILE *f = std::fopen(path.c_str(), "wbx");
    if (f == nullptr) {
        throw std::runtime_error("write_blob_file: cannot create " + path +
                                 " (it may exist already)");
    }
    const std::size_t put = blob.empty() ? 0 : std::fwrite(blob.data(), 1, blob.size(), f);
    const bool bad = std::ferror(f) != 0;
    if (std::fclose(f) != 0 || bad || put != blob.size()) {
        std::remove(path.c_str()); // on a full disk the part written is what fills it
        throw std::runtime_error("write_blob_file: cannot write " + path + " whole");
    }
    return path;
}

blob_dir::blob_dir()
{
    const char *tmp = std::getenv("TMPDIR");
    std::string pattern = std::string(tmp != nullptr && *tmp != '\0' ? tmp : "/tmp");
    if (pattern.back() != '/') {
        pattern += '/';
    }
    pattern += "fcp-blobs-XXXXXX";
    std::vector<char> buf(pattern.begin(), pattern.end());
    buf.push_back('\0');
    if (mkdtemp(buf.data()) == nullptr) {
        throw std::runtime_error("blob_dir: mkdtemp failed for " + pattern);
    }
    path_ = buf.data();
}

blob_dir::~blob_dir()
{
    for (const std::string &f : files_) {
        std::remove(f.c_str());
    }
    rmdir(path_.c_str());
}

std::string blob_dir::write(const std::string &name, const std::vector<std::uint8_t> &blob)
{
    std::string p = write_blob_file(path_, name, blob);
    files_.push_back(p);
    return p;
}

factory blob_dir::transient(const std::string &name, const std::vector<std::uint8_t> &blob) const
{
    struct file {
        std::string path;
        explicit file(std::string p) : path(std::move(p)) {}
        ~file()
        {
            std::remove(path.c_str());
        }
        file(const file &) = delete;
        file &operator=(const file &) = delete;
    };
    const auto own = std::make_shared<const file>(write_blob_file(path_, name, blob));
    return [own, make = plan_file_factory(own->path, blob.size())](ref::SplitMix64 &rng) {
        return make(rng);
    };
}

} // namespace fcp::bench
