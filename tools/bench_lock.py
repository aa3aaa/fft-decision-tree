#!/usr/bin/env python3
"""The bench lock, which the fuzz launchers respect (docs/plan.md §4, Preflight).

The harness's preflight takes ~/.fcp-bench.lock with flock(LOCK_EX | LOCK_NB) and holds it until the
process exits (bench/sysprobe.cpp, bench_lock). The fuzz launchers take the same lock the same way, so a
fuzz run and a timing run never overlap: whichever starts second refuses to start.

As a module: take(who) takes the lock and returns the open file that holds it, or exits with status 75
(EX_TEMPFAIL) and a message. The descriptor is inheritable, so the lock lasts while any child runs, and
take() sets FCP_BENCH_LOCK_HELD=1 for the children.

As a program, `python3 -I tools/bench_lock.py -- CMD [ARG...]` takes the lock and execs CMD, which then
holds it. tools/run_fuzzers.sh starts itself again this way.

FCP_BENCH_LOCK_HELD=1 says that an outer launcher holds the lock already, and take() does nothing:
flock refuses a second open of the file even within the same run. FCP_BENCH_LOCK names another lock file
(the self-tests use it, so they never touch the real one); the default is $HOME/.fcp-bench.lock, or
/tmp/.fcp-bench.lock without HOME, as bench/aa_main.cpp has it.
"""
import fcntl
import os
import sys

EX_TEMPFAIL = 75


def path():
    explicit = os.environ.get("FCP_BENCH_LOCK")
    if explicit:
        return explicit
    return os.path.join(os.environ.get("HOME") or "/tmp", ".fcp-bench.lock")


def take(who):
    """Take the lock for this process and its children, or exit 75. None if an outer launcher holds it."""
    if os.environ.get("FCP_BENCH_LOCK_HELD") == "1":
        return None
    p = path()
    try:
        f = open(p, "a+")
    except OSError as e:
        sys.exit("%s: cannot open the bench lock %s: %s" % (who, p, e.strerror))
    try:
        fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        print("%s: another process holds the bench lock %s (a timing run, or another fuzz run); nothing "
              "started" % (who, p), file=sys.stderr)
        sys.exit(EX_TEMPFAIL)
    os.set_inheritable(f.fileno(), True)
    os.environ["FCP_BENCH_LOCK_HELD"] = "1"
    return f


def main(argv):
    if len(argv) < 3 or argv[1] != "--":
        print("usage: python3 -I tools/bench_lock.py -- CMD [ARG...]", file=sys.stderr)
        return 2
    # Kept referenced until the exec: closing the file object would release the lock. The exec'd
    # command inherits the open descriptor, and with it the lock.
    lock = take("bench_lock")
    try:
        os.execvp(argv[2], argv[2:])
    except OSError as e:
        print("bench_lock: cannot run %s: %s" % (argv[2], e.strerror), file=sys.stderr)
        return 127
    finally:
        if lock is not None:
            lock.close()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
