// serialize() and parse() of include/fcp/plan.hpp: the byte layout of docs/format.md section 1,
// little-endian, written field by field so the host's struct layout and byte order never matter.
#include "fcp/plan.hpp"

#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace fcp::format {

namespace {

constexpr std::uint8_t kMagic[4] = {'F', 'C', 'P', '1'};
constexpr std::uint16_t kVersion = 1;

class writer {
  public:
    explicit writer(std::vector<std::uint8_t> &out) : out_(out) {}
    void u8(std::uint8_t v)
    {
        out_.push_back(v);
    }
    void u16(std::uint16_t v)
    {
        le(v, 2);
    }
    void u32(std::uint32_t v)
    {
        le(v, 4);
    }
    void u64(std::uint64_t v)
    {
        le(v, 8);
    }
    void f64(double v)
    {
        u64(std::bit_cast<std::uint64_t>(v));
    }
    void zeros(std::size_t k)
    {
        out_.insert(out_.end(), k, 0);
    }

  private:
    void le(std::uint64_t v, int bytes)
    {
        for (int i = 0; i < bytes; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }
    std::vector<std::uint8_t> &out_;
};

class reader {
  public:
    explicit reader(std::span<const std::uint8_t> b) : b_(b) {}
    void seek(std::uint64_t at)
    {
        at_ = at;
    }
    std::uint64_t pos() const
    {
        return at_;
    }
    std::uint8_t u8()
    {
        return static_cast<std::uint8_t>(le(1));
    }
    std::uint16_t u16()
    {
        return static_cast<std::uint16_t>(le(2));
    }
    std::uint32_t u32()
    {
        return static_cast<std::uint32_t>(le(4));
    }
    std::uint64_t u64()
    {
        return le(8);
    }
    double f64()
    {
        return std::bit_cast<double>(u64());
    }
    void zeros(std::size_t k, const char *what)
    {
        for (std::size_t i = 0; i < k; ++i) {
            if (u8() != 0) {
                fail(std::string("nonzero reserved byte in ") + what);
            }
        }
    }
    [[noreturn]] static void fail(const std::string &why)
    {
        throw std::invalid_argument("fcp::format::parse: " + why);
    }

  private:
    std::uint64_t le(int bytes)
    {
        if (at_ > b_.size() || b_.size() - at_ < static_cast<std::uint64_t>(bytes)) {
            fail("read past the end of the blob");
        }
        std::uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) {
            v |= std::uint64_t{b_[at_ + static_cast<std::uint64_t>(i)]} << (8 * i);
        }
        at_ += static_cast<std::uint64_t>(bytes);
        return v;
    }
    std::span<const std::uint8_t> b_;
    std::uint64_t at_ = 0;
};

// The bytes of a table's data, padded to a multiple of 8.
std::uint64_t data_bytes(const table &t)
{
    std::uint64_t raw =
        t.kind == kTabComplex ? 16 * std::uint64_t{t.len()} : 4 * std::uint64_t{t.len()};
    return (raw + 7) & ~std::uint64_t{7};
}

void put_slot(writer &w, const slot &s)
{
    w.u8(s.kind);
    w.u8(s.target);
    w.u8(s.index);
    w.u8(0);
    w.u32(s.off);
    w.u32(s.inner);
    for (std::uint32_t st : s.strides) {
        w.u32(st);
    }
    w.u32(0);
}

slot get_slot(reader &r)
{
    slot s;
    s.kind = r.u8();
    s.target = r.u8();
    s.index = r.u8();
    r.zeros(1, "a slot");
    s.off = r.u32();
    s.inner = r.u32();
    for (std::uint32_t &st : s.strides) {
        st = r.u32();
    }
    r.zeros(4, "a slot");
    return s;
}

template <class T> T narrow(std::size_t v, const char *what)
{
    if (v > std::numeric_limits<T>::max()) {
        throw std::length_error(std::string("fcp::format::serialize: too many ") + what);
    }
    return static_cast<T>(v);
}

} // namespace

std::uint32_t table::len() const
{
    std::size_t k = kind == kTabComplex ? re.size() : entries.size();
    if (k > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("fcp::format::table: longer than 2^32 - 1 entries");
    }
    return static_cast<std::uint32_t>(k);
}

std::vector<std::uint8_t> serialize(const plan &p)
{
    const auto nb = narrow<std::uint8_t>(p.buffers.size(), "buffers");
    const auto nt = narrow<std::uint8_t>(p.tables.size(), "tables");
    const auto no = narrow<std::uint16_t>(p.ops.size(), "ops");
    for (const table &t : p.tables) {
        if (t.kind == kTabComplex && t.re.size() != t.im.size()) {
            throw std::invalid_argument("fcp::format::serialize: a COMPLEX table's re and im "
                                        "have different lengths");
        }
    }
    const std::uint32_t off_buffers = kHeaderSize;
    const std::uint32_t off_tables = off_buffers + kBufferEntrySize * nb;
    const std::uint32_t off_ops = off_tables + kTableEntrySize * nt;
    const std::uint32_t off_data = off_ops + kOpRecordSize * no;
    std::vector<std::uint64_t> data_off;
    std::uint64_t cursor = off_data;
    for (const table &t : p.tables) {
        data_off.push_back(cursor);
        std::uint64_t k = data_bytes(t);
        if (cursor > std::numeric_limits<std::uint64_t>::max() - k) {
            throw std::length_error("fcp::format::serialize: the blob passes 2^64 bytes");
        }
        cursor += k;
    }
    if (cursor > std::numeric_limits<std::size_t>::max()) {
        throw std::length_error("fcp::format::serialize: the blob does not fit in memory");
    }

    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(cursor));
    writer w(out);
    for (std::uint8_t c : kMagic) {
        w.u8(c);
    }
    w.u16(kVersion);
    w.u16(static_cast<std::uint16_t>(kHeaderSize));
    w.u64(cursor);
    w.u32(p.n);
    w.u32(p.flags);
    w.u32(p.work_elems);
    w.u8(nb);
    w.u8(nt);
    w.u16(no);
    w.u32(off_buffers);
    w.u32(off_tables);
    w.u32(off_ops);
    w.u32(off_data);
    w.zeros(16);
    for (const buffer &b : p.buffers) {
        w.u8(b.kind);
        w.zeros(3);
        w.u32(b.len);
        w.u32(b.work_off);
        w.u32(0);
    }
    for (std::size_t i = 0; i < p.tables.size(); ++i) {
        const table &t = p.tables[i];
        w.u8(t.kind);
        w.u8(t.flags);
        w.u16(0);
        w.u32(t.len());
        w.u32(t.bound);
        w.u32(0);
        w.u64(data_off[i]);
    }
    for (const op &o : p.ops) {
        w.u8(o.opcode);
        w.u8(o.radix);
        w.u8(o.op_flags);
        w.u8(o.ndims);
        for (std::uint32_t c : o.counts) {
            w.u32(c);
        }
        w.zeros(12);
        put_slot(w, o.dst);
        put_slot(w, o.src);
        put_slot(w, o.aux);
    }
    for (const table &t : p.tables) {
        std::size_t start = out.size();
        if (t.kind == kTabComplex) {
            for (double v : t.re) {
                w.f64(v);
            }
            for (double v : t.im) {
                w.f64(v);
            }
        } else {
            for (std::uint32_t e : t.entries) {
                w.u32(e);
            }
        }
        w.zeros(static_cast<std::size_t>(data_bytes(t)) - (out.size() - start));
    }
    return out;
}

plan parse(std::span<const std::uint8_t> blob)
{
    reader r(blob);
    for (std::uint8_t c : kMagic) {
        if (r.u8() != c) {
            reader::fail("bad magic");
        }
    }
    if (r.u16() != kVersion) {
        reader::fail("unknown version");
    }
    if (r.u16() != kHeaderSize) {
        reader::fail("header size is not 64");
    }
    const std::uint64_t blob_len = r.u64();
    if (blob_len != blob.size()) {
        reader::fail("blob_len differs from the length given");
    }
    plan p;
    p.n = r.u32();
    p.flags = r.u32();
    p.work_elems = r.u32();
    const std::uint8_t nb = r.u8();
    const std::uint8_t nt = r.u8();
    const std::uint16_t no = r.u16();
    const std::uint32_t off_buffers = r.u32();
    const std::uint32_t off_tables = r.u32();
    const std::uint32_t off_ops = r.u32();
    const std::uint32_t off_data = r.u32();
    r.zeros(16, "the header");
    if (off_buffers != kHeaderSize || off_tables != off_buffers + kBufferEntrySize * nb ||
        off_ops != off_tables + kTableEntrySize * nt ||
        off_data != off_ops + kOpRecordSize * std::uint32_t{no}) {
        reader::fail("section offsets are not the canonical ones");
    }
    for (unsigned i = 0; i < nb; ++i) {
        buffer b;
        b.kind = r.u8();
        r.zeros(3, "a buffer entry");
        b.len = r.u32();
        b.work_off = r.u32();
        r.zeros(4, "a buffer entry");
        p.buffers.push_back(b);
    }
    struct entry {
        std::uint32_t len;
        std::uint64_t data_off;
    };
    std::vector<entry> entries;
    for (unsigned i = 0; i < nt; ++i) {
        table t;
        t.kind = r.u8();
        t.flags = r.u8();
        r.zeros(2, "a table entry");
        const std::uint32_t len = r.u32();
        t.bound = r.u32();
        r.zeros(4, "a table entry");
        const std::uint64_t data_off = r.u64();
        if (t.kind != kTabComplex && t.kind != kTabIndexU32) {
            reader::fail("a table of unknown kind");
        }
        entries.push_back({len, data_off});
        p.tables.push_back(std::move(t));
    }
    for (unsigned i = 0; i < no; ++i) {
        op o;
        o.opcode = r.u8();
        o.radix = r.u8();
        o.op_flags = r.u8();
        o.ndims = r.u8();
        for (std::uint32_t &c : o.counts) {
            c = r.u32();
        }
        r.zeros(12, "an op record");
        o.dst = get_slot(r);
        o.src = get_slot(r);
        o.aux = get_slot(r);
        p.ops.push_back(o);
    }
    for (std::size_t i = 0; i < p.tables.size(); ++i) {
        table &t = p.tables[i];
        if (entries[i].data_off != r.pos()) {
            reader::fail("table data is not laid out in order without gaps");
        }
        const std::uint64_t len = entries[i].len;
        // Refuse a length the blob cannot hold before allocating for it.
        const std::uint64_t need = t.kind == kTabComplex ? 16 * len : 4 * len;
        if (need > blob.size() - r.pos()) {
            reader::fail("table data runs past the end of the blob");
        }
        const std::uint64_t start = r.pos();
        if (t.kind == kTabComplex) {
            t.re.resize(static_cast<std::size_t>(len));
            t.im.resize(static_cast<std::size_t>(len));
            for (double &v : t.re) {
                v = r.f64();
            }
            for (double &v : t.im) {
                v = r.f64();
            }
        } else {
            t.entries.resize(static_cast<std::size_t>(len));
            for (std::uint32_t &e : t.entries) {
                e = r.u32();
            }
        }
        r.zeros(static_cast<std::size_t>(data_bytes(t) - (r.pos() - start)), "table padding");
    }
    if (r.pos() != blob.size()) {
        reader::fail("bytes after the last table");
    }
    return p;
}

} // namespace fcp::format
