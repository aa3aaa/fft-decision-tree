// fcp_slotlist: a slot's plan list (docs/slot.md §2 and §8), made by planning every length with
// every planner the slot times. It plans and lowers, and times nothing.
//
//   fcp_slotlist --slot SLOT --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
//                [--b2_1 THETA] [--b2_2 THETA] [--b2_3 THETA]
//                [--b1fit_1 THETA] [--b1fit_2 THETA] [--b1fit_3 THETA]
//                [--vdsp none|dft|fft-else-dft] [--audit K] [--partial]
//
//   fcp_slotlist --null-control --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
//                --b2_1 THETA --b2_2 THETA --b2_3 THETA
//
//   fcp_slotlist --for-accuracy --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
//                --b2_1 THETA ... --b1fit_3 THETA
//
//   fcp_slotlist --eval (--for-accuracy | --slot SLOT [--choices FILE]) --out FILE
//
// The second form is the list of the null control (docs/gate.md section 6): a rehearsal of S1 in
// which a second copy of each B2_f's plan plays B1'-fit_f.
//
// The third form writes fcp_accuracy's input instead: every model-v1 planner's tree and all 64
// audit places at each length, those with no plan included (docs/accuracy.md section 5).
//
// The fourth form is the model freeze's (docs/freeze.md): the test lengths themselves. Its θ, its
// vDSP rule and its accuracy file come from the commit the checkout is at, never from an option or
// the working tree, and it refuses until step 1 of docs/prereg.md section 2 is on GitHub
// (bench/freeze.hpp).
//
// --choices adds B3m's and B4's plans, from fcp_read's choices.tsv, to an E or T slot's list.
//
// SLOT is S1-S3, E1-E3 or T1-T3. In the first three, every length must be a train length
// (bench/slot_list.hpp). --audit defaults to 64 in E and T slots and 0 in S slots. --partial allows
// a list that leaves candidates out (smoke runs). The list is checked as fcp_slot checks it before
// it is written, and FILE must not exist.
//
// Exit status: 0 written; 1 a planner failed, or the list made fails fcp_slot's check (a bug);
// 2 a usage error, a refusal or an unreadable input; 3 the list cannot be written.
#include "clockdiag.hpp"
#include "digest.hpp"
#include "explain.hpp"
#include "freeze.hpp"
#include "lengths.hpp"
#include "slot.hpp"
#include "slot_list.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::slot;

int usage(const std::string &why)
{
    std::fprintf(stderr,
                 "fcp_slotlist: %s\n"
                 "usage: fcp_slotlist --slot SLOT --rehearsal --out FILE (--n N[,N...] | "
                 "--lengths FILE)...\n"
                 "                    [--b2_1 THETA] [--b2_2 THETA] [--b2_3 THETA]\n"
                 "                    [--b1fit_1 THETA] [--b1fit_2 THETA] [--b1fit_3 THETA]\n"
                 "                    [--vdsp none|dft|fft-else-dft] [--audit K] [--partial]\n"
                 "       fcp_slotlist --null-control --rehearsal --out FILE (--n N[,N...] | "
                 "--lengths FILE)...\n"
                 "                    --b2_1 THETA --b2_2 THETA --b2_3 THETA\n"
                 "       fcp_slotlist --for-accuracy --rehearsal --out FILE (--n N[,N...] | "
                 "--lengths FILE)...\n"
                 "                    --b2_1 THETA ... --b1fit_3 THETA\n"
                 "       fcp_slotlist --eval (--for-accuracy | --slot SLOT [--choices FILE]) "
                 "--out FILE\n",
                 why.c_str());
    return 2;
}

bool parse_n(const std::string &s, std::uint64_t &out)
{
    if (s.empty() || s.size() > 9 || s.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    out = std::strtoull(s.c_str(), nullptr, 10);
    return out > 0;
}

std::string trimmed(const std::string &s)
{
    const std::size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) {
        return "";
    }
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

bool read_file(const std::string &path, std::string &bytes)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    bytes = ss.str();
    return !in.bad();
}

struct theta_input {
    std::string role, path, sha256;
};

// Writes text to a new file; the exit code.
int write_new(const std::string &out, const std::string &text)
{
    std::FILE *f = std::fopen(out.c_str(), "wx");
    if (f == nullptr) {
        std::fprintf(stderr, "fcp_slotlist: cannot create %s: %s\n", out.c_str(),
                     std::strerror(errno));
        return 3;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !written) {
        std::fprintf(stderr, "fcp_slotlist: writing %s failed\n", out.c_str());
        return 3;
    }
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    list_request q;
    std::string slot_name, out;
    std::string choices_path;
    std::vector<list_row> choices;
    bool rehearsal = false, audit_given = false, for_accuracy = false, vdsp_given = false;
    std::vector<theta_input> thetas;
    std::vector<std::string> args(argv + 1, argv + argc);
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--rehearsal") {
            rehearsal = true;
        } else if (a == "--eval") {
            q.eval = true;
        } else if (a == "--partial") {
            q.partial = true;
        } else if (a == "--for-accuracy") {
            for_accuracy = true;
        } else if (a == "--null-control") {
            q.null_control = true;
        } else if (!has_value) {
            return usage(a + " needs a value, or is not an option");
        } else if (a == "--slot") {
            slot_name = args[++i];
            if (!parse_slot(slot_name, q.slot)) {
                return usage("--slot takes S1-S3, E1-E3 or T1-T3; E0 and T0 plan by timing, "
                             "which is the launcher's E0 step");
            }
        } else if (a == "--choices") {
            choices_path = args[++i];
            std::string bytes;
            if (!read_file(choices_path, bytes)) {
                return usage("cannot read " + choices_path);
            }
            std::istringstream in(bytes);
            try {
                choices = read_list(in);
            } catch (const std::exception &e) {
                return usage("--choices " + choices_path + ": " + e.what());
            }
        } else if (a == "--out") {
            out = args[++i];
        } else if (a == "--n") {
            std::stringstream ss(args[++i]);
            std::string item;
            while (std::getline(ss, item, ',')) {
                std::uint64_t n = 0;
                if (!parse_n(item, n)) {
                    return usage("--n takes lengths separated by commas, not \"" + item + "\"");
                }
                q.lengths.push_back(n);
            }
        } else if (a == "--lengths") {
            std::string bytes;
            if (!read_file(args[++i], bytes)) {
                return usage("cannot read " + args[i]);
            }
            std::stringstream ss(bytes);
            std::string line;
            while (std::getline(ss, line)) {
                const std::string t = trimmed(line);
                if (t.empty() || t[0] == '#') {
                    continue;
                }
                std::uint64_t n = 0;
                if (!parse_n(t, n)) {
                    return usage(args[i] + " has a line that is not a length: \"" + t + "\"");
                }
                q.lengths.push_back(n);
            }
        } else if (a == "--vdsp") {
            vdsp_given = true;
            if (!parse_vdsp_rule(args[++i], q.vdsp)) {
                return usage("--vdsp takes none, dft or fft-else-dft");
            }
        } else if (a == "--audit") {
            std::uint64_t k = 0;
            if (args[i + 1] != "0" && !parse_n(args[i + 1], k)) {
                return usage("--audit takes a number of audit places, 0 to 64");
            }
            ++i;
            q.audit = static_cast<std::size_t>(k);
            audit_given = true;
        } else if (a.rfind("--b2_", 0) == 0 || a.rfind("--b1fit_", 0) == 0) {
            const std::string role = a.substr(2);
            const char f = role.back();
            if (role.size() != (role[1] == '2' ? 4u : 7u) || f < '1' || f > '3') {
                return usage("unknown option " + a);
            }
            std::optional<fcp::planner::model::theta> &slot =
                role[1] == '2' ? q.b2[static_cast<std::size_t>(f - '1')]
                               : q.b1fit[static_cast<std::size_t>(f - '1')];
            if (slot) {
                return usage(a + " is given twice");
            }
            const std::string path = args[++i];
            std::string bytes;
            if (!read_file(path, bytes)) {
                return usage("cannot read " + path);
            }
            try {
                std::istringstream in(bytes);
                slot = fcp::planner::model::parse_theta(in);
            } catch (const std::exception &e) {
                return usage(path + ": " + e.what());
            }
            thetas.push_back(
                {role, path,
                 sha256_hex({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()})});
        } else {
            return usage("unknown option " + a);
        }
    }
    if (rehearsal == q.eval) {
        return usage("it takes --rehearsal or --eval");
    }
    fcp::bench::launch::git_store git;
    fcp::bench::freeze::step1 frozen;
    if (q.eval) {
        if (!thetas.empty() || !q.lengths.empty() || audit_given || vdsp_given || q.partial ||
            q.null_control) {
            return usage("--eval takes --for-accuracy or --slot, --choices and --out: everything "
                         "else comes from step 1's commit");
        }
        if (std::string why; !fcp::bench::freeze::read_step1(git, frozen, why)) {
            std::fprintf(stderr, "fcp_slotlist: %s\n", why.c_str());
            return 2;
        }
        for (std::size_t f = 0; f < 3; ++f) {
            q.b2[f] = frozen.b2[f];
            q.b1fit[f] = frozen.b1fit[f];
        }
    }
    if (for_accuracy) {
        if (!slot_name.empty() || audit_given || vdsp_given || q.partial || q.null_control ||
            !choices_path.empty() || out.empty()) {
            return usage("--for-accuracy takes --out, the lengths and all six θ, and no other "
                         "option");
        }
        try {
            const std::string text = accuracy_plans(length_table::builtin(), q);
            return write_new(out, text);
        } catch (const std::invalid_argument &e) {
            return usage(e.what());
        } catch (const std::exception &e) {
            std::fprintf(stderr, "fcp_slotlist: %s; nothing written\n", e.what());
            return 1;
        }
    }
    if (q.null_control) {
        if (!slot_name.empty()) {
            return usage("--null-control is a rehearsal of S1: it takes no --slot");
        }
        slot_name = name_of(slot_id::s1);
        q.slot = slot_id::s1;
    }
    const length_table &table = length_table::builtin();
    if (q.eval && !slot_name.empty()) {
        if (is_part(q.slot)) {
            return usage(slot_name + " plans B3m and B4 in parts and takes no list");
        }
        q = fcp::bench::freeze::request_of(frozen, table, q.slot);
    }
    if (slot_name.empty() || out.empty() || q.lengths.empty()) {
        return usage("--slot, --out and at least one length are required");
    }
    if (!q.eval && !audit_given) {
        q.audit = is_gate(q.slot) ? 0 : kAuditPlans;
    }
    if (const std::string why = request_refusal(table, q); !why.empty()) {
        return usage(why);
    }

    made_list made;
    std::string text;
    try {
        if (q.eval) {
            made = fcp::bench::freeze::list_of_record(git, frozen, table, q.slot, choices);
        } else {
            made = make_list(table, q);
            add_choices(made, choices);
        }
        std::vector<std::string> comments{
            "fcp_slotlist: " + name_of(q.slot) +
                (q.eval ? " list of record, from " + frozen.commit : " rehearsal list") +
                (q.partial        ? ", partial: it leaves candidates out"
                 : q.null_control ? ", the null control: copy_f is b2_f's plan again"
                                  : ""),
            "lengths " + std::to_string(q.lengths.size()) + ", audit places " +
                std::to_string(q.audit) + ", vdsp " + name_of(q.vdsp)};
        for (const theta_input &t : thetas) {
            comments.push_back(t.role + " theta " + clockdiag::redact_home(t.path, home) +
                               " sha256 " + t.sha256);
        }
        comments.insert(comments.end(), frozen.fits.begin(), frozen.fits.end());
        if (!choices.empty()) {
            comments.push_back("b3m and b4: " + std::to_string(choices.size()) + " plans of " +
                               clockdiag::redact_home(choices_path, home));
        }
        for (const std::string &n : made.notes) {
            comments.push_back("note: " + n);
        }
        text = list_text(comments, made.rows);
        // The list as fcp_slot will read and check it.
        std::istringstream back(text);
        const std::vector<list_row> read = read_list(back);
        if (read.size() != made.rows.size()) {
            throw std::logic_error("the list read back has another number of lines");
        }
        for (std::size_t k = 0; k < read.size(); ++k) {
            const list_row &a = read[k], &b = made.rows[k];
            if (a.n != b.n || a.role != b.role || a.tree != b.tree || a.sha256 != b.sha256) {
                throw std::logic_error("line " + std::to_string(k + 1) +
                                       " of the list reads back differently");
            }
        }
        if (made.rows.empty()) {
            throw std::logic_error("no planner has a plan at any length asked");
        }
        // list_of_record has checked an eval list, with the accuracy file's dropped lines.
        if (const std::string why = q.eval ? "" : check_list(table, q.slot, mode::rehearsal, read);
            !why.empty()) {
            throw std::logic_error("fcp_slot's check refuses the list made: " + why);
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "fcp_slotlist: %s; nothing written\n", e.what());
        return 1;
    }

    if (const int exit = write_new(out, text); exit != 0) {
        return exit;
    }
    std::printf("fcp_slotlist: %s, %zu lengths, %zu lines, %zu notes -> %s\n",
                name_of(q.slot).c_str(), q.lengths.size(), made.rows.size(), made.notes.size(),
                out.c_str());
    for (const std::string &n : made.notes) {
        std::printf("  note: %s\n", n.c_str());
    }
    return 0;
}
