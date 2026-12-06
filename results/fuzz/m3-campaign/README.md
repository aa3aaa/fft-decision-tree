# M3's long fuzz run

The run that meets M3's fuzzing exit criterion (`docs/plan.md` §6: at least 8 CPU-hours of fuzzing with
0 crashes). It was `.github/workflows/fuzz.yml`, dispatched by hand on `main` at commit
`b068eb6600e5f7d0c78b22b6dddd05d8136f0b1d` with `seconds=3600`: GitHub Actions run 47490740386,
5 Dec 2026, four `ubuntu-24.04` runners with four workers each.

**The result: 15.74 CPU-hours, 0 crashes.**

| | |
|---|---|
| workers | 16, each 3 490 to 3 564 CPU-seconds by `clock(3)`; every one exited 0 |
| CPU time | 56 680 s, 15.74 h |
| inputs | 1 442 997 945 |
| plans loaded | 171 608 162 (`FCP_OK`) |
| plans run | 171 429 067; the 179 095 others loaded and were above the target's limits |
| statuses | every rule's status at least 146 981 times (A2 the least), except W1, which no input of the target can reach (`docs/known-gaps.md`) |
| merged corpora | 2 152, 2 129, 2 148 and 2 100 inputs |
| access monitor | 0 failures on each runner's merged corpus and the golden blobs |

Before it fuzzed, each runner built the target and checked it, as `fuzz.yml` does:

- `tools/run_fuzzers.sh`: every canary crashed as planted, every member of the core's archive is
  instrumented, and a 60 s run had no crash and broke every rule but W1;
- `tools/fuzz_control.py`: with each of twelve of the loader's tests switched off, the target crashed;
  the core as it is did not. On runner 1, O2's test of an op's table (`load_o2`) was not found with seed
  1 and was found with seed 2 after 87 424 inputs. That runner would have failed before PR 49.

The files:

- `summary.tsv`: one row per worker (`runner` added), from the four `summary.tsv` of the artifacts:
  its random seed, exit code, CPU-seconds, inputs, plans run, new corpus inputs, and how many inputs got
  each status;
- `what-ran.txt`: the commit, the tree hashes of `core/`, `include/fcp` and `fuzz/`, and the compiler,
  the same on all four runners;
- `checks.txt`: each runner's lines from the job log that report a check (`run_fuzzers.sh`, the
  control, the access monitor and the campaign);
- `corpus.tsv`: each runner's merged corpus, which is not in the repository. libFuzzer names each file
  by the SHA-1 of its contents, so the SHA-256 of the sorted names, one per line, pins a corpus. The
  artifacts `campaign-1` to `campaign-4` of the run hold the corpora, with the digests given, until
  GitHub deletes them on 5 Mar 2027.

## The run before it

Run 47487204638, on `dd7835a`, is not counted. Its runner 1 failed in `tools/fuzz_control.py`
(`load_o2` was not found in 400 000 inputs with seed 1) and did not fuzz. That is why PR 49 gives each
rule up to five seeds. Its runners 2 to 4 fuzzed for 11.81 CPU-hours with 0 crashes.
