// fcp_slot: one attempt at a timing slot (S1-S3, E1-E3, T1-T3) of docs/prereg.md §3, from a plan
// list (docs/slot.md, bench/slot.hpp). In this piece of PR E it runs in rehearsal mode only, on
// train lengths.
//
//     fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR [--max-load15 X]
//     fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE --out DIR
//                                              (three rounds; never under results/)
//
// --out must be an existing, empty directory; the tool never creates one and never overwrites a
// file. A run does the preflight itself, holds the bench lock and a power assertion until it
// exits, and prints progress and flag counts only. The exit codes are run_slot's.
#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "digest.hpp"
#include "fcp/planner.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "slot.hpp"
#include "sysprobe.hpp"
#include "vdsp.hpp"

#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dirent.h>
#include <mach-o/dyld.h>
#include <sys/stat.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifndef FCP_SLOT_BUILD_TYPE
#define FCP_SLOT_BUILD_TYPE "unknown"
#endif
#ifndef FCP_SLOT_NATIVE
#define FCP_SLOT_NATIVE 0
#endif
#ifndef FCP_SLOT_BUILD
#define FCP_SLOT_BUILD 1
#endif

namespace {

using namespace fcp;
using namespace fcp::bench;
using clockdiag::tsv_file;

// Created after the system checks; start.tsv and the ledgers are created when they are written.
const char *kFiles[] = {"preflight.tsv",  "power.tsv", "cells.tsv", "times.tsv",
                        "gate-times.tsv", "void.tsv",  "end.tsv"};

std::string utc_now()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string real_path(const std::string &p)
{
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) != nullptr ? std::string(buf) : std::string();
}

std::string executable_path()
{
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) {
        return "";
    }
    buf.resize(std::strlen(buf.c_str()));
    const std::string resolved = real_path(buf);
    return resolved.empty() ? buf : resolved;
}

// One ledger file set per length: ledger-<n>-<part>.tsv, each below the cap.
class length_ledger {
  public:
    length_ledger(std::string dir, std::uint64_t n) : dir_(std::move(dir)), n_(n) {}
    length_ledger(const length_ledger &) = delete;
    length_ledger &operator=(const length_ledger &) = delete;
    ~length_ledger()
    {
        close();
    }
    // false once any write failed; the run goes on, and the failure is reported.
    bool line(const std::string &text)
    {
        const int part = parts_.place(text.size() + 1);
        if (part != part_) {
            close();
            part_ = part;
            const std::string path = dir_ + "/" + slot::ledger_name(n_, part_);
            errno = 0;
            f_ = std::fopen(path.c_str(), "wx");
            if (f_ == nullptr) {
                error_ = "cannot create " + path + ": " + std::strerror(errno);
                ok_ = false;
                return false;
            }
            write(header() + "\n");
        }
        return f_ != nullptr && write(text + "\n");
    }
    bool close()
    {
        if (f_ != nullptr) {
            if (std::fclose(f_) != 0 && ok_) {
                ok_ = false;
                error_ = "closing " + slot::ledger_name(n_, part_) + " failed";
            }
            f_ = nullptr;
        }
        return ok_;
    }
    bool ok() const
    {
        return ok_;
    }
    const std::string &error() const
    {
        return error_;
    }
    static std::string header()
    {
        return micro::ledger_rec::header();
    }

  private:
    bool write(const std::string &s)
    {
        if (std::fwrite(s.data(), 1, s.size(), f_) != s.size()) {
            ok_ = false;
            error_ = "a write to " + slot::ledger_name(n_, part_) + " failed";
        }
        return ok_;
    }
    std::string dir_;
    std::uint64_t n_;
    slot::ledger_parts parts_{header().size() + 1};
    int part_ = 0;
    std::FILE *f_ = nullptr;
    bool ok_ = true;
    std::string error_;
};

int run_attempt(const slot::options &o, const std::vector<slot::list_row> &list,
                const std::string &list_sha)
{
    const std::uint64_t t_start = now_ticks();
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    preflight_options popt;
    popt.max_load15 = o.max_load15;
    popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";
    auto path = [&](const std::string &f) { return o.out + "/" + f; };
    std::map<std::string, tsv_file> files;
    std::map<std::string, bool> reported;
    auto check_file = [&](tsv_file &f) {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr, "fcp_slot: writing %s failed: %s; the output is incomplete\n",
                         clockdiag::redact_home(path(f.name()), home).c_str(),
                         std::strerror(f.error()));
        }
        return f.ok();
    };
    auto write_kv = [&](tsv_file &f, const aa::key_values &kvs) {
        for (const auto &kv : kvs) {
            f.line(kv.first + "\t" + kv.second);
        }
        f.flush();
        return check_file(f);
    };
    bool ledger_failed = false;
    std::unique_ptr<blob_dir> session_blobs, length_blobs;
    std::unique_ptr<length_ledger> ledger;
    IOPMAssertionID assertion = kIOPMNullAssertionID;

    slot::hooks h;
    h.files_absent = [&](std::string &why) {
        struct stat st{};
        if (stat(o.out.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            why = o.out + " is not an existing directory (the tool never creates one)";
            return false;
        }
        DIR *dir = opendir(o.out.c_str());
        if (dir == nullptr) {
            why = "cannot list " + o.out;
            return false;
        }
        bool empty = true;
        while (const dirent *e = readdir(dir)) {
            if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) {
                empty = false;
                why = o.out + " is not empty: it holds " + e->d_name;
                break;
            }
        }
        closedir(dir);
        return empty;
    };
    h.resolve = real_path;
    h.preflight = [&](power_sample *gate) { return preflight(popt, gate); };
    h.qos = [] { return set_interactive_qos(); };
    h.hold_power = [&](std::string &why) {
        // §3 (Void): the harness holds a power assertion while an attempt runs. It is released
        // when the process exits.
        const CFStringRef name = CFSTR("fcp_slot attempt");
        if (IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep,
                                        kIOPMAssertionLevelOn, name,
                                        &assertion) != kIOReturnSuccess) {
            why = "IOPMAssertionCreateWithName refused";
            return false;
        }
        return true;
    };
    h.power = [] { return read_power(); };
    h.thermal = [] { return read_thermal_level(); };
    h.threads = [] { return read_thread_count(); };
    h.create_files = [&](std::string &why) {
        std::vector<std::string> created;
        for (const char *f : kFiles) {
            errno = 0;
            std::FILE *fp = std::fopen(path(f).c_str(), "wx");
            if (fp == nullptr) {
                why = "cannot create " + path(f) + ": " + std::strerror(errno);
                for (auto &kv : files) {
                    kv.second.close();
                }
                files.clear();
                for (const std::string &c : created) {
                    if (std::remove(path(c).c_str()) != 0) {
                        why += "; could not remove the empty " + c;
                    }
                }
                return false;
            }
            created.emplace_back(f);
            files.emplace(f, tsv_file(fp, f));
        }
        files["preflight.tsv"].line("key\tvalue");
        files["power.tsv"].line(power_row::header());
        files["cells.tsv"].line(slot::cell_row::header());
        files["times.tsv"].line(slot::times_header());
        files["gate-times.tsv"].line(slot::gate_times_header());
        files["void.tsv"].line("key\tvalue");
        files["end.tsv"].line("key\tvalue");
        return true;
    };
    h.utc = utc_now;
    h.host = [] {
        const clockdiag::sys::sys_info si = clockdiag::sys::sysinfo();
        return micro::host_facts{si.hw_model,    si.cpu_brand,        si.macos_version,
                                 si.macos_build, FCP_SLOT_BUILD_TYPE, FCP_SLOT_NATIVE != 0,
                                 utc_now()};
    };
    h.binary = [] {
        slot::binary_facts b;
        b.path = executable_path();
        std::string why;
        if (b.path.empty() || !sha256_file(b.path, b.sha256, why)) {
            b.sha256 = "NA";
        }
        return b;
    };
    // The list's hash is of the bytes the tool parsed, not of the file read again.
    h.file_sha256 = [&](const std::string &, std::string &hex, std::string &) {
        hex = list_sha;
        return true;
    };
    h.preflight_out = [&](const aa::key_values &kv) {
        tsv_file &f = files["preflight.tsv"];
        const bool ok = write_kv(f, kv);
        return f.close() && ok;
    };
    h.start_out = [&](const aa::key_values &kv) {
        errno = 0;
        std::FILE *fp = std::fopen(path("start.tsv").c_str(), "wx");
        if (fp == nullptr) {
            std::fprintf(stderr, "fcp_slot: cannot create start.tsv: %s\n", std::strerror(errno));
            return false;
        }
        tsv_file f(fp, "start.tsv");
        f.line("key\tvalue");
        const bool ok = write_kv(f, kv);
        return f.close() && ok;
    };
    h.length_begin = [&](std::uint64_t n) {
        length_blobs = std::make_unique<blob_dir>();
        ledger = std::make_unique<length_ledger>(o.out, n);
    };
    h.length_end = [&](std::uint64_t) {
        length_blobs.reset();
        if (ledger && !ledger->close() && !ledger_failed) {
            ledger_failed = true;
            std::fprintf(stderr, "fcp_slot: %s; the output is incomplete\n",
                         clockdiag::redact_home(ledger->error(), home).c_str());
        }
        ledger.reset();
    };
    h.ledger = [&](const micro::ledger_rec &rec) {
        if (ledger && !ledger->line(rec.format()) && !ledger_failed) {
            ledger_failed = true;
            std::fprintf(stderr, "fcp_slot: %s; the output is incomplete\n",
                         clockdiag::redact_home(ledger->error(), home).c_str());
        }
    };
    h.flush = [&](const slot::run_data &d) {
        if (files.empty()) {
            return;
        }
        files["power.tsv"].rows(d.power);
        files["cells.tsv"].rows(d.cells);
        files["times.tsv"].rows(d.times);
        files["gate-times.tsv"].rows(d.gate_times);
        for (auto &kv : files) {
            check_file(kv.second);
        }
    };
    h.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    h.to_ns = [](std::uint64_t t) { return ticks_to_ns(t); };
    h.sentinel = [&] {
        session_blobs = std::make_unique<blob_dir>();
        const std::vector<std::uint8_t> blob = planner::plan_blob(aa::kSentinelN, false, false);
        return plan_file_factory(session_blobs->write("sentinel.blob", blob), blob.size());
    };
    h.make_factory = [&](const slot::candidate_spec &c) -> factory {
        if (c.key == slot::kVdspKey) {
            return vdsp::vdsp_factory(c.n,
                                      c.tree == "vdsp:fft" ? vdsp::entry::fft : vdsp::entry::dft);
        }
        // The plan is lowered again and checked against its key; its bytes go once written, and
        // the batches read the file (§3, Memory).
        const std::vector<std::uint8_t> blob = slot::blob_of({c.n, c.key, c.tree, ""});
        if (sha256_hex(blob) != c.sha256) {
            throw std::runtime_error("the plan of " + c.key + " lowered to other bytes than " +
                                     c.sha256);
        }
        return plan_file_factory(length_blobs->write(c.key + ".blob", blob), blob.size());
    };

    slot::run_data d;
    int session = 0;
    try {
        session = slot::run_slot(length_table::builtin(), o, list, home, t_start, h, d);
    } catch (const std::exception &ex) {
        // run_slot catches what a length or the sentinel throws; this is a last resort, so that
        // the rows made so far still reach their files.
        std::fprintf(stderr, "fcp_slot: %s\n", ex.what());
        session = 3;
        h.flush(d);
    }
    if (files.empty()) {
        return session; // refused before the files were created: nothing to close
    }
    write_kv(files["void.tsv"], slot::void_lines(d.verdict));
    bool write_failed = ledger_failed || std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
    for (auto &kv : files) {
        if (kv.first != "end.tsv") {
            kv.second.close();
        }
        write_failed = !check_file(kv.second) || write_failed;
    }
    int exit = clockdiag::final_exit(session, write_failed);
    aa::key_values end =
        slot::end_record(d, utc_now(), ticks_to_ns(now_ticks() - t_start) / 1e9, exit);
    for (const std::string &line : d.battery) {
        end.emplace_back("battery", line);
    }
    // end.tsv records the exit as it then stands. Only its own write or close can fail after that
    // line, and the process's exit is then the record, as in fcp_stageb.
    const bool end_ok = write_kv(files["end.tsv"], end);
    exit = clockdiag::final_exit(exit, !(files["end.tsv"].close() && end_ok));
    if (assertion != kIOPMNullAssertionID) {
        IOPMAssertionRelease(assertion);
    }
    if (exit == 3 && session == 0) {
        std::fprintf(stderr, "fcp_slot: exit 3: the attempt ran, but its output is incomplete\n");
    }
    return exit;
}

} // namespace

int main(int argc, char **argv)
{
    slot::options o;
    o.release_native = std::strcmp(FCP_SLOT_BUILD_TYPE, "Release") == 0 && FCP_SLOT_NATIVE;
    o.build = FCP_SLOT_BUILD;
    std::string why;
    if (slot::parse_args(std::vector<std::string>(argv + 1, argv + argc), o, why) !=
        slot::command::run) {
        std::fprintf(stderr,
                     "fcp_slot: %s\n"
                     "usage: fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR "
                     "[--max-load15 X]\n"
                     "       fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE "
                     "--out DIR\n",
                     why.c_str());
        return 2;
    }
    std::vector<slot::list_row> list;
    std::string list_sha;
    try {
        std::ifstream in(o.list, std::ios::binary);
        if (!in) {
            std::fprintf(stderr, "fcp_slot: cannot read %s\n", o.list.c_str());
            return 2;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
        if (in.bad()) {
            std::fprintf(stderr, "fcp_slot: cannot read %s whole\n", o.list.c_str());
            return 2;
        }
        list_sha = sha256_hex(
            std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
        std::istringstream text(bytes);
        list = slot::read_list(text);
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "fcp_slot: %s\n", ex.what());
        return 2;
    }
    std::printf("fcp_slot: %s, attempt %d, rehearsal mode (train lengths only)\n",
                slot::name_of(o.slot).c_str(), o.attempt);
    std::fflush(stdout);
    return run_attempt(o, list, list_sha);
}
