#include "launch_git.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace fcp::bench::launch {

namespace {

// The launcher's environment with env's keys set (replaced when present).
std::vector<std::string> environment_with(const env_list &env)
{
    std::vector<std::string> out;
    for (char **e = environ; e != nullptr && *e != nullptr; ++e) {
        const std::string kv(*e);
        const std::string key = kv.substr(0, kv.find('='));
        const bool replaced =
            std::any_of(env.begin(), env.end(), [&](const auto &p) { return p.first == key; });
        if (!replaced) {
            out.push_back(kv);
        }
    }
    for (const auto &[k, v] : env) {
        out.push_back(k + "=" + v);
    }
    return out;
}

std::vector<char *> c_strings(std::vector<std::string> &v)
{
    std::vector<char *> out;
    out.reserve(v.size() + 1);
    for (std::string &s : v) {
        out.push_back(s.data());
    }
    out.push_back(nullptr);
    return out;
}

std::string trimmed(std::string s)
{
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
        s.pop_back();
    }
    return s;
}

// Restores a signal's disposition when it goes out of scope.
struct ignore_signal {
    int sig;
    struct sigaction old{};
    explicit ignore_signal(int s) : sig(s)
    {
        struct sigaction ign{};
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        sigaction(sig, &ign, &old);
    }
    ~ignore_signal()
    {
        sigaction(sig, &old, nullptr);
    }
    ignore_signal(const ignore_signal &) = delete;
    ignore_signal &operator=(const ignore_signal &) = delete;
};

// A child gets the default disposition of SIGPIPE, which the launcher ignores. fcp_slot also gets
// SIGINT's, so that Ctrl-C stops it; git keeps the launcher's, ignored while an attempt runs, so
// that the attempt's files are still pushed.
struct spawn_attr {
    posix_spawnattr_t a{};
    explicit spawn_attr(bool interrupts)
    {
        posix_spawnattr_init(&a);
        sigset_t def;
        sigemptyset(&def);
        if (interrupts) {
            sigaddset(&def, SIGINT);
        }
        sigaddset(&def, SIGPIPE);
        posix_spawnattr_setsigdefault(&a, &def);
        posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSIGDEF);
    }
    ~spawn_attr()
    {
        posix_spawnattr_destroy(&a);
    }
    spawn_attr(const spawn_attr &) = delete;
    spawn_attr &operator=(const spawn_attr &) = delete;
};

// The child's exit code, or the signal that ended it; exit -1 when it cannot be had.
void wait_for(pid_t pid, int &exit, int &sig)
{
    int status = 0;
    pid_t got = 0;
    while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
    }
    if (got != pid) {
        exit = -1;
        sig = 0;
        return;
    }
    exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    sig = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

// A pipe whose ends no child inherits but as its 0, 1 or 2 (dup2 clears FD_CLOEXEC there), so
// git, run during the handshake, holds none of fcp_slot's pipes.
bool make_pipe(int fds[2])
{
    if (pipe(fds) != 0) {
        return false;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
}

// The lines of a buffer, the last partial one kept.
template <class F> void each_line(std::string &pending, F &&f)
{
    std::size_t nl;
    while ((nl = pending.find('\n')) != std::string::npos) {
        const std::string l = pending.substr(0, nl);
        pending.erase(0, nl + 1);
        f(l);
    }
}

bool is_hex(const std::string &s, std::size_t n)
{
    return s.size() == n && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

} // namespace

proc_result run_process(const std::vector<std::string> &argv, const env_list &env,
                        const std::string &cwd)
{
    proc_result r;
    int out[2], err[2];
    if (!make_pipe(out)) {
        return r;
    }
    if (!make_pipe(err)) {
        close(out[0]);
        close(out[1]);
        return r;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
    // In cwd through the shell: posix_spawn's chdir action differs between SDKs.
    std::vector<std::string> args = argv;
    if (!cwd.empty()) {
        args.insert(args.begin(), {"/bin/sh", "-c", "cd \"$0\" && exec \"$@\"", cwd});
    }
    std::vector<std::string> envs = environment_with(env);
    std::vector<char *> cargs = c_strings(args), cenv = c_strings(envs);
    const spawn_attr attr{false};
    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, cargs[0], &fa, &attr.a, cargs.data(), cenv.data());
    posix_spawn_file_actions_destroy(&fa);
    close(out[1]);
    close(err[1]);
    if (rc != 0) {
        close(out[0]);
        close(err[0]);
        r.err = std::string("cannot run ") + argv[0] + ": " + std::strerror(rc);
        return r;
    }
    r.spawned = true;
    pollfd fds[2] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    std::string *bufs[2] = {&r.out, &r.err};
    int open_fds = 2;
    char buf[65536];
    while (open_fds > 0) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            const ssize_t got = read(fds[i].fd, buf, sizeof buf);
            if (got > 0) {
                bufs[i]->append(buf, static_cast<std::size_t>(got));
            } else if (got == 0 || errno != EINTR) {
                close(fds[i].fd);
                fds[i].fd = -1;
                --open_fds;
            }
        }
    }
    for (pollfd &f : fds) {
        if (f.fd >= 0) {
            close(f.fd);
        }
    }
    wait_for(pid, r.exit, r.signal);
    return r;
}

namespace {

std::uint64_t uptime_ns()
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

// A poll timeout for s seconds: at least 1 ms, at most a minute.
int poll_ms(double s)
{
    return static_cast<int>(std::clamp(std::ceil(s * 1000), 1.0, 60000.0));
}

// The child's end, if it has ended (or cannot be waited for); with block, waits for it.
bool reap(pid_t pid, bool block, int &exit, int &sig)
{
    int status = 0;
    pid_t got = 0;
    while ((got = waitpid(pid, &status, block ? 0 : WNOHANG)) < 0 && errno == EINTR) {
    }
    if (got == 0) {
        return false;
    }
    if (got != pid) {
        exit = -1;
        sig = 0;
        return true;
    }
    exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    sig = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    return true;
}

// The watchdog's clock: the last heartbeat (or the start, or the handshake's reply), the longest
// wait so far, and its stop: SIGABRT, then SIGKILL grace_s later. Uptime does not count sleep.
struct watchdog {
    double limit_s = 0; // 0: none
    double grace_s = kWatchdogGraceS;
    pid_t pid = 0;
    std::uint64_t last = uptime_ns(), fired_at = 0;
    double largest = 0;
    bool fired = false, killed = false;

    void beat()
    {
        const std::uint64_t now = uptime_ns();
        largest = std::max(largest, static_cast<double>(now - last) / 1e9);
        last = now;
    }
    void restart()
    {
        last = uptime_ns();
    }
    // Stops the child when its time is up; returns poll's timeout until the next check.
    int check()
    {
        if (limit_s <= 0 || killed) {
            return -1;
        }
        const std::uint64_t now = uptime_ns();
        if (!fired) {
            const double since = static_cast<double>(now - last) / 1e9;
            if (since < limit_s) {
                return poll_ms(limit_s - since);
            }
            largest = std::max(largest, since);
            fired = true;
            fired_at = now;
            kill(pid, SIGABRT);
        }
        const double since = static_cast<double>(now - fired_at) / 1e9;
        if (since < grace_s) {
            return poll_ms(grace_s - since);
        }
        kill(pid, SIGKILL);
        killed = true;
        return -1;
    }
    // At the child's end, the wait since the last heartbeat counts too.
    void end()
    {
        if (limit_s > 0 && !fired) {
            beat();
        }
    }
};

} // namespace

child_end run_child(const std::vector<std::string> &argv,
                    const std::function<void(const std::string &)> &line,
                    const std::function<std::string()> &ready, double watchdog_s)
{
    return run_child_with(argv, line, ready, watchdog_s, kWatchdogGraceS);
}

child_end run_child_with(const std::vector<std::string> &argv,
                         const std::function<void(const std::string &)> &line,
                         const std::function<std::string()> &ready, double watchdog_s,
                         double grace_s)
{
    child_end c;
    c.exit = 127;
    const bool watch = watchdog_s > 0;
    int in[2], out[2], err[2], hb[2] = {-1, -1};
    std::vector<int> made;
    const auto close_all = [&] {
        for (const int fd : made) {
            close(fd);
        }
    };
    for (int *p : {in, out, err}) {
        if (!make_pipe(p)) {
            close_all();
            return c;
        }
        made.insert(made.end(), {p[0], p[1]});
    }
    if (watch) {
        if (!make_pipe(hb)) {
            close_all();
            return c;
        }
        made.insert(made.end(), {hb[0], hb[1]});
        // The child's writes never block: a full pipe drops a heartbeat instead.
        fcntl(hb[1], F_SETFL, fcntl(hb[1], F_GETFL) | O_NONBLOCK);
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
    int hb_child = -1;
    if (watch) {
        // dup2 onto itself would leave close-on-exec set: give the heartbeat another number first.
        hb_child = hb[1] == kHeartbeatFd ? fcntl(hb[1], F_DUPFD_CLOEXEC, kHeartbeatFd + 1) : hb[1];
        if (hb_child < 0) {
            posix_spawn_file_actions_destroy(&fa);
            close_all();
            return c;
        }
        posix_spawn_file_actions_adddup2(&fa, hb_child, kHeartbeatFd);
    }
    std::vector<std::string> args = argv;
    std::vector<std::string> envs = environment_with({});
    std::vector<char *> cargs = c_strings(args), cenv = c_strings(envs);
    const spawn_attr attr{true};
    const ignore_signal no_int(SIGINT);
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, cargs[0], &fa, &attr.a, cargs.data(), cenv.data());
    posix_spawn_file_actions_destroy(&fa);
    close(in[0]);
    close(out[1]);
    close(err[1]);
    if (watch) {
        close(hb[1]);
        if (hb_child != hb[1]) {
            close(hb_child);
        }
    }
    if (rc != 0) {
        close(in[1]);
        close(out[0]);
        close(err[0]);
        if (watch) {
            close(hb[0]);
        }
        line(std::string("fcp_launch: cannot run ") + argv[0] + ": " + std::strerror(rc));
        return c;
    }
    c.pid = static_cast<long>(pid);
    watchdog w;
    w.limit_s = watchdog_s;
    w.grace_s = grace_s;
    w.pid = pid;
    int to_child = in[1];
    // stdout carries the handshake; stderr's lines (its errors) are kept as stdout's are; the
    // third pipe, the heartbeats.
    pollfd fds[3] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}, {watch ? hb[0] : -1, POLLIN, 0}};
    std::string pending[2];
    int open_fds = 2; // the loop ends when stdout and stderr have closed
    char buf[4096];
    auto on_line = [&](int i, const std::string &l) {
        if (i == 0 && l == slot::kStartReadyLine && to_child >= 0) {
            c.ready = true;
            const std::string reply = ready() + "\n";
            // The push's time is the launcher's, not fcp_slot's.
            w.restart();
            // A child gone already leaves EPIPE here (SIGPIPE is ignored); its exit tells why.
            [[maybe_unused]] const ssize_t put = write(to_child, reply.data(), reply.size());
            close(to_child);
            to_child = -1;
        } else {
            line(l);
        }
    };
    while (open_fds > 0) {
        if (poll(fds, 3, w.check()) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (fds[2].fd >= 0 && (fds[2].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            const ssize_t got = read(fds[2].fd, buf, sizeof buf);
            if (got > 0) {
                w.beat();
                c.beats += static_cast<std::uint64_t>(got);
            } else if (got == 0 || errno != EINTR) {
                close(fds[2].fd);
                fds[2].fd = -1;
            }
        }
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            const ssize_t got = read(fds[i].fd, buf, sizeof buf);
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got > 0) {
                pending[i].append(buf, static_cast<std::size_t>(got));
                each_line(pending[i], [&](const std::string &l) { on_line(i, l); });
                continue;
            }
            close(fds[i].fd);
            fds[i].fd = -1;
            --open_fds;
            if (!pending[i].empty()) {
                on_line(i, pending[i]);
                pending[i].clear();
            }
        }
    }
    w.end();
    for (pollfd &f : fds) {
        if (f.fd >= 0) {
            close(f.fd);
        }
    }
    if (to_child >= 0) {
        close(to_child);
    }
    // A child that closed its output and did not end is still the watchdog's.
    while (!reap(pid, !watch || w.killed, c.exit, c.signal)) {
        const int t = w.check();
        const timespec pause{0, static_cast<long>(std::min(t < 0 ? 100 : t, 100)) * 1000000L};
        nanosleep(&pause, nullptr);
    }
    c.watchdog_fired = w.fired;
    c.largest_gap_s = watch ? w.largest : -1;
    return c;
}

// ---- git --------------------------------------------------------------------------------------

proc_result git_store::git(const std::vector<std::string> &args, const env_list &extra) const
{
    std::vector<std::string> argv{"git", "-C", repo};
    argv.insert(argv.end(), args.begin(), args.end());
    env_list e = env;
    e.emplace_back("GIT_TERMINAL_PROMPT", "0");
    e.emplace_back("GIT_OPTIONAL_LOCKS", "0"); // git status leaves the checkout's index alone
    e.insert(e.end(), extra.begin(), extra.end());
    return run_process(argv, e, "");
}

bool git_store::checkout(std::string &commit, std::string &why)
{
    const proc_result top = git({"rev-parse", "--show-toplevel"});
    if (top.exit != 0) {
        why = repo + " is not a git checkout";
        return false;
    }
    repo = trimmed(top.out);
    const proc_result status = git({"status", "--porcelain", "--untracked-files=no"});
    if (status.exit != 0) {
        why = "git status failed: " + trimmed(status.err);
        return false;
    }
    if (!trimmed(status.out).empty()) {
        why = "the checkout's tracked files have changes; a record names the commit it ran from, "
              "so commit or set them aside first";
        return false;
    }
    const proc_result h = git({"rev-parse", "--verify", "HEAD^{commit}"});
    head = trimmed(h.out);
    if (h.exit != 0 || !is_hex(head, 40)) {
        why = "the checkout has no commit";
        return false;
    }
    // The identity git commit-tree takes, as git resolves it (GIT_AUTHOR_*, author.*, user.*).
    const std::string noreply = "@users.noreply.github.com";
    for (const char *var : {"GIT_AUTHOR_IDENT", "GIT_COMMITTER_IDENT"}) {
        const proc_result v = git({"var", var});
        const std::string ident = trimmed(v.out);
        const std::size_t lt = ident.find('<'), gt = ident.find('>', lt);
        const std::string name = lt == std::string::npos ? "" : trimmed(ident.substr(0, lt));
        const std::string email = lt == std::string::npos || gt == std::string::npos
                                      ? ""
                                      : ident.substr(lt + 1, gt - lt - 1);
        if (v.exit != 0 || name.empty() || email.size() <= noreply.size() ||
            email.compare(email.size() - noreply.size(), noreply.size(), noreply) != 0) {
            why = "the records are public: the commits' author and committer must be a name with "
                  "the GitHub noreply address (git config --local user.email ...)";
            return false;
        }
    }
    if (git({"remote", "get-url", remote}).exit != 0) {
        why = "the checkout has no remote named " + remote;
        return false;
    }
    // A new record branch starts from this commit, so its push would publish whatever of its
    // history the remote does not hold.
    const proc_result ahead = git({"rev-list", "-n", "1", "HEAD", "--not", "--remotes=" + remote});
    if (ahead.exit != 0 || !trimmed(ahead.out).empty()) {
        why = "the checkout's commit is not on " + remote +
              " (as last fetched): a record branch would publish it, so push it first";
        return false;
    }
    if (provenance.empty()) {
        provenance = repo + "/tools/check_provenance.sh";
    }
    struct stat st{};
    if (stat(provenance.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        why = "no provenance check at " + provenance;
        return false;
    }
    commit = head;
    return true;
}

bool git_store::records(std::vector<record_dir> &out, std::string &why) const
{
    const std::string local = "refs/fcp/" + remote + "/" + prefix + "/";
    const proc_result f = git({"fetch", "--quiet", "--no-tags", "--prune", remote,
                               "+refs/heads/" + prefix + "/*:" + local + "*"});
    if (f.exit != 0) {
        why = "git fetch " + remote + " failed: " + trimmed(f.err);
        return false;
    }
    const proc_result refs = git({"for-each-ref", "--format=%(refname)", local});
    if (refs.exit != 0) {
        why = "git for-each-ref failed";
        return false;
    }
    struct source {
        std::string ref, branch, only; // only: the directories' names it is read for ("" all)
    };
    std::vector<source> own, rest;
    std::stringstream rs(refs.out);
    std::string ref;
    while (std::getline(rs, ref)) {
        if (ref.empty()) {
            continue;
        }
        const std::string branch = prefix + "/" + ref.substr(local.size());
        // rehearsal/<series>/<slot> holds <series>/<slot>-<k>; it may also hold, from its first
        // commit's parent, directories merged before.
        const std::string tail = ref.substr(local.size());
        own.push_back({ref, branch, tail + "-"});
        rest.push_back({ref, branch, ""});
    }
    std::vector<source> sources = own;
    if (!head.empty()) {
        sources.push_back({head, "HEAD", ""}); // a merged series whose branches are gone
    }
    sources.insert(sources.end(), rest.begin(), rest.end());

    std::map<std::string, std::map<std::string, std::vector<std::string>>> trees; // ref -> dirs
    auto tree_of = [&](const source &src,
                       std::map<std::string, std::vector<std::string>> *&dirs) -> bool {
        auto it = trees.find(src.ref);
        if (it != trees.end()) {
            dirs = &it->second;
            return true;
        }
        const proc_result ls = git({"ls-tree", "-r", "--name-only", src.ref, "--", root + "/"});
        if (ls.exit != 0) {
            why = "git ls-tree " + src.branch + " failed";
            return false;
        }
        std::map<std::string, std::vector<std::string>> found; // <series>/<dir> -> its files
        std::stringstream ps(ls.out);
        std::string path;
        while (std::getline(ps, path)) {
            const std::string rest_path = path.substr(root.size() + 1);
            const std::size_t a = rest_path.find('/');
            const std::size_t b = a == std::string::npos ? a : rest_path.find('/', a + 1);
            if (b == std::string::npos || rest_path.find('/', b + 1) != std::string::npos) {
                why = src.branch + " holds " + path +
                      ", which is in no attempt's directory (<series>/<slot>-<attempt>/)";
                return false;
            }
            found[rest_path.substr(0, b)].push_back(rest_path.substr(b + 1));
        }
        dirs = &trees.emplace(src.ref, std::move(found)).first->second;
        return true;
    };
    std::set<std::string> seen;
    for (const source &src : sources) {
        std::map<std::string, std::vector<std::string>> *dirs = nullptr;
        if (!tree_of(src, dirs)) {
            return false;
        }
        for (const auto &[key, files] : *dirs) {
            if (seen.count(key) != 0 || key.compare(0, src.only.size(), src.only) != 0) {
                continue;
            }
            const std::size_t slash = key.find('/');
            const std::string series = key.substr(0, slash), dir = key.substr(slash + 1);
            const std::size_t dash = dir.rfind('-');
            const std::string k = dash == std::string::npos ? "" : dir.substr(dash + 1);
            if (!series_ok(series) || k.empty() || k.size() > 3 ||
                k.find_first_not_of("0123456789") != std::string::npos) {
                why = src.branch + " holds " + root + "/" + key +
                      ", which is not <series>/<slot>-<attempt>";
                return false;
            }
            seen.insert(key);
            record_dir r;
            r.branch = src.branch;
            r.series = series;
            r.slot = dir.substr(0, dash);
            r.attempt = std::atoi(k.c_str());
            auto read = [&](const std::string &name, aa::key_values &kv) {
                if (std::find(files.begin(), files.end(), name) == files.end()) {
                    return true;
                }
                const proc_result sh = git({"show", src.ref + ":" + root + "/" + key + "/" + name});
                if (sh.exit != 0) {
                    why = "git show " + key + "/" + name + " failed";
                    return false;
                }
                kv = parse_kv(sh.out);
                return true;
            };
            if (!read("start.tsv", r.start) || !read("end.tsv", r.end) ||
                !read("void.tsv", r.voids) || !read(kLaunchFile, r.launch)) {
                return false;
            }
            out.push_back(std::move(r));
        }
    }
    return true;
}

namespace {

// fcp_slot's files (.tsv, lowercase) and the launcher's own: what a record holds.
bool record_file(const std::string &name)
{
    if (name == kOutputFile) {
        return true;
    }
    const std::string ext = ".tsv";
    return name.size() > ext.size() &&
           name.compare(name.size() - ext.size(), ext.size(), ext) == 0 &&
           std::isalnum(static_cast<unsigned char>(name[0])) != 0 &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.-") == std::string::npos;
}

} // namespace

bool git_store::push(const std::string &branch, const std::string &local_dir,
                     const std::string &repo_dir, const std::string &message, std::string &commit,
                     std::string &why) const
{
    const std::string tracking = "refs/fcp/" + remote + "/" + branch;
    // A push that git called failed may have reached the remote all the same: if the branch's tip
    // there is that commit, it is this branch's tip.
    if (const auto t = tried.find(branch); t != tried.end()) {
        const std::string mine = t->second;
        const proc_result ls = git({"ls-remote", remote, "refs/heads/" + branch});
        if (ls.exit != 0) {
            why = "git ls-remote " + remote + " failed: " + trimmed(ls.err);
            return false;
        }
        tried.erase(t);
        std::stringstream ls_lines(ls.out);
        std::string l;
        while (std::getline(ls_lines, l)) {
            if (l == mine + "\trefs/heads/" + branch &&
                git({"update-ref", tracking, mine}).exit != 0) {
                why = "git update-ref " + tracking + " failed";
                return false;
            }
        }
    }
    const proc_result tip = git({"rev-parse", "--verify", "--quiet", tracking + "^{commit}"});
    const bool on_remote = tip.exit == 0;
    const std::string parent = on_remote ? trimmed(tip.out) : head;
    if (!is_hex(parent, 40)) {
        why = "no parent commit (the checkout is not checked)";
        return false;
    }
    std::vector<std::string> names;
    DIR *d = opendir(local_dir.c_str());
    if (d == nullptr) {
        why = "cannot list " + local_dir;
        return false;
    }
    std::string stray;
    while (const dirent *e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.') {
            continue; // ., .., and Finder's .DS_Store: not the attempt's
        }
        struct stat st{};
        if (lstat((local_dir + "/" + name).c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
            record_file(name)) {
            names.push_back(name);
        } else if (stray.empty()) {
            stray = name;
        }
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    if (!stray.empty()) {
        why = local_dir + "/" + stray + " is not a record file (fcp_slot's .tsv files and " +
              kOutputFile + "): move it out of the directory";
        return false;
    }
    if (std::find(names.begin(), names.end(), "start.tsv") == names.end()) {
        why = local_dir + " has no start.tsv, so it is not an attempt's";
        return false;
    }
    // A directory on record already must be this attempt's: the same start record.
    if (git({"rev-parse", "--verify", "--quiet", parent + ":" + repo_dir}).exit == 0) {
        const proc_result theirs =
            git({"rev-parse", "--verify", "--quiet", parent + ":" + repo_dir + "/start.tsv"});
        const proc_result ours = git({"hash-object", "--", local_dir + "/start.tsv"});
        if (theirs.exit != 0 || ours.exit != 0 || trimmed(theirs.out) != trimmed(ours.out)) {
            why = repo_dir + " is on " + branch +
                  " already, with another start record: read the records again";
            return false;
        }
    }

    const char *tmpdir = std::getenv("TMPDIR");
    std::string tmpl =
        std::string(tmpdir != nullptr && *tmpdir != '\0' ? tmpdir : "/tmp") + "/fcp_launch.XXXXXX";
    const char *tmp = mkdtemp(tmpl.data());
    if (tmp == nullptr) {
        why = "cannot make a temporary directory";
        return false;
    }
    // The commit's index, and one that holds only the attempt's files for the provenance check:
    // the rest of the tree is the parent's, already checked when it was committed.
    const std::string index = std::string(tmp) + "/index";
    const std::string own = std::string(tmp) + "/own";
    const env_list ix{{"GIT_INDEX_FILE", index}}, ox{{"GIT_INDEX_FILE", own}};
    auto fail = [&](const std::string &w) {
        why = w;
        std::remove(index.c_str());
        std::remove(own.c_str());
        rmdir(tmp);
        return false;
    };
    if (git({"read-tree", parent}, ix).exit != 0 || git({"read-tree", "--empty"}, ox).exit != 0) {
        return fail("git read-tree failed");
    }
    for (const std::string &name : names) {
        const proc_result h = git({"hash-object", "-w", "--", local_dir + "/" + name});
        const std::string blob = trimmed(h.out);
        if (h.exit != 0 || !is_hex(blob, 40)) {
            return fail("git hash-object " + name + " failed");
        }
        const std::vector<std::string> add{"update-index", "--add", "--cacheinfo",
                                           "100644," + blob + "," + repo_dir + "/" + name};
        if (git(add, ix).exit != 0 || git(add, ox).exit != 0) {
            return fail("git update-index " + repo_dir + "/" + name + " failed");
        }
    }
    const proc_result t = git({"write-tree"}, ix);
    const std::string tree = trimmed(t.out);
    if (t.exit != 0 || !is_hex(tree, 40)) {
        return fail("git write-tree failed");
    }
    if (on_remote && trimmed(git({"rev-parse", parent + "^{tree}"}).out) == tree) {
        // These files are on the branch already, as they are.
        commit = parent;
        std::remove(index.c_str());
        std::remove(own.c_str());
        rmdir(tmp);
        return true;
    }
    // The pre-commit hook's check, on the attempt's files and this commit's identity.
    env_list pe = env;
    pe.emplace_back("GIT_INDEX_FILE", own);
    const proc_result prov = run_process({"sh", provenance}, pe, repo);
    if (prov.exit != 0) {
        return fail("tools/check_provenance.sh refused the record: " + trimmed(prov.out) + " " +
                    trimmed(prov.err));
    }
    const proc_result c = git({"commit-tree", tree, "-p", parent, "-m", message});
    commit = trimmed(c.out);
    if (c.exit != 0 || !is_hex(commit, 40)) {
        return fail("git commit-tree failed: " + trimmed(c.err));
    }
    const proc_result p = git({"push", "--quiet", remote, commit + ":refs/heads/" + branch});
    if (p.exit != 0) {
        tried[branch] = commit;
        return fail("git push to " + branch + " failed: " + trimmed(p.err));
    }
    if (git({"update-ref", tracking, commit}).exit != 0) {
        return fail("pushed, but git update-ref " + tracking + " failed");
    }
    std::remove(index.c_str());
    std::remove(own.c_str());
    rmdir(tmp);
    return true;
}

// ---- Files, clock and voice ------------------------------------------------------------------

void system_file_hooks(hooks &h)
{
    h.hold_interrupts = [](bool hold) {
        static struct sigaction old{};
        static bool held = false;
        if (hold && !held) {
            struct sigaction ign{};
            ign.sa_handler = SIG_IGN;
            sigemptyset(&ign.sa_mask);
            held = sigaction(SIGINT, &ign, &old) == 0;
        } else if (!hold && held) {
            sigaction(SIGINT, &old, nullptr);
            held = false;
        }
    };
    h.clock_s = [] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
            .count();
    };
    h.make_dir = [](const std::string &path) { return mkdir(path.c_str(), 0755) == 0; };
    h.exists = [](const std::string &path) {
        struct stat st{};
        return stat(path.c_str(), &st) == 0;
    };
    h.read_kv = [](const std::string &path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            return aa::key_values{};
        }
        std::stringstream ss;
        ss << f.rdbuf();
        return parse_kv(ss.str());
    };
    h.write_kv = [](const std::string &path, const aa::key_values &kv) {
        std::FILE *fp = std::fopen(path.c_str(), "wx");
        if (fp == nullptr) {
            return false;
        }
        bool ok = std::fputs("key\tvalue\n", fp) >= 0;
        for (const auto &[k, v] : kv) {
            ok = ok && std::fprintf(fp, "%s\t%s\n", k.c_str(), v.c_str()) >= 0;
        }
        return std::fclose(fp) == 0 && ok;
    };
    h.write_text = [](const std::string &path, const std::string &text) {
        std::FILE *fp = std::fopen(path.c_str(), "wx");
        if (fp == nullptr) {
            return false;
        }
        const bool ok = std::fwrite(text.data(), 1, text.size(), fp) == text.size();
        return std::fclose(fp) == 0 && ok;
    };
    h.pause = [](double s) {
        timespec ts{static_cast<time_t>(s),
                    static_cast<long>((s - static_cast<double>(static_cast<time_t>(s))) * 1e9)};
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        }
    };
    h.utc_now = [] {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        gmtime_r(&t, &tm);
        char buf[32];
        std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
        return std::string(buf);
    };
    h.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
}

// ---- Rule (d)'s check on the real system --------------------------------------------------------

namespace {

struct report_file {
    std::string name, path;
    long long mtime = 0;
};

// Reports in dir and dir/Retired named prefix...suffix, last changed at or after since.
std::vector<report_file> reports_in(const std::string &dir, const std::string &prefix,
                                    const std::string &suffix, long long since)
{
    std::vector<report_file> out;
    for (const std::string &base : {dir, dir + "/Retired"}) {
        DIR *dp = opendir(base.c_str());
        if (dp == nullptr) {
            continue;
        }
        while (const dirent *e = readdir(dp)) {
            const std::string name = e->d_name;
            if (name.size() < prefix.size() + suffix.size() ||
                name.compare(0, prefix.size(), prefix) != 0 ||
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            const std::string path = base + "/" + name;
            struct stat st{};
            if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
                static_cast<long long>(st.st_mtime) < since) {
                continue;
            }
            out.push_back({name, path, static_cast<long long>(st.st_mtime)});
        }
        closedir(dp);
    }
    std::sort(out.begin(), out.end(),
              [](const report_file &a, const report_file &b) { return a.name < b.name; });
    return out;
}

// A report's text; "" when unreadable or past 64 MiB.
std::string report_text(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return "";
    }
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    if (size <= 0 || size > (64LL << 20)) {
        return "";
    }
    f.seekg(0);
    std::string text(static_cast<std::size_t>(size), '\0');
    f.read(text.data(), size);
    return f ? text : "";
}

void find_crashes(const report_dirs &d, const std::vector<std::string> &procs, long long since,
                  std::vector<rule_d::crash_report> &out)
{
    for (const std::string &proc : procs) {
        for (const report_file &f : reports_in(d.user, proc + "-", ".ips", since)) {
            rule_d::crash_report r;
            if (rule_d::parse_crash_report(report_text(f.path), r) && r.proc == proc) {
                r.file = f.name;
                out.push_back(r);
            }
        }
    }
}

bool find_jetsam(const report_dirs &d, long long since, const std::vector<long> &pids,
                 std::string &file, std::string &name, std::string &reason)
{
    for (const report_file &f : reports_in(d.system, "JetsamEvent-", ".ips", since)) {
        const std::string text = report_text(f.path);
        for (const long pid : pids) {
            if (pid > 0 && rule_d::jetsam_reason(text, pid, name, reason)) {
                file = f.name;
                return true;
            }
        }
    }
    return false;
}

long long now_s()
{
    return static_cast<long long>(std::time(nullptr));
}

// "YYYY-MM-DD HH:MM:SS" in local time, as log show's --start and --end take it.
std::string local_time(long long t)
{
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

} // namespace

report_dirs default_report_dirs(const std::string &home)
{
    report_dirs d;
    d.user = home + "/Library/Logs/DiagnosticReports";
    return d;
}

system_view real_system()
{
    system_view v;
    v.boot = [] {
        timeval tv{};
        std::size_t len = sizeof tv;
        return sysctlbyname("kern.boottime", &tv, &len, nullptr, 0) == 0
                   ? static_cast<long long>(tv.tv_sec)
                   : 0LL;
    };
    v.shutdown_log = [](long long from, long long to) {
        return run_process({"/usr/bin/log", "show", "--style", "compact", "--start",
                            local_time(from), "--end", local_time(to), "--predicate",
                            "eventMessage CONTAINS \"Previous shutdown cause\""},
                           {}, "")
            .out;
    };
    v.pause = [](double s) {
        const timespec t{static_cast<time_t>(s), static_cast<long>((s - std::floor(s)) * 1e9)};
        nanosleep(&t, nullptr);
    };
    return v;
}

rule_d::after_signal signal_check(const report_dirs &d, const system_view &v, long pid, int signal,
                                  const std::string &started_utc, double wait_s)
{
    rule_d::after_signal e;
    e.pid = pid;
    e.signal = signal;
    long long since = 0;
    if (!rule_d::parse_utc(started_utc, since)) {
        since = now_s() - 86400;
    }
    --since; // a report's time is in whole seconds
    constexpr double kStep = 2;
    for (double waited = 0;; waited += kStep) {
        e.crashes.clear();
        find_crashes(d, {"fcp_slot"}, since, e.crashes);
        const bool crash = std::any_of(e.crashes.begin(), e.crashes.end(),
                                       [&](const rule_d::crash_report &r) { return r.pid == pid; });
        std::string name;
        if (crash || find_jetsam(d, since, {pid}, e.jetsam_file, name, e.jetsam_reason) ||
            waited >= wait_s) {
            return e;
        }
        if (v.pause) {
            v.pause(kStep);
        }
    }
}

bool loss_check(const report_dirs &d, const system_view &v, const aa::key_values &start,
                rule_d::after_loss &out, std::string &why)
{
    out = rule_d::after_loss{};
    if (!rule_d::parse_utc(value_of(start, "started_utc"), out.start)) {
        why = "the start record has no started_utc";
        return false;
    }
    out.slot_pid = std::atol(value_of(start, "pid").c_str());
    out.launcher_pid = std::atol(value_of(start, "ppid").c_str());
    out.boot = v.boot ? v.boot() : 0;
    if (out.boot <= 0) {
        why = "the Mac's boot time cannot be read";
        return false;
    }
    const long long since = out.start - 1;
    if (out.boot > out.start) {
        constexpr long long kAfterBoot = 3600; // panic reports and softwareupdated's first lines
        for (const report_file &f : reports_in(d.system, "", ".panic", since)) {
            if (f.mtime <= out.boot + kAfterBoot) {
                out.panics.push_back(f.name);
            }
        }
        if (v.shutdown_log) {
            out.cause_found =
                rule_d::shutdown_cause(v.shutdown_log(out.boot - 120, out.boot + 600), out.cause);
        }
        out.update =
            rule_d::update_between(report_text(d.install_log), out.start, out.boot + kAfterBoot);
    }
    find_crashes(d, {"fcp_slot", "fcp_launch"}, since, out.crashes);
    find_jetsam(d, since, {out.slot_pid, out.launcher_pid}, out.jetsam_file, out.jetsam_name,
                out.jetsam_reason);
    return true;
}

} // namespace fcp::bench::launch
