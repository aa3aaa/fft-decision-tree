// fcp_slot: one attempt at a timing slot (S1-S3, E1-E3, T1-T3) of docs/prereg.md §3, from a plan
// list (docs/slot.md, bench/slot.hpp), or one part of E0 or T0, which plans one length with B3m and
// B4 and times every planner's planning there (docs/slot.md section 9, bench/part.hpp). Rehearsals
// run on train lengths, as below. Eval mode, on test lengths, is the launcher's to start
// (docs/eval.md section 6).
//
//     fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR [--max-load15 X]
//     fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE --out DIR
//                                              (three rounds; never under results/)
//     fcp_slot --rehearsal --slot E0 --attempt K --n N --estimate THETA0 --out DIR
//              [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA] [--vdsp RULE] [--partial]
//              [--following-part] [--time-limit-s S] [--max-load15 X] [--smoke]
//
// --out must be an existing, empty directory; the tool never creates one and never overwrites a
// file. A run does the preflight itself, holds the bench lock and a power assertion until it
// exits, and prints progress and flag counts only. The exit codes are run_slot's (run_part's).
// The launcher (fcp_launch, docs/launch.md) adds --commit, --launcher-sha256 and --handshake: with
// the last, the run waits after its start record for the launcher's push (slot::kStartReadyLine).
// It also adds --heartbeat-fd, the pipe its watchdog listens on, and --watchdog-s, for the record.
#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "digest.hpp"
#include "fcp/planner.hpp"
#include "lengths.hpp"
#include "part.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "slot.hpp"
#include "sysprobe.hpp"
#include "vdsp.hpp"

#include "accuracy_file.hpp"
#include "b2.hpp"
#include "explain.hpp"
#include "features.hpp"
#include "plan_accuracy.hpp"

#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dirent.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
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
#include <thread>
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

// Created after the system checks, each with its header; start.tsv and the ledgers are created when
// they are written.
using file_list = std::vector<std::pair<std::string, std::string>>;

file_list slot_files()
{
    return {{"preflight.tsv", "key\tvalue"},
            {"power.tsv", power_row::header()},
            {"cells.tsv", slot::cell_row::header()},
            {"times.tsv", slot::times_header()},
            {"gate-times.tsv", slot::gate_times_header()},
            {"tries.tsv", try_row::header()},
            {"waits.tsv", slot::wait_row::header()},
            {"void.tsv", "key\tvalue"},
            {"end.tsv", "key\tvalue"}};
}

// An E0 or T0 part's; plans.tsv is written whole at the end, as a plan list.
file_list part_files()
{
    return {{"preflight.tsv", "key\tvalue"},
            {"power.tsv", power_row::header()},
            {"planning.tsv", slot::planning_row::header()},
            {"checks.tsv", slot::check_row::header()},
            {"plans.tsv", ""},
            {"void.tsv", "key\tvalue"},
            {"end.tsv", "key\tvalue"}};
}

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

// The process's peak resident memory, in bytes (macOS gives ru_maxrss in bytes).
std::uint64_t peak_rss_bytes()
{
    rusage ru{};
    return getrusage(RUSAGE_SELF, &ru) == 0 ? static_cast<std::uint64_t>(ru.ru_maxrss) : 0;
}

// One ledger file set per length: ledger-<n>-<part>.tsv, each below the cap, each opening with
// header.
class length_ledger {
  public:
    length_ledger(std::string dir, std::uint64_t n, std::string header)
        : dir_(std::move(dir)), n_(n), header_(std::move(header)), parts_(header_.size() + 1)
    {
    }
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
            write(header_ + "\n");
        }
        largest_ = std::max(largest_, parts_.bytes());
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
    // What is written so far, to the file: before a wait, so that a stop in it loses none.
    bool flush()
    {
        if (f_ != nullptr && std::fflush(f_) != 0 && ok_) {
            ok_ = false;
            error_ = "flushing " + slot::ledger_name(n_, part_) + " failed";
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
    // The largest of its files, in bytes.
    std::uint64_t largest() const
    {
        return largest_;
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
    std::string header_;
    slot::ledger_parts parts_;
    int part_ = 0;
    std::FILE *f_ = nullptr;
    bool ok_ = true;
    std::string error_;
    std::uint64_t largest_ = 0;
};

load_reading load_at_start; // read first thing in main

// What an attempt's system hooks and output files share.
struct attempt_io {
    attempt_io(const slot::options &opts, file_list list) : o(opts), names(std::move(list))
    {
        const char *home_env = std::getenv("HOME");
        home = home_env != nullptr ? home_env : "";
        popt.max_load15 = o.max_load15;
        popt.load_at_start = load_at_start;
        popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";
    }
    attempt_io(const attempt_io &) = delete;
    attempt_io &operator=(const attempt_io &) = delete;

    const slot::options &o;
    file_list names;
    std::string home;
    preflight_options popt;
    std::map<std::string, tsv_file> files;
    std::map<std::string, bool> reported;
    IOPMAssertionID assertion = kIOPMNullAssertionID;
    std::unique_ptr<blob_dir> session_blobs;
    bool ledger_failed = false;
    std::uint64_t largest_ledger = 0;
    std::uint64_t last_beat_ns = 0;

    std::string path(const std::string &f) const
    {
        return o.out + "/" + f;
    }
    bool check_file(tsv_file &f)
    {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr, "fcp_slot: writing %s failed: %s; the output is incomplete\n",
                         clockdiag::redact_home(path(f.name()), home).c_str(),
                         std::strerror(f.error()));
        }
        return f.ok();
    }
    bool write_kv(tsv_file &f, const aa::key_values &kvs)
    {
        for (const auto &kv : kvs) {
            f.line(kv.first + "\t" + kv.second);
        }
        f.flush();
        return check_file(f);
    }
    void ledger_closed(length_ledger &l)
    {
        largest_ledger = std::max(largest_ledger, l.largest());
        if (!l.close()) {
            ledger_error(l);
        }
    }
    void ledger_line(length_ledger *l, const std::string &text)
    {
        if (l != nullptr && !l->line(text)) {
            ledger_error(*l);
        }
        beat();
    }
    void ledger_flush(length_ledger *l)
    {
        if (l != nullptr && !l->flush()) {
            ledger_error(*l);
        }
    }
    // Said once: the run goes on, and its exit is 3.
    void ledger_error(const length_ledger &l)
    {
        if (!ledger_failed) {
            ledger_failed = true;
            std::fprintf(stderr, "fcp_slot: %s; the output is incomplete\n",
                         clockdiag::redact_home(l.error(), home).c_str());
        }
    }
    // The launcher's watchdog hears that batches still end: one byte on --heartbeat-fd, at most
    // once a second, after a ledger line (every batch writes one; a part's line holds three), and
    // after each window of a wait for a quiet Mac, when none runs (deviation 13).
    // The descriptor does not block: a full pipe drops the byte rather than stall the timing.
    void beat()
    {
        if (o.heartbeat_fd < 0) {
            return;
        }
        const std::uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (last_beat_ns != 0 && now - last_beat_ns < 1000000000ULL) {
            return;
        }
        last_beat_ns = now;
        [[maybe_unused]] const ssize_t put = write(o.heartbeat_fd, "b", 1);
    }

    // After the attempt: void.tsv, then every file closed but end.tsv, the exit as it then
    // stands, and end.tsv with end(exit), peak memory, the largest ledger file and the battery
    // report. end.tsv records the exit as it then stands; only its own write or close can fail
    // after that line, and the process's exit is then the record, as in fcp_stageb.
    int finish(int session, const aa::key_values &void_lines,
               const std::function<aa::key_values(int)> &end,
               const std::vector<std::string> &battery)
    {
        write_kv(files["void.tsv"], void_lines);
        bool write_failed = ledger_failed || std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
        for (auto &kv : files) {
            if (kv.first != "end.tsv") {
                kv.second.close();
            }
            write_failed = !check_file(kv.second) || write_failed;
        }
        int exit = clockdiag::final_exit(session, write_failed);
        aa::key_values lines = end(exit);
        lines.emplace_back("peak_rss_bytes", std::to_string(peak_rss_bytes()));
        lines.emplace_back("largest_ledger_bytes", std::to_string(largest_ledger));
        for (const std::string &line : battery) {
            lines.emplace_back("battery", line);
        }
        const bool end_ok = write_kv(files["end.tsv"], lines);
        exit = clockdiag::final_exit(exit, !(files["end.tsv"].close() && end_ok));
        if (assertion != kIOPMNullAssertionID) {
            IOPMAssertionRelease(assertion);
            assertion = kIOPMNullAssertionID;
        }
        if (exit == 3 && session == 0) {
            std::fprintf(stderr,
                         "fcp_slot: exit 3: the attempt ran, but its output is incomplete\n");
        }
        return exit;
    }
};

// The hooks every attempt shares: the system's checks and readers, the output files' creation,
// the records, stdout, the clock and the sentinel.
slot::hooks system_hooks(attempt_io &io)
{
    slot::hooks h;
    h.files_absent = [&io](std::string &why) {
        const std::string &out = io.o.out;
        struct stat st{};
        if (stat(out.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            why = out + " is not an existing directory (the tool never creates one)";
            return false;
        }
        DIR *dir = opendir(out.c_str());
        if (dir == nullptr) {
            why = "cannot list " + out;
            return false;
        }
        bool empty = true;
        while (const dirent *e = readdir(dir)) {
            if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) {
                empty = false;
                why = out + " is not empty: it holds " + e->d_name;
                break;
            }
        }
        closedir(dir);
        return empty;
    };
    h.resolve = real_path;
    h.preflight = [&io](power_sample *gate) { return preflight(io.popt, gate); };
    h.qos = [] { return set_interactive_qos(); };
    h.hold_power = [&io](std::string &why) {
        // §3 (Void): the harness holds a power assertion while an attempt runs. It is released
        // when the attempt's files are closed, or when the process exits.
        const CFStringRef name = CFSTR("fcp_slot attempt");
        if (IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep,
                                        kIOPMAssertionLevelOn, name,
                                        &io.assertion) != kIOReturnSuccess) {
            why = "IOPMAssertionCreateWithName refused";
            return false;
        }
        return true;
    };
    h.power = [] { return read_power(); };
    h.thermal = [] { return read_thermal_level(); };
    h.threads = [] { return read_thread_count(); };
    h.asleep = asleep_ticks;
    h.create_files = [&io](std::string &why) {
        std::vector<std::string> created;
        for (const auto &[f, header] : io.names) {
            errno = 0;
            std::FILE *fp = std::fopen(io.path(f).c_str(), "wx");
            if (fp == nullptr) {
                why = "cannot create " + io.path(f) + ": " + std::strerror(errno);
                for (auto &kv : io.files) {
                    kv.second.close();
                }
                io.files.clear();
                for (const std::string &c : created) {
                    if (std::remove(io.path(c).c_str()) != 0) {
                        why += "; could not remove the empty " + c;
                    }
                }
                return false;
            }
            created.push_back(f);
            io.files.emplace(f, tsv_file(fp, f));
        }
        for (const auto &[f, header] : io.names) {
            if (!header.empty()) {
                io.files[f].line(header);
            }
        }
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
    h.preflight_out = [&io](const aa::key_values &kv) {
        tsv_file &f = io.files["preflight.tsv"];
        const bool ok = io.write_kv(f, kv);
        return f.close() && ok;
    };
    h.start_out = [&io](const aa::key_values &kv) {
        errno = 0;
        std::FILE *fp = std::fopen(io.path("start.tsv").c_str(), "wx");
        if (fp == nullptr) {
            std::fprintf(stderr, "fcp_slot: cannot create start.tsv: %s\n", std::strerror(errno));
            return false;
        }
        tsv_file f(fp, "start.tsv");
        f.line("key\tvalue");
        const bool ok = io.write_kv(f, kv);
        return f.close() && ok;
    };
    h.flush = [&io](const slot::run_data &d) {
        if (io.files.empty()) {
            return;
        }
        io.files["power.tsv"].rows(d.power);
        for (auto &kv : io.files) {
            io.check_file(kv.second);
        }
    };
    h.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    if (io.o.handshake) {
        // docs/launch.md: the launcher pushes the start record, then replies.
        h.before_timing = [](std::string &why) { return slot::await_push(stdin, stdout, why); };
    }
    h.to_ns = [](std::uint64_t t) { return ticks_to_ns(t); };
    h.sentinel = [&io] {
        io.session_blobs = std::make_unique<blob_dir>();
        const std::vector<std::uint8_t> blob = planner::plan_blob(aa::kSentinelN, false, false);
        return plan_file_factory(io.session_blobs->write("sentinel.blob", blob), blob.size());
    };
    return h;
}

// A θ file, read once: its bytes' SHA-256 and θ as parse_theta reads them.
struct theta_file {
    std::string sha256;
    planner::model::theta theta;
};

// A file's bytes, read once, and their SHA-256.
bool read_bytes(const std::string &path, std::string &bytes, std::string &sha256, std::string &why)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        why = "cannot read " + path;
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (in.bad()) {
        why = "cannot read " + path + " whole";
        return false;
    }
    sha256 =
        sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
    return true;
}

bool read_theta(const std::string &path, theta_file &out, std::string &why)
{
    std::string bytes;
    if (!read_bytes(path, bytes, out.sha256, why)) {
        return false;
    }
    try {
        std::istringstream text(bytes);
        out.theta = planner::model::parse_theta(text);
    } catch (const std::exception &e) {
        why = path + ": " + e.what();
        return false;
    }
    return true;
}

// The θ files that o names, each read once, by path.
bool read_thetas(const slot::options &o, std::map<std::string, theta_file> &out, std::string &why)
{
    for (const auto &[option, path] : slot::input_files(o)) {
        if (option == "--accuracy" || out.count(path) != 0) {
            continue;
        }
        theta_file f;
        if (!read_theta(path, f, why)) {
            why = option + ": " + why;
            return false;
        }
        out.emplace(path, std::move(f));
    }
    return true;
}

// The fitted planners' θ, for planners_of.
void add_fits(const slot::options &o, const std::map<std::string, theta_file> &thetas,
              slot::list_request &q)
{
    for (std::size_t f = 0; f < 3; ++f) {
        if (!o.b2[f].empty()) {
            q.b2[f] = thetas.at(o.b2[f]).theta;
        }
        if (!o.b1fit[f].empty()) {
            q.b1fit[f] = thetas.at(o.b1fit[f]).theta;
        }
    }
}

// What an attempt reads, each file once: a slot's plan list, the θ files, and in eval mode
// accuracy-model-v1.tsv. shas has each file's SHA-256, of the bytes parsed, by path.
struct slot_inputs {
    std::vector<slot::list_row> list;
    std::map<std::string, theta_file> thetas;
    std::vector<slot::accuracy_line> accuracy;
    std::map<std::string, std::string> shas;
};

bool read_slot_inputs(const slot::options &o, slot_inputs &out, std::string &why)
{
    std::string bytes;
    if (!slot::is_part(o.slot) && !read_bytes(o.list, bytes, out.shas[o.list], why)) {
        return false;
    }
    if (!read_thetas(o, out.thetas, why)) {
        return false;
    }
    for (const auto &[path, f] : out.thetas) {
        out.shas[path] = f.sha256;
    }
    try {
        if (!slot::is_part(o.slot)) {
            std::istringstream list(bytes);
            out.list = slot::read_list(list);
        }
        if (!o.accuracy.empty()) {
            if (!read_bytes(o.accuracy, bytes, out.shas[o.accuracy], why)) {
                return false;
            }
            std::istringstream accuracy(bytes);
            out.accuracy = slot::read_accuracy(accuracy);
        }
    } catch (const std::exception &e) {
        why = e.what();
        return false;
    }
    return true;
}

// The hooks on what was read: a file's hash is of the bytes the tool parsed, not of the file read
// again, and the check against accuracy-model-v1.tsv plans `lengths` again.
void add_input_hooks(slot::hooks &h, const slot::options &o, const slot_inputs &inputs,
                     const std::vector<std::uint64_t> &lengths, attempt_io &io)
{
    h.file_sha256 = [&inputs](const std::string &path, std::string &hex, std::string &why) {
        const auto it = inputs.shas.find(path);
        if (it == inputs.shas.end()) {
            why = path + " was not read";
            return false;
        }
        hex = it->second;
        return true;
    };
    h.accuracy = [&o, &inputs, lengths, &io](const std::vector<slot::list_row> &rows,
                                             slot::drop_set &drops, std::string &why) {
        slot::list_request q;
        q.slot = slot::slot_id::e1; // all ten planners, whatever the slot times
        add_fits(o, inputs.thetas, q);
        why = slot::accuracy_refusal(lengths, inputs.accuracy, rows, slot::planners_of(q), drops,
                                     [&io] { io.beat(); });
        return why.empty();
    };
}

int run_attempt(const slot::options &o, const slot_inputs &inputs)
{
    const std::uint64_t t_start = now_ticks();
    attempt_io io(o, slot_files());
    std::unique_ptr<blob_dir> length_blobs;
    std::unique_ptr<length_ledger> ledger;

    slot::hooks h = system_hooks(io);
    add_input_hooks(h, o, inputs, slot::eval_lengths(length_table::builtin(), o.slot), io);
    h.length_begin = [&](std::uint64_t n) {
        length_blobs = std::make_unique<blob_dir>();
        ledger = std::make_unique<length_ledger>(o.out, n, micro::ledger_rec::header());
    };
    h.length_end = [&](std::uint64_t) {
        length_blobs.reset();
        if (ledger) {
            io.ledger_closed(*ledger);
        }
        ledger.reset();
    };
    h.ledger = [&](const micro::ledger_rec &rec) { io.ledger_line(ledger.get(), rec.format()); };
    h.sleep = [](double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); };
    h.alive = [&io] { io.beat(); };
    h.flush = [&](const slot::run_data &d) {
        if (io.files.empty()) {
            return;
        }
        io.ledger_flush(ledger.get());
        io.files["power.tsv"].rows(d.power);
        io.files["cells.tsv"].rows(d.cells);
        io.files["times.tsv"].rows(d.times);
        io.files["gate-times.tsv"].rows(d.gate_times);
        io.files["tries.tsv"].rows(d.tries);
        io.files["waits.tsv"].rows(d.waits);
        for (auto &kv : io.files) {
            io.check_file(kv.second);
        }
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
        session = slot::run_slot(length_table::builtin(), o, inputs.list, io.home, t_start, h, d);
    } catch (const std::exception &ex) {
        // run_slot catches what a length or the sentinel throws; this is a last resort, so that
        // the rows made so far still reach their files.
        std::fprintf(stderr, "fcp_slot: %s\n", ex.what());
        session = 3;
        h.flush(d);
    }
    if (io.files.empty()) {
        return session; // refused before the files were created: nothing to close
    }
    return io.finish(
        session, slot::void_lines(d.verdict),
        [&](int exit) {
            return slot::end_record(d, utc_now(), ticks_to_ns(now_ticks() - t_start) / 1e9, exit);
        },
        d.battery);
}

// t_start is the process's start, from which a part's time limit counts.
int run_part_attempt(const slot::options &o, const slot_inputs &inputs, std::uint64_t t_start)
{
    attempt_io io(o, part_files());
    std::unique_ptr<blob_dir> blobs;
    std::unique_ptr<length_ledger> ledger;
    std::unique_ptr<test::reference_set> reference;
    std::uint64_t blob_count = 0;

    slot::hooks h = system_hooks(io);
    add_input_hooks(h, o, inputs, {o.n}, io);
    h.alive = [&io] {
        io.beat();
    }; // entry 16: a wait's windows, in which no ledger line is written

    slot::list_request q;
    q.slot = o.slot;
    q.lengths = {o.n};
    add_fits(o, inputs.thetas, q);
    slot::vdsp_rule rule = slot::vdsp_rule::none;
    slot::parse_vdsp_rule(o.vdsp, rule);

    slot::part_hooks p;
    p.planners = slot::planners_of(q);
    if (rule != slot::vdsp_rule::none) {
        // vDSP's setup, made and freed, with the entry point the list maker gives it.
        p.vdsp = [n = o.n, rule]() -> std::string {
            const bool fft =
                rule == slot::vdsp_rule::fft_else_dft && vdsp::accepts(n, vdsp::entry::fft);
            const bool dft = !fft && vdsp::accepts(n, vdsp::entry::dft);
            if (!fft && !dft) {
                return "";
            }
            const vdsp::entry e = fft ? vdsp::entry::fft : vdsp::entry::dft;
            const vdsp::transform t(n, e, false);
            return std::string(vdsp::name(e));
        };
    }
    p.make_factory = [&](std::shared_ptr<const std::vector<std::uint8_t>> blob) -> factory {
        // Each plan's bytes go once written, and its batches read the file (§3, Memory). The file
        // goes with the factory, after the plan's last batch: a part times too many plans to keep
        // their files to its end.
        if (!blobs) {
            blobs = std::make_unique<blob_dir>();
        }
        return blobs->transient("p" + std::to_string(++blob_count) + ".blob", *blob);
    };
    if (!o.estimate.empty()) {
        // θ0's prediction, in ns per call: a rehearsed plan's expected time, for its m. Without
        // --estimate, a rehearsal's run_part refuses before anything runs.
        namespace pm = planner::model;
        const pm::fixed_theta theta0 = pm::to_fixed(inputs.thetas.at(o.estimate).theta);
        p.estimate_ns = [theta0](const format::plan &pl) {
            const std::vector<pm::op_shape> shapes = pm::shapes_of(pl);
            return pm::predicted(theta0,
                                 pm::cost(theta0, pm::features_of(shapes, pm::feature_params{})));
        };
    }
    p.ledger = [&](const in_context::ledger_line &l) {
        if (!ledger) {
            ledger = std::make_unique<length_ledger>(o.out, o.n, in_context::ledger_header());
        }
        io.ledger_line(ledger.get(), in_context::ledger_text(l));
    };
    p.check = [&](const planner::tree &t) {
        // §4's check, untimed; its reference is made once, at the first check.
        if (!reference) {
            reference = test::reference_of(o.n);
        }
        const test::accuracy_row r = test::check_tree(o.n, "-", t, false, false, *reference);
        return slot::accuracy{r.sha256, r.L, r.bound, r.error, r.verdict};
    };
    p.flush = [&io](const slot::part_data &d) {
        if (io.files.empty()) {
            return;
        }
        io.files["power.tsv"].rows(d.run.power);
        io.files["planning.tsv"].rows(d.planning);
        io.files["checks.tsv"].rows(d.checks);
        for (auto &kv : io.files) {
            io.check_file(kv.second);
        }
    };

    slot::part_data d;
    int session = 0;
    try {
        session = slot::run_part(length_table::builtin(), o, io.home, t_start, h, p, d);
    } catch (const std::exception &ex) {
        // run_part catches what its steps throw; this is a last resort, so that the rows made so
        // far still reach their files.
        std::fprintf(stderr, "fcp_slot: %s\n", ex.what());
        session = 3;
        d.void_d = true;
        d.stopped = ex.what();
        p.flush(d);
    }
    blobs.reset();
    if (ledger) {
        io.ledger_closed(*ledger);
    }
    if (io.files.empty()) {
        return session; // refused before the files were created: nothing to close
    }
    // The choices as a plan list, for E1's (T1's).
    const std::string text = slot::list_text(
        {"fcp_slot " + slot::name_of(o.slot) + " part, n " + std::to_string(o.n) + ", attempt " +
             std::to_string(o.attempt) + ", " + slot::mode_name(o) + ": B3m's and B4's choices",
         "checks.tsv holds their section 4 checks; docs/slot.md section 9"},
        d.plans);
    tsv_file &plans = io.files["plans.tsv"];
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        plans.line(line);
    }
    return io.finish(
        session, slot::part_void_lines(d),
        [&](int exit) {
            return slot::part_end_record(d, o.n, utc_now(),
                                         ticks_to_ns(now_ticks() - t_start) / 1e9, exit);
        },
        d.run.battery);
}

} // namespace

int main(int argc, char **argv)
{
    const std::uint64_t t_main = now_ticks();
    load_at_start = read_load(); // before the list's plans are checked, which takes minutes
    slot::options o;
    o.release_native = std::strcmp(FCP_SLOT_BUILD_TYPE, "Release") == 0 && FCP_SLOT_NATIVE;
    o.build = FCP_SLOT_BUILD;
    std::string why;
    if (slot::parse_args(std::vector<std::string>(argv + 1, argv + argc), o, why) !=
        slot::command::run) {
        std::fprintf(
            stderr,
            "fcp_slot: %s\n"
            "usage: fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR "
            "[--max-load15 X]\n"
            "       fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE --out DIR\n"
            "       fcp_slot --rehearsal --slot E0 --attempt K --n N --estimate THETA0 --out DIR\n"
            "                [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA] "
            "[--vdsp RULE] [--partial]\n"
            "                [--following-part] [--time-limit-s S] [--max-load15 X] "
            "[--smoke]\n"
            "Eval mode (--eval) is the launcher's to start: fcp_launch --eval, docs/eval.md\n",
            why.c_str());
        return 2;
    }
    o.pid = static_cast<long>(getpid());
    o.ppid = static_cast<long>(getppid());
    if (o.heartbeat_fd >= 0 && fcntl(o.heartbeat_fd, F_GETFD) == -1) {
        std::fprintf(stderr, "fcp_slot: refusing to start: --heartbeat-fd %d is not open\n",
                     o.heartbeat_fd);
        return 2;
    }
    if (o.heartbeat_fd >= 0) {
        // The heartbeat is fcp_slot's own: a command it runs (pmset, sysctl) does not inherit it.
        fcntl(o.heartbeat_fd, F_SETFD, FD_CLOEXEC);
    }
    if (slot::is_part(o.slot)) {
        // The part's own refusal comes before its θ files are read; run_part makes it again.
        if (const std::string refusal = slot::part_refusal(length_table::builtin(), o);
            !refusal.empty()) {
            std::fprintf(stderr, "fcp_slot: refusing to start: %s\n", refusal.c_str());
            return 2;
        }
        slot_inputs inputs;
        if (!read_slot_inputs(o, inputs, why)) {
            std::fprintf(stderr, "fcp_slot: %s\n", why.c_str());
            return 2;
        }
        std::printf("fcp_slot: %s part, n %llu, attempt %d, %s\n", slot::name_of(o.slot).c_str(),
                    static_cast<unsigned long long>(o.n), o.attempt,
                    o.eval ? "eval mode" : "rehearsal mode (train lengths only)");
        std::fflush(stdout);
        return run_part_attempt(o, inputs, t_main);
    }
    slot_inputs inputs;
    if (!read_slot_inputs(o, inputs, why)) {
        std::fprintf(stderr, "fcp_slot: %s\n", why.c_str());
        return 2;
    }
    std::printf("fcp_slot: %s, attempt %d, %s\n", slot::name_of(o.slot).c_str(), o.attempt,
                o.eval ? "eval mode" : "rehearsal mode (train lengths only)");
    std::fflush(stdout);
    return run_attempt(o, inputs);
}
