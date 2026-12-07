# The context test: a codelet in its parent against unit strides

`docs/plan.md`'s M2 row asks for a "context matters" test: a codelet at stride 1 against the strides
it has inside a plan. `fcp_context` (`bench/context.hpp`) is that test. This page fixes what it
measures and reports before any run. **It has been run twice: run 1 measured nothing, and run 2
measured 296 of the 308 timed passes** (Run 1 and Run 2, at the end). It is exploratory
(`docs/prereg.md` §7): it has no pass or fail, its times are never used as T for any N, and no Stage
A grid is drawn from them.

## What may be timed
- **Parents.** The 69 7-smooth train lengths that `fcp_aa` times, each with `planner::plan(n, false,
  false)`, so a Stockham plan. No option names a length.
- **Nodes.** One pass of a parent: one codelet op of radix 2, 3, 4, 5, 7, 8 or 16 that reads all of
  one buffer and writes all of another. The gate (`refuse_parent`, `refuse_node`) refuses any other
  parent, GENERIC ops and runs of two or more passes, because those could be a test length in its
  context (`docs/prereg.md` §2, node rule). Every timed blob's header n is its train parent's.
- **All passes, none picked by hand.** n = 16 has one pass and so no in-parent strides. The other 68
  parents have 345 passes: 68 first, 209 middle and 68 last.

## The two plans of a pass
Both are one-op plans of the parent's n, through `fcp_load` and `fcp_execute` as in §3 of the
prereg.
- **ctx.** The parent's op: its counts, strides and inners. It reads IN and writes OUT, and carries
  the slice of the parent's twiddle table that the op reads.
- **unit.** The same butterflies with the same twiddle entries in the same order, in blocks. A block
  of B butterflies reads and writes one contiguous run of r·B elements: the batch stride is 1 and
  the r elements of a butterfly are B apart. B is the largest divisor of the batch loop's count with
  r·B ≤ 1024 (8 KiB per array).

What differs is the SRC and DST addresses, and with them the code path. unit always takes the
codelet's vectorised loop. ctx takes it on middle and last passes, and the general loop on first
passes, where the DST batch stride is r. So first passes are reported apart (`path changed`) from
the rest (`path same`), and no group holds both.

Not every pass is timed. On 27 last passes the two plans are the same bytes, so there is nothing to
compare. The 10 radix-8 passes are off by default (choice 1). That leaves 308: 61 first, 207 middle
and 40 last. `passes.tsv` has a row for every pass, with its status.

## What is measured
`fcp_aa`'s procedure, with its values in force: the shared preflight with deviation 5's battery
gate, the 1024 sentinel and its reference guard, a 100 ms spin before each timed batch (deviation
4), 31 shuffled rounds per parent, the flags and the re-runs. The candidates of a parent are the ctx
and the unit of each timed pass, each with its own m, and one **twin**: a second instance of one
ctx, with that ctx's m. The twinned pass is number rank mod (timed passes of the parent), both from
0, with rank the parent's place among the 68 in ascending order: 22 first, 41 middle and 5 last
passes.

One difference from `fcp_aa`: the ledger's rows stay in memory during a parent, and the files are
written between parents only, as in clock-diag-2. So no file write falls inside a round.

Run K (1 to 9) uses the seed `0x4643504354585431` + K − 1. A run has 616 probes and 23,312 batches
before any re-run. From clock-diag-2's batches that is an estimated 42 to 46 minutes.

## What a run writes
Run K goes to `results/dev/m2-context-<K>/`. The directory must exist, and the tool never overwrites
a file.
- `config.tsv`: the values in force, the pass counts, the preflight's lines, the machine and the
  build. At the end come the parents' order, the reference and `exit`.
- `ledger.tsv`: `fcp_aa`'s 18 columns, then `t_us`. n is the parent, and the id is `p<pass>.ctx`,
  `p<pass>.unit`, `p<pass>.twin`, `sentinel` or `round` (the mark of a round try that was flagged).
- `passes.tsv`: one row per pass. n = 16's row is written just before the first parent, the others
  after their parent.
- `power.tsv`: the battery at the preflight, before each timed parent and at the end.
- `summary.tsv`: the groups, the null and `incomplete`, written at the end.

| Exit | Meaning | Files |
|---|---|---|
| 0 | every parent ran, whatever the ratios | written |
| 1 | a sentinel batch stayed flagged in the preflight; no parent timed | kept |
| 2 | a usage, length, build or `--out` refusal | none |
| 3 | a write failed; if that was `config.tsv` at the start, nothing was timed | partial |
| 5 | the reference guard failed in a full run; no parent timed | kept |
| 6 | the preflight or QoS failed | none |
| 8 | the directory is missing, a file is there already, or one could not be created | none |

After exit 1 or 5, or exit 3 at the start, `summary.tsv` says that no parent was timed, if it could
still be written.

`--smoke` times three parents (1024, 2016 and 65536) for 3 rounds, to see that the tool works. It
refuses a directory under `results/`, no number from it is used, and like a run it waits for the
author's word. `--list` prints what a run would time and times nothing.

## What is reported
- **Per pass** (`passes.tsv`): the two medians T, ratio = T_ctx / T_unit and c = ln ratio (above 1,
  the in-parent strides are slower), and cycles and instructions per butterfly on each side, from
  the accepted batches of the rounds that were kept. A pass with a missing cell is `missing`.
- **The null:** a = ln T_twin − ln T_ctx per parent. A is the largest |a| of the run.
- **Groups** (`summary.tsv`), fixed here: `path` same and changed; `band` 0 to 3 over `path same`;
  `position` first, middle and last; `kernel`, radix and twiddles. Each has the count, the median,
  geometric mean, least and greatest ratio, the median ratio of instructions, and how many passes
  have c > A and c < −A.
- **No bootstrap and no test.** The passes of a parent are not independent, and nothing is decided.
  If the README quotes a result, it quotes both `path` lines, with the word exploratory and the
  null.

## Limits
- The ratio holds the code path, conflicts, TLB, prefetching and `fcp_execute`'s fixed cost per
  call. It does not hold the cache state that the previous pass leaves in a real plan, so this is no
  test of additivity.
- On 167 of the 308 passes unit makes more codelet calls than ctx, and on 46 an odd B leaves one
  butterfly per block to the scalar tail. Both add instructions to the baseline. `ins_ctx` and
  `ins_unit` show it.
- The twiddle slice does not keep the parent's distance between the real and the imaginary stream.
  It is the same on both sides.
- The twin is a null of the ctx side only, and says little about last passes.
- Each side has its own m, the power of two that its probe finds, so the two sides of a pass can
  differ in m (`m_ctx`, `m_unit`). The twin has its ctx's m, so the null holds no effect of that.
- The 100 ms spin falls between the untimed call and the timed batch, so the batch's first call may
  find its buffers out of the caches. This weighs most at m = 1, on either side.
- One parent's blobs stay in memory while it is timed, as in `fcp_aa`; §3 reads them from files.

## Choices the author made before the first run
On 3 Dec 2026, before any run, the author chose the code's defaults in all eight.
1. Radix 8 is not timed. The prereg lets the test time it at in-parent strides, and N = 8 is a test
   length, so its unit side is left out; `--radix8-unit` times both sides and is recorded.
2. The unit baseline is the one above, with the same limit of 1024 elements for every radix.
3. The parents are the 69, with `planner::plan`'s plans.
4. 31 rounds, so that T is §3's T.
5. One twin per parent.
6. The run of record is the first launch that reaches its first parent, so has a row in
   `passes.tsv`, whatever it shows. If more than 25% of the timed passes are missing, `summary.tsv`
   says `incomplete 1`. A run of record whose `config.tsv` has no `exit` line was interrupted, and
   one with `exit 3` lost a write; both count as incomplete too. After an incomplete run, a second
   run (`--run 2`) needs the author's word, and the files of both are committed as they are.
7. This page is on GitHub before any run.
8. First passes have no third candidate that would split the code path from the memory effect.

## Run 1
The run of record, `results/dev/m2-context-1`, by choice 6. It started on 4 Dec 2026 at 15:02:46 UTC
on the pinned Release build of `af3d0c8`, the commit tagged `v0.2`, took 642 s and exited 0. **All 308
timed passes are missing**, so it is incomplete and gives no ratio.

Every parent lost its first round. The round and its three re-runs all carried flag 4: more than 0.5
of a core was busy with something other than the test. That is all 272 round tries of the 68 parents,
so no round was kept. The batches inside them were clean: 2736 of the 2739 pass batches and all 272
sentinel batches were accepted. Those single batches are in the ledger. No ratio is computed from
them.

What kept the Mac busy is likely Spotlight's indexing, and that is not shown. macOS filed a report that
`spotlightknowledged` used 94% of a core for 96 s, up to about two minutes before the start, and the
system log has entries from Spotlight's processes throughout the run. The tool writes the flag but not
the load itself. The preflight passed because it checks the load average, which was 1.36 over 15
minutes. `m1-aa-7` started at 1.45 and kept 68 of its 69 lengths, so the load average does not tell
the two apart.

**If the author allows a second run** (choice 6), it uses the same build with `--run 2` and goes to
`results/dev/m2-context-2`. Nothing about the measurement changes. Its launcher adds one condition
before a launch: two windows in a row, of 30 s each, in which all processes together, the launcher's
own included, use at most 0.5 of a core. That is flag 4's limit. It is checked before anything is
timed.

## Run 2

The second run, `results/dev/m2-context-2`, on the author's word (choice 6). It used the same pinned
Release build of `af3d0c8` (`v0.2`) and the seed `0x4643504354585432`. Its launcher started on 6 Dec
2026 at 13:42:15 UTC. Of its first 65 tries, 46 were not quiet and 19 failed the preflight while the
battery was still charging, 3 of them on the load average too. Launches 1 and 2, at 16:59 and 17:02
UTC, passed the launcher's checks and then stopped in `fcp_context`'s own preflight on pageouts (4
and 3 in 2 s), with exit 6 and nothing created. Their output is in `stopped-1/` and `stopped-2/`,
and neither is run 2. Launch 3 started at 17:05:24 UTC, ran for 2545 s and exited 0, so it is run 2.
`summary.tsv` says `incomplete 0`.

**12 of the 308 timed passes are missing**, all from three parents: 524 288 (4 passes), 54 880 (6)
and 784 (2). In each, one round and its three re-runs carried flag 4. Of the 58 round tries that
were flagged, 49 carried flag 4, 8 flag 6 and 1 both. 37 batches were re-run, and none of the 23 396
logical batches stayed flagged.

The battery read 0 mA and 100% at all 70 readings, on external power. The adapter was 17 W, not the
35 W that the run steps asked for. The gate records the watts and does not check them.

**What it shows, exploratory: nothing is decided.** The null is 65 twins, with A = 0.105 (a factor
of 1.11) and a mean |a| of 0.009.

| `path` | Passes | Present | Median ratio | Geometric mean | Least | Greatest | Median ins ratio | c > A | c < −A |
|---|---|---|---|---|---|---|---|---|---|
| same | 247 | 238 | 0.994 | 1.021 | 0.822 | 1.987 | 0.990 | 28 | 14 |
| changed | 61 | 58 | 1.660 | 1.707 | 1.064 | 3.558 | 1.915 | 56 | 0 |

- **`path` same** (middle and last passes, where both sides run the vectorised loop): at the median,
  a pass takes as long at its in-parent strides as at unit strides. The passes outside ±A are almost
  all in the largest parents. Band 3 (n ≥ 65 536) holds 26 of the 28 above A and 11 of the 14 below,
  and bands 0 and 1 have none. Among the kernels, only radix 16 with twiddles has a median above 1:
  1.13, with 10 of its 18 present passes above A.
- **`path` changed** (first passes, where ctx runs the general loop): ctx takes 1.66 times as long
  at the median, and runs 1.92 times the instructions. By choice 8 there is no third candidate, so
  the run does not split the code path from the strides.

The other groups are in `summary.tsv`, and every pass is in `passes.tsv`. Run 2 is complete, so
choice 6 asks for no further run.
