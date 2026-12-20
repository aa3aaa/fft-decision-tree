// fcp_read: the ledger reader (docs/reader.md). It works a slot's attempts out again from their
// ledgers, holds their files to the result, and writes the tables fcp_gate and fcp_outcomes read.
// It times nothing.
//
// Rehearsals:
//   fcp_read --check --list FILE DIR...
//   fcp_read --tables --list FILE [--b2_1 THETA] --out OUT DIR1 DIR2 DIR3
//   fcp_read --parts --out OUT DIR...
//   fcp_read --null-control --list FILE --out OUT DIR
// Eval mode, from GitHub's record branches and tags, once the set's times may be read:
//   fcp_read --eval S|E|T|E0|T0 --out OUT [--remote NAME]
//
// DIR is one attempt's directory. OUT must not exist: it is made, and the tables go in it.
//
// Exit status: 0 done; 1 an attempt's files do not agree with its ledger, or cannot give what was
// asked; 2 a usage error or an unreadable input; 3 OUT cannot be written.
#include "digest.hpp"
#include "eval_read.hpp"
#include "explain.hpp"
#include "reader.hpp"
#include "slot.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {

using namespace fcp::bench;

int usage(const std::string &why)
{
    std::fprintf(stderr,
                 "fcp_read: %s\n"
                 "usage: fcp_read --check --list FILE DIR...\n"
                 "       fcp_read --tables --list FILE [--b2_1 THETA] --out OUT DIR1 DIR2 DIR3\n"
                 "       fcp_read --parts --out OUT DIR...\n"
                 "       fcp_read --null-control --list FILE --out OUT DIR\n"
                 "       fcp_read --eval S|E|T|E0|T0 --out OUT [--remote NAME]\n",
                 why.c_str());
    return 2;
}

std::optional<std::string> read_file(const std::string &path)
{
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in || in.bad()) {
        return std::nullopt;
    }
    return ss.str();
}

std::string sha_of(const std::string &bytes)
{
    return sha256_hex(
        std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
}

reader::file_source files_in(const std::string &dir)
{
    return [dir](const std::string &name) { return read_file(dir + "/" + name); };
}

int write_tables(const std::string &out, const std::map<std::string, std::string> &tables)
{
    if (mkdir(out.c_str(), 0755) != 0) {
        std::fprintf(stderr, "fcp_read: cannot make %s: %s\n", out.c_str(), std::strerror(errno));
        return 3;
    }
    for (const auto &[name, text] : tables) {
        const std::string path = out + "/" + name;
        std::ofstream o(path, std::ios::binary);
        o << text;
        o.close();
        if (!o) {
            std::fprintf(stderr, "fcp_read: cannot write %s\n", path.c_str());
            return 3;
        }
        std::printf("fcp_read: %s\n", path.c_str());
    }
    return 0;
}

// Counts and verdicts only: no time of an attempt is printed.
void print_attempt(const std::string &dir, const reader::attempt &a)
{
    const slot::void_check &v = a.verdict;
    std::size_t missing = 0;
    for (const slot::cell_row &c : a.cells) {
        missing += c.missing ? 1 : 0;
    }
    std::printf("ok   %s-%d  %s: its files are what its %zu ledger lines give\n",
                slot::name_of(a.slot).c_str(), a.number, dir.c_str(), a.ledger_lines);
    std::printf("     %s%s; lengths missing %d of %d; cells missing %zu of %zu\n",
                a.outcome.c_str(), a.why.empty() ? "" : (" (" + a.why + ")").c_str(), v.missing,
                v.lengths, missing, a.cells.size());
    std::printf("     batches %d, still flagged %d, left out %d\n", v.logical_batches,
                v.still_flagged, v.not_run);
    if (v.judged) {
        const std::string no = reader::written_refusal(a);
        std::printf("     as written: lengths missing %d; %s\n", v.written.missing,
                    no.empty() ? "(b) and (c) do not hold" : no.c_str());
    }
}

} // namespace

int main(int argc, char **argv)
{
    std::string mode, list, theta_path, out, set, remote;
    std::vector<std::string> dirs;
    const std::vector<std::string> args(argv + 1, argv + argc);
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (a == "--check" || a == "--tables" || a == "--parts" || a == "--null-control") {
            if (!mode.empty()) {
                return usage("one of --check, --tables, --parts and --null-control");
            }
            mode = a;
        } else if (a == "--list" || a == "--b2_1" || a == "--out" || a == "--eval" ||
                   a == "--remote") {
            if (i + 1 >= args.size()) {
                return usage(a + " needs a value");
            }
            std::string &to = a == "--list"   ? list
                              : a == "--out"  ? out
                              : a == "--eval" ? set
                              : a == "--b2_1" ? theta_path
                                              : remote;
            if (!to.empty()) {
                return usage(a + " twice");
            }
            to = args[++i];
        } else if (a.rfind("--", 0) == 0) {
            return usage("unknown option " + a);
        } else {
            dirs.push_back(a);
        }
    }
    struct stat st{};
    if (!out.empty() && lstat(out.c_str(), &st) == 0) {
        return usage(out + " exists");
    }
    if (!set.empty()) {
        if (!mode.empty() || !list.empty() || !theta_path.empty() || !dirs.empty() || out.empty()) {
            return usage("--eval takes a set, --out and --remote alone: the rest is on GitHub");
        }
        launch::eval::sources from;
        from.git.remote = remote.empty() ? from.git.remote : remote;
        from.activity = launch::eval::gh_activity;
        from.boot = [] { return 0LL; }; // reading starts no slot
        reader::eval_reading r;
        std::string why;
        if (!reader::read_set(from, set, r, why)) {
            std::fprintf(stderr, "fcp_read: %s; nothing written\n", why.c_str());
            return 1;
        }
        for (const std::string &s : r.said) {
            std::printf("ok   %s\n", s.c_str());
        }
        return write_tables(out, r.tables);
    }
    if (!remote.empty()) {
        return usage("--remote goes with --eval");
    }
    const bool parts = mode == "--parts", tables = mode == "--tables",
               null_control = mode == "--null-control";
    if (mode.empty()) {
        return usage("--check, --tables, --parts, --null-control or --eval");
    }
    if (dirs.empty() || (tables && dirs.size() != 3) || (null_control && dirs.size() != 1)) {
        return usage(tables         ? "--tables takes a slot's three attempts"
                     : null_control ? "--null-control takes its one attempt"
                                    : "no attempt's directory");
    }
    if (list.empty() != parts || out.empty() != (mode == "--check") ||
        (!theta_path.empty() && !tables)) {
        return usage(mode + (parts          ? " takes --out alone"
                             : tables       ? " takes --list, --out and --b2_1"
                             : null_control ? " takes --list and --out"
                                            : " takes --list alone"));
    }

    std::vector<slot::list_row> rows;
    std::string list_sha, theta_sha;
    std::optional<fcp::planner::model::theta> theta;
    try {
        if (!parts) {
            const std::optional<std::string> text = read_file(list);
            if (!text) {
                return usage("cannot read " + list);
            }
            list_sha = sha_of(*text);
            theta_sha = reader::theta_sha_in(*text);
            std::istringstream in(*text);
            rows = slot::read_list(in);
        }
        if (!theta_path.empty()) {
            const std::optional<std::string> text = read_file(theta_path);
            if (!text) {
                return usage("cannot read " + theta_path);
            }
            if (sha_of(*text) != theta_sha) {
                return usage(theta_path + " is not the list's b2_1 theta");
            }
            std::istringstream in(*text);
            theta = fcp::planner::model::parse_theta(in);
        }
    } catch (const std::exception &e) {
        return usage(e.what());
    }

    std::string where;
    try {
        if (parts) {
            std::vector<reader::part> v;
            for (const std::string &d : dirs) {
                where = d + ": ";
                v.push_back(reader::read_part(files_in(d)));
            }
            where.clear();
            return write_tables(out, reader::part_tables(std::move(v)));
        }
        std::vector<reader::attempt> v;
        for (const std::string &d : dirs) {
            where = d + ": ";
            v.push_back(reader::read_attempt(files_in(d), rows, list_sha));
            print_attempt(d, v.back());
        }
        where.clear();
        if (null_control) {
            return write_tables(out, reader::null_control_tables(v[0], rows));
        }
        if (!tables) {
            return 0;
        }
        return write_tables(out,
                            reader::tables_of({std::move(v[0]), std::move(v[1]), std::move(v[2])},
                                              rows, theta ? &*theta : nullptr));
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s%s\n", where.c_str(), e.what());
        return 1;
    }
}
