#include "table.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace fcp::analysis {

void refuse(const std::string &what)
{
    throw std::invalid_argument("analysis: " + what);
}

std::size_t class_index(const std::string &cls)
{
    for (std::size_t c = 0; c < kClasses.size(); ++c) {
        if (kClasses[c] == cls) {
            return c;
        }
    }
    refuse("unknown class " + cls);
}

namespace {

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    for (;;) {
        const std::size_t tab = line.find('\t', at);
        out.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
        if (tab == std::string::npos) {
            return out;
        }
        at = tab + 1;
    }
}

} // namespace

std::vector<std::pair<std::size_t, std::vector<std::string>>>
table_rows(std::istream &in, const std::vector<std::string> &header)
{
    std::vector<std::pair<std::size_t, std::vector<std::string>>> out;
    std::string line;
    std::size_t number = 0;
    bool seen_header = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::vector<std::string> f = split_tabs(line);
        if (!seen_header) {
            if (f != header) {
                refuse("line " + std::to_string(number) + ": not the table's header");
            }
            seen_header = true;
            continue;
        }
        if (f.size() != header.size()) {
            refuse("line " + std::to_string(number) + ": " + std::to_string(f.size()) +
                   " columns, not " + std::to_string(header.size()));
        }
        out.emplace_back(number, std::move(f));
    }
    if (!seen_header) {
        refuse("no header");
    }
    return out;
}

std::uint64_t parse_n(const std::string &s, std::size_t line)
{
    if (s.empty() || s.size() > 19 || s.find_first_not_of("0123456789") != std::string::npos) {
        refuse("line " + std::to_string(line) + ": n is not a decimal number");
    }
    return std::stoull(s);
}

double parse_real(const std::string &s, std::size_t line)
{
    std::size_t end = 0;
    double v = std::numeric_limits<double>::quiet_NaN();
    try {
        v = std::stod(s, &end);
    } catch (const std::exception &) {
        end = 0;
    }
    if (end != s.size() || s.empty() || !std::isfinite(v)) {
        refuse("line " + std::to_string(line) + ": " + s + " is not a finite number");
    }
    return v;
}

std::string g17(double v)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

std::string g6(double v)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

void check_replicates(int replicates)
{
    if (replicates <= 0 || replicates % 40 != 0) {
        refuse("the replicates are not a positive multiple of 40");
    }
}

quantiles quantiles_of(std::vector<double> &v)
{
    check_replicates(static_cast<int>(v.size()));
    std::sort(v.begin(), v.end());
    const std::size_t k = v.size();
    quantiles q;
    q.lower = v[k / 20 - 1];
    q.upper = v[19 * k / 20];
    q.two_lo = v[k / 40 - 1];
    q.two_hi = v[39 * k / 40];
    return q;
}

std::string session_name(char set, std::size_t s)
{
    return std::string(1, set) + std::to_string(s + 1);
}

std::vector<std::uint64_t> left_out_of_b(std::string_view name)
{
    if (name == "n8") {
        return {8};
    }
    if (name == "root18") {
        return {28,   50,   52,   84,   112,   120,    320,    504,    875,
                1152, 3375, 4096, 9450, 32768, 122472, 122880, 229376, 262144};
    }
    refuse("no such set of test-B lengths: " + std::string(name));
}

} // namespace fcp::analysis
