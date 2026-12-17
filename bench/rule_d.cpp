// Rule (d)'s check: see rule_d.hpp.
#include "rule_d.hpp"

#include <csignal>
#include <cstdlib>
#include <ctime>
#include <new>

namespace fcp::bench::rule_d {

// ---- JSON --------------------------------------------------------------------------------------

const json *json::get(const std::string &key) const
{
    if (k != kind::object) {
        return nullptr;
    }
    for (const auto &[name, value] : members) {
        if (name == key) {
            return &value;
        }
    }
    return nullptr;
}

namespace {

constexpr int kMaxDepth = 64;

struct json_reader {
    const std::string &t;
    std::size_t i = 0;
    std::string why;

    void space()
    {
        while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) {
            ++i;
        }
    }
    bool fail(const std::string &w)
    {
        if (why.empty()) {
            why = w + " at byte " + std::to_string(i);
        }
        return false;
    }
    bool word(const char *w)
    {
        const std::string s(w);
        if (t.compare(i, s.size(), s) != 0) {
            return fail("an unknown word");
        }
        i += s.size();
        return true;
    }
    static void utf8(std::string &out, unsigned cp)
    {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned &v)
    {
        if (i + 4 > t.size()) {
            return fail("a short \\u escape");
        }
        v = 0;
        for (int j = 0; j < 4; ++j) {
            const char c = t[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') {
                v |= static_cast<unsigned>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                v |= static_cast<unsigned>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                v |= static_cast<unsigned>(c - 'A' + 10);
            } else {
                return fail("a bad \\u escape");
            }
        }
        return true;
    }
    bool string(std::string &out)
    {
        ++i; // the opening quote
        while (i < t.size()) {
            const char c = t[i++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return fail("a control character in a string");
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= t.size()) {
                break;
            }
            const char e = t[i++];
            switch (e) {
            case '"':
            case '\\':
            case '/':
                out += e;
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(cp)) {
                    return false;
                }
                if (cp >= 0xD800 && cp < 0xDC00 && t.compare(i, 2, "\\u") == 0) {
                    i += 2;
                    unsigned lo = 0;
                    if (!hex4(lo)) {
                        return false;
                    }
                    if (lo >= 0xDC00 && lo < 0xE000) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        utf8(out, 0xFFFD);
                        cp = lo >= 0xD800 && lo < 0xE000 ? 0xFFFD : lo;
                    }
                } else if (cp >= 0xD800 && cp < 0xE000) {
                    cp = 0xFFFD;
                }
                utf8(out, cp);
                break;
            }
            default:
                return fail("a bad escape");
            }
        }
        return fail("an unterminated string");
    }
    bool number(double &out)
    {
        const std::size_t from = i;
        if (i < t.size() && t[i] == '-') {
            ++i;
        }
        const auto digits = [&] {
            const std::size_t d = i;
            while (i < t.size() && t[i] >= '0' && t[i] <= '9') {
                ++i;
            }
            return i > d;
        };
        if (!digits()) {
            return fail("a bad number");
        }
        if (i < t.size() && t[i] == '.') {
            ++i;
            if (!digits()) {
                return fail("a bad number");
            }
        }
        if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
            ++i;
            if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
                ++i;
            }
            if (!digits()) {
                return fail("a bad number");
            }
        }
        out = std::strtod(t.substr(from, i - from).c_str(), nullptr);
        return true;
    }
    bool value(json &v, int depth)
    {
        if (depth > kMaxDepth) {
            return fail("nesting deeper than " + std::to_string(kMaxDepth));
        }
        space();
        if (i >= t.size()) {
            return fail("the end of the text");
        }
        const char c = t[i];
        if (c == '{') {
            v.k = json::kind::object;
            ++i;
            space();
            if (i < t.size() && t[i] == '}') {
                ++i;
                return true;
            }
            while (true) {
                space();
                if (i >= t.size() || t[i] != '"') {
                    return fail("an object's key that is not a string");
                }
                std::string key;
                if (!string(key)) {
                    return false;
                }
                space();
                if (i >= t.size() || t[i] != ':') {
                    return fail("a missing ':'");
                }
                ++i;
                json member;
                if (!value(member, depth + 1)) {
                    return false;
                }
                v.members.emplace_back(std::move(key), std::move(member));
                space();
                if (i < t.size() && t[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < t.size() && t[i] == '}') {
                    ++i;
                    return true;
                }
                return fail("a missing ',' or '}'");
            }
        }
        if (c == '[') {
            v.k = json::kind::array;
            ++i;
            space();
            if (i < t.size() && t[i] == ']') {
                ++i;
                return true;
            }
            while (true) {
                json item;
                if (!value(item, depth + 1)) {
                    return false;
                }
                v.items.push_back(std::move(item));
                space();
                if (i < t.size() && t[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < t.size() && t[i] == ']') {
                    ++i;
                    return true;
                }
                return fail("a missing ',' or ']'");
            }
        }
        if (c == '"') {
            v.k = json::kind::string;
            return string(v.str);
        }
        if (c == 't' || c == 'f') {
            v.k = json::kind::boolean;
            v.b = c == 't';
            return word(v.b ? "true" : "false");
        }
        if (c == 'n') {
            v.k = json::kind::null;
            return word("null");
        }
        v.k = json::kind::number;
        return number(v.num);
    }
};

std::string str_of(const json *v)
{
    return v != nullptr && v->k == json::kind::string ? v->str : "";
}

// A whole number that fits a pid; 0 otherwise.
long long_of(const json *v)
{
    if (v == nullptr || v->k != json::kind::number || !(v->num >= -2147483648.0) ||
        !(v->num <= 2147483647.0)) {
        return 0;
    }
    return static_cast<long>(v->num);
}

// An .ips report: its JSON header line, then its JSON body.
bool split_report(const std::string &text, json &head, json &body)
{
    const std::size_t nl = text.find('\n');
    if (nl == std::string::npos) {
        return false;
    }
    std::string why;
    return parse_json(text.substr(0, nl), head, why) && parse_json(text.substr(nl + 1), body, why);
}

} // namespace

bool parse_json(const std::string &text, json &out, std::string &why)
{
    json_reader r{text, 0, {}};
    out = json{};
    try {
        if (!r.value(out, 0)) {
            why = r.why;
            return false;
        }
    } catch (const std::bad_alloc &) {
        out = json{};
        why = "out of memory";
        return false;
    }
    r.space();
    if (r.i != text.size()) {
        why = "text after the value at byte " + std::to_string(r.i);
        return false;
    }
    return true;
}

// ---- Reports -----------------------------------------------------------------------------------

bool parse_crash_report(const std::string &text, crash_report &out)
{
    json head, body;
    if (!split_report(text, head, body) || body.k != json::kind::object) {
        return false;
    }
    out.proc = clean(str_of(body.get("procName")));
    out.pid = long_of(body.get("pid"));
    if (out.proc.empty() || out.pid <= 0) {
        return false;
    }
    if (const json *e = body.get("exception")) {
        out.signal = clean(str_of(e->get("signal")));
        out.exception = clean(str_of(e->get("type")));
    }
    if (const json *term = body.get("termination")) {
        out.by_proc = clean(str_of(term->get("byProc")));
        out.by_pid = long_of(term->get("byPid"));
    }
    return true;
}

bool jetsam_reason(const std::string &text, long pid, std::string &name, std::string &reason)
{
    json head, body;
    if (pid <= 0 || !split_report(text, head, body)) {
        return false;
    }
    const json *procs = body.get("processes");
    if (procs == nullptr || procs->k != json::kind::array) {
        return false;
    }
    for (const json &p : procs->items) {
        if (long_of(p.get("pid")) == pid) {
            reason = clean(str_of(p.get("reason")));
            name = clean(str_of(p.get("name")));
            return !reason.empty();
        }
    }
    return false;
}

bool memory_kill_line(const std::string &log_text, long pid, const std::string &name,
                      std::string &reason)
{
    const std::string key = "pid " + std::to_string(pid) + " [" + name + "]";
    std::size_t begin = 0;
    while (begin < log_text.size()) {
        std::size_t end = log_text.find('\n', begin);
        if (end == std::string::npos) {
            end = log_text.size();
        }
        const std::string line = log_text.substr(begin, end - begin);
        begin = end + 1;
        const std::size_t at = line.find(key);
        if (pid <= 0 || at == std::string::npos || line.find("memorystatus") == std::string::npos ||
            line.find("kill") == std::string::npos) {
            continue;
        }
        const std::size_t open = line.find('(', at + key.size());
        if (open == std::string::npos) {
            continue;
        }
        const std::size_t stop = line.find_first_of(" )", open + 1);
        reason = clean(
            line.substr(open + 1, (stop == std::string::npos ? line.size() : stop) - open - 1));
        return !reason.empty();
    }
    return false;
}

std::string clean(const std::string &s)
{
    std::string out = s;
    for (char &c : out) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) {
            c = '?';
        }
    }
    return out;
}

// ---- Times -------------------------------------------------------------------------------------

namespace {

bool digits_at(const std::string &s, std::size_t at, std::size_t n, int &v)
{
    if (at + n > s.size()) {
        return false;
    }
    v = 0;
    for (std::size_t j = at; j < at + n; ++j) {
        if (s[j] < '0' || s[j] > '9') {
            return false;
        }
        v = v * 10 + (s[j] - '0');
    }
    return true;
}

// "YYYY-MM-DD?HH:MM:SS" at the start of s, as UTC seconds since 1970.
bool utc_fields(const std::string &s, char sep, long long &t)
{
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (s.size() < 19 || s[4] != '-' || s[7] != '-' || s[10] != sep || s[13] != ':' ||
        s[16] != ':' || !digits_at(s, 0, 4, y) || !digits_at(s, 5, 2, mo) ||
        !digits_at(s, 8, 2, d) || !digits_at(s, 11, 2, h) || !digits_at(s, 14, 2, mi) ||
        !digits_at(s, 17, 2, se) || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 ||
        se > 60) {
        return false;
    }
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = se;
    t = static_cast<long long>(timegm(&tm));
    return true;
}

} // namespace

bool parse_utc(const std::string &s, long long &t)
{
    return s.size() == 20 && s[19] == 'Z' && utc_fields(s, 'T', t);
}

std::string utc_of(long long t)
{
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    gmtime_r(&tt, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

bool install_log_time(const std::string &line, long long &t)
{
    long long local = 0;
    if (!utc_fields(line, ' ', local) || line.size() < 22) {
        return false;
    }
    const char sign = line[19];
    int hh = 0, mm = 0;
    if ((sign != '+' && sign != '-') || !digits_at(line, 20, 2, hh)) {
        return false;
    }
    if (line.size() >= 24 && digits_at(line, 22, 2, mm)) {
        // +HHMM
    } else if (line.size() >= 25 && line[22] == ':' && digits_at(line, 23, 2, mm)) {
        // +HH:MM
    } else {
        mm = 0;
    }
    const long long off = (hh * 3600LL + mm * 60LL) * (sign == '+' ? 1 : -1);
    t = local - off;
    return true;
}

bool report_time(const std::string &text, long long &t)
{
    const std::size_t nl = text.find('\n');
    json head;
    std::string why;
    if (!parse_json(text.substr(0, nl == std::string::npos ? text.size() : nl), head, why)) {
        return false;
    }
    std::string ts = str_of(head.get("timestamp")); // "2026-12-17 20:05:11.00 +1100"
    const std::size_t dot = ts.find('.');
    const std::size_t space = ts.rfind(' ');
    if (dot != std::string::npos && space != std::string::npos && dot < space) {
        ts.erase(dot, space - dot); // the fraction
    }
    if (ts.size() == 25 && ts[19] == ' ') {
        ts.erase(19, 1); // "YYYY-MM-DD HH:MM:SS+HHMM", as install.log's
    }
    return install_log_time(ts, t);
}

bool update_between(const std::string &install_log, long long from, long long to)
{
    const std::string prev = "Previous System Version : ", cur = ", Current System Version : ";
    std::size_t at = 0;
    while ((at = install_log.find(prev, at)) != std::string::npos) {
        const std::size_t line_start = install_log.rfind('\n', at);
        const std::size_t begin = line_start == std::string::npos ? 0 : line_start + 1;
        const std::size_t line_end = install_log.find('\n', at);
        const std::string line = install_log.substr(
            begin, (line_end == std::string::npos ? install_log.size() : line_end) - begin);
        at += prev.size();
        long long t = 0;
        if (!install_log_time(line, t) || t < from || t > to) {
            continue;
        }
        const std::size_t p = line.find(prev), c = line.find(cur);
        if (c == std::string::npos || c < p) {
            continue;
        }
        const std::string before = line.substr(p + prev.size(), c - p - prev.size());
        const std::string after = line.substr(c + cur.size());
        if (before != after) {
            return true;
        }
    }
    return false;
}

// ---- Verdicts ----------------------------------------------------------------------------------

std::string name_of(verdict_kind v)
{
    switch (v) {
    case verdict_kind::d:
        return "d";
    case verdict_kind::stopped:
        return "stopped";
    case verdict_kind::unresolved:
        break;
    }
    return "unresolved";
}

bool parse_verdict(const std::string &s, verdict_kind &v)
{
    for (const verdict_kind k :
         {verdict_kind::d, verdict_kind::stopped, verdict_kind::unresolved}) {
        if (s == name_of(k)) {
            v = k;
            return true;
        }
    }
    return false;
}

bool is_crash_signal(int sig)
{
    switch (sig) {
    case SIGQUIT:
    case SIGILL:
    case SIGTRAP:
    case SIGABRT:
    case SIGEMT:
    case SIGFPE:
    case SIGBUS:
    case SIGSEGV:
    case SIGSYS:
        return true;
    default:
        return false;
    }
}

namespace {

std::string sig_name(int sig)
{
    const char *n = sig > 0 && sig < NSIG ? sys_signame[sig] : nullptr;
    std::string s = n != nullptr ? n : "?";
    for (char &c : s) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return "signal " + std::to_string(sig) + " (SIG" + s + ")";
}

// A crash report's own word on who ended the process: its own fault (d), or another's signal.
verdict judge_crash(const crash_report &r, const std::string &who)
{
    const std::string what = r.signal.empty() ? r.exception : r.signal;
    if (r.signal == "SIGINT" || r.signal == "SIGQUIT") {
        return {verdict_kind::stopped, who + " ended on " + r.signal + " (its crash report " +
                                           r.file +
                                           "), which the system never sends: a person "
                                           "or another process"};
    }
    if (r.by_pid == r.pid || r.by_proc == "exc handler") {
        return {verdict_kind::d, who + " crashed (" + what + "): its crash report " + r.file +
                                     " names itself as the sender (the harness's error)"};
    }
    if (r.by_pid > 0) {
        return {verdict_kind::stopped, who + "'s crash report " + r.file + " names " +
                                           (r.by_proc.empty() ? "another process" : r.by_proc) +
                                           " (pid " + std::to_string(r.by_pid) +
                                           ") as the sender of " + what};
    }
    return {verdict_kind::unresolved,
            who + "'s crash report " + r.file + " names no sender of " + what};
}

std::string unread_text(const std::vector<std::string> &unread)
{
    std::string s;
    for (const std::string &u : unread) {
        s += (s.empty() ? "" : ", ") + u;
    }
    return s;
}

} // namespace

verdict judge_signal(const after_signal &e)
{
    for (const crash_report &r : e.crashes) {
        if (r.pid == e.pid) {
            return judge_crash(r, "fcp_slot");
        }
    }
    if (!e.jetsam_file.empty()) {
        return {verdict_kind::d, "a memory kill (" + e.jetsam_reason + "): " + e.jetsam_file +
                                     " names fcp_slot's pid"};
    }
    if (!e.log_kill.empty()) {
        return {verdict_kind::d, "a memory kill (" + e.log_kill +
                                     "): the kernel's memorystatus line in the system log names "
                                     "fcp_slot's pid"};
    }
    if (e.signal == SIGINT || e.signal == SIGQUIT) {
        return {verdict_kind::stopped, "fcp_slot ended on " + sig_name(e.signal) +
                                           ", which the system never sends: a person or another "
                                           "process"};
    }
    if (is_crash_signal(e.signal)) {
        return {verdict_kind::unresolved, "fcp_slot ended on " + sig_name(e.signal) +
                                              ", and no crash report of its pid "
                                              "was found"};
    }
    if (!e.unread.empty()) {
        return {verdict_kind::unresolved,
                "fcp_slot ended on " + sig_name(e.signal) +
                    ", and these could not be read: " + unread_text(e.unread)};
    }
    return {verdict_kind::stopped,
            "fcp_slot ended on " + sig_name(e.signal) +
                ", with no crash report and no memory kill of its pid: the system's reports and "
                "log do not show that the system stopped it, so a person or another process did"};
}

verdict judge_loss(const after_loss &e)
{
    for (const crash_report &r : e.crashes) {
        if (r.proc == "fcp_slot" && r.pid == e.slot_pid && e.slot_pid > 0) {
            if (r.by_pid == e.launcher_pid && e.launcher_pid > 0 && r.signal == "SIGABRT") {
                return {verdict_kind::d, "the launcher's watchdog sent fcp_slot SIGABRT (its "
                                         "crash report " +
                                             r.file + ")"};
            }
            return judge_crash(r, "fcp_slot");
        }
        if (r.proc == "fcp_launch" && r.pid == e.launcher_pid && e.launcher_pid > 0) {
            return judge_crash(r, "fcp_launch");
        }
    }
    if (!e.jetsam_file.empty()) {
        return {verdict_kind::d, "a memory kill (" + e.jetsam_reason + "): " + e.jetsam_file +
                                     " names " + e.jetsam_name};
    }
    const std::string written = "the attempt's files were last written at " + utc_of(e.last_write);
    if (e.first_boot > 0) {
        for (const panic_report &p : e.panics) {
            if (p.time == 0) {
                return {verdict_kind::unresolved,
                        "a panic report whose time cannot be read: " + p.name};
            }
            if (p.time < e.start || p.time > e.first_boot) {
                continue;
            }
            if (e.last_write >= p.time - e.slack) {
                return {verdict_kind::d, "a kernel panic at " + utc_of(p.time) + ": " + p.name};
            }
            return {verdict_kind::unresolved, "a kernel panic at " + utc_of(p.time) + ", but " +
                                                  written + ", more than " +
                                                  std::to_string(e.slack) + " s before it"};
        }
        if (e.orderly > 0) {
            const std::string shut = "the Mac shut down in order at " + utc_of(e.orderly) +
                                     " and booted at " + utc_of(e.first_boot);
            if (e.last_write < e.orderly - e.slack) {
                return {verdict_kind::unresolved, shut + ", but " + written + ", more than " +
                                                      std::to_string(e.slack) + " s before it"};
            }
            if (e.update) {
                return {verdict_kind::d, shut + ", and install.log shows a new system version "
                                                "after the boot: a restart for an update"};
            }
            return {verdict_kind::stopped,
                    shut + ", and install.log shows no update: a person or another process"};
        }
        return {verdict_kind::unresolved,
                "the Mac stopped with no shutdown record before its boot at " +
                    utc_of(e.first_boot) +
                    ": a power, battery or thermal stop, or the power button held down, which "
                    "the check cannot tell apart (the kernel's shutdown reason: " +
                    (e.shutdown_reason.empty() ? std::string("not known for that boot")
                                               : e.shutdown_reason) +
                    ")"};
    }
    if (!e.unread.empty()) {
        return {verdict_kind::unresolved,
                "the Mac did not restart, and these could not be read: " + unread_text(e.unread)};
    }
    return {verdict_kind::stopped,
            "the Mac did not restart, and no crash report or memory-kill report names "
            "fcp_launch or fcp_slot: a person or another process stopped the launcher"};
}

namespace {

void add_crashes(aa::key_values &kv, const std::vector<crash_report> &crashes)
{
    for (const crash_report &r : crashes) {
        kv.emplace_back("crash_report", r.file + " " + r.proc + " pid " + std::to_string(r.pid) +
                                            ", " + (r.signal.empty() ? r.exception : r.signal) +
                                            ", sent by " + (r.by_proc.empty() ? "?" : r.by_proc) +
                                            " pid " + std::to_string(r.by_pid));
    }
}

} // namespace

namespace {

void add_unread(aa::key_values &kv, const std::vector<std::string> &unread)
{
    for (const std::string &u : unread) {
        kv.emplace_back("unread", u);
    }
}

} // namespace

aa::key_values lines_of(const after_signal &e, const verdict &v)
{
    aa::key_values kv{{"check", "signal"},
                      {"verdict", name_of(v.what)},
                      {"why", clean(v.why)},
                      {"signal", std::to_string(e.signal)},
                      {"pid", std::to_string(e.pid)}};
    add_crashes(kv, e.crashes);
    kv.emplace_back("jetsam_report", e.jetsam_file.empty() ? "none" : e.jetsam_file);
    if (!e.jetsam_file.empty()) {
        kv.emplace_back("jetsam_reason", e.jetsam_reason);
    }
    kv.emplace_back("log_memory_kill", e.log_kill.empty() ? "none" : e.log_kill);
    add_unread(kv, e.unread);
    return kv;
}

aa::key_values lines_of(const after_loss &e, const verdict &v)
{
    aa::key_values kv{
        {"check", "launcher lost"},
        {"verdict", name_of(v.what)},
        {"why", clean(v.why)},
        {"attempt_started_utc", utc_of(e.start)},
        {"files_last_written_utc", e.last_write > 0 ? utc_of(e.last_write) : "NA"},
        {"slack_s", std::to_string(e.slack)},
        {"slot_pid", std::to_string(e.slot_pid)},
        {"launcher_pid", std::to_string(e.launcher_pid)},
        {"boots_since_start", std::to_string(e.boots)},
        {"first_boot_utc", e.first_boot > 0 ? utc_of(e.first_boot) : "none"},
        {"orderly_shutdown_utc", e.orderly > 0 ? utc_of(e.orderly) : "none"},
        {"kernel_shutdown_reason", e.shutdown_reason.empty() ? "NA" : clean(e.shutdown_reason)}};
    for (const panic_report &p : e.panics) {
        kv.emplace_back("panic_report", p.name + " at " + (p.time > 0 ? utc_of(p.time) : "NA"));
    }
    kv.emplace_back("update_in_install_log", e.update ? "1" : "0");
    add_crashes(kv, e.crashes);
    kv.emplace_back("jetsam_report", e.jetsam_file.empty() ? "none" : e.jetsam_file);
    if (!e.jetsam_file.empty()) {
        kv.emplace_back("jetsam_reason", e.jetsam_name + " " + e.jetsam_reason);
    }
    add_unread(kv, e.unread);
    return kv;
}

} // namespace fcp::bench::rule_d
