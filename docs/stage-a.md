# Stage A: the microbenchmarks

Stage A of the cost model (`docs/plan.md` §3, Calibration) times kernels on their own: the
codelets, the generic direct DFT, the element-wise ops, strided and indexed copies, op chains and a
few machine loops. Its values are the ridge prior of every fit (`docs/prereg.md` §5) and the data
of the architecture notes that `docs/plan.md` plans. This page fixes the grids,
the procedure and the output before any Stage A run, as `docs/prereg.md` §2 (Kernels) asks: "Stage
A sweep grids are defined by kernel, stride and size alone, and are committed before Stage A
runs." The tool is `fcp_micro` (`bench/micro.hpp`).

Stage A has no pass or fail. No Stage A time is ever used as T for any N.

## What may be timed

- **Kernels.** The codelets for radix 2, 3, 4, 5, 7, 8 and 16 and the generic direct DFT, at any
  stride (`docs/prereg.md` §2, Kernels). The generic direct DFT is timed only at radices that are
  not test lengths: every radix in the generic grid below is a train or unlisted length.
- **Every plan's length.** A timed plan is a one-op plan, or a chain of ops, through `fcp_load`
  and `fcp_execute`. Its header n is always a train or an unlisted length of
  `results/prereg/lengths.tsv`, never a test or stress length. Where a grid point's natural n is
  not, the count that sets n is raised by 1 until it is; each grid below says which count that is.
  A unit test checks every n against the table.
- **Radix 8.** No plan has n = 8, so the radix-8 codelet is never the whole plan of a test length
  here. It is timed inside plans of n ≥ 1024.
- **Machine loops** (clock, FP, load/store, pointer chase) are not plans and have no n.

Nothing in a grid is drawn from a measurement, from a test length or from a plan of one.

## The procedure

`fcp_aa`'s procedure with its values in force, as `fcp_context` uses it: the shared preflight
(the bench lock, deviation 5's battery gate, a 15-minute load average below 1.5), QoS, the 1024
sentinel and its reference guard (4.415 GHz ± 1%), a 100 ms spin before each timed batch
(deviation 4), the flags and the re-runs.
Every blob is written once to a scratch file and read back before each of its batches, and every
probe is in the ledger (`docs/prereg.md` §3, Memory and Unit, as M4 fixed the harness).

Two values differ from `fcp_aa`:
- **11 rounds**, not 31. Stage A gives a prior, not §3's T, and Stage B uses 11 rounds too.
- **Groups.** A group is up to 24 cases timed together, as `fcp_aa` times the candidates of one
  length: each case probed once for its m, then 11 rounds, each opened by a sentinel batch and
  each with the group's cases in a fresh shuffled order. The cases are cut into groups by unit:
  the 7 machine loops, the chase, each bandwidth suite, each stride suite at each level, each
  gather and scatter suite, each codelet radix, the generic DFT and the chains, 25 units. A unit's
  cases, in the order of the tables below, become ⌈count / 24⌉ consecutive groups whose sizes
  differ by at most 1, the larger first: 48 groups. The groups' order is shuffled once with the
  session's seed. The ledger's rows of a group are kept in memory and written to the files
  between groups only, so no file write falls inside a round.

The seed of run K (1 to 9) is `0x4643505354474131` ('FCPSTGA1') + K − 1. A full run needs a
Release build with `FCP_NATIVE` on.

## The grids

Sizes are in complex elements (16 bytes: 8 in a real array, 8 in an imaginary one). The three
**levels** are targets of n: L1 = 1024, L2 = 65 536 and DRAM = 2 097 152, so that IN and OUT
together hold 32 KiB, 2 MiB and 64 MiB.

The **geometric grids** are the targets t = ⌊2^(j/q) + ½⌋ for j = 6q to 21q, that is from 64 to
2 097 152, with q points per octave; n is the first train or unlisted length ≥ t. With q = 2 they
are 31 sizes, and 8 of them move: 128 → 129, 512 → 513, 2048 → 2049, 4096 → 4098, 8192 → 8193,
32 768 → 32 769, 131 072 → 131 073, 262 144 → 262 145. With q = 4 they are 61 sizes, and the same 8
move.

### Machine loops (7 + 29 cases)

Plain C++ loops in `bench/micro.cpp`, each on memory the instance allocates at a 128-byte offset
drawn from the session's generator, as plan buffers are. The unit is one operation, as listed.

| Case | One call | Units |
|---|---|---|
| `clock.add` | 65 536 dependent integer adds | 65 536 |
| `fp.add_lat` | 16 384 dependent double adds | 16 384 |
| `fp.fma_lat` | 16 384 dependent fused multiply-adds | 16 384 |
| `fp.fma_tput` | 16 independent chains of 4096 fused multiply-adds | 65 536 |
| `ls.load` | 16 passes summing 2048 doubles (16 KiB) into 8 sums | 32 768 |
| `ls.store` | 16 passes storing 2048 doubles | 32 768 |
| `ls.copy` | 16 passes copying 2048 doubles to another 16 KiB | 32 768 |
| `chase.<L>` | one lap of a cycle of L nodes of 128 bytes in a fixed random order (Sattolo, seed `'FCPCHASE'` xor L) | L |

The chase sizes are L = ⌊2^(j/2) + ½⌋ nodes for j = 10 to 38: 29 sizes from 32 nodes (4 KiB) to
524 288 (64 MiB).

### Bandwidth (154 cases)

One op over all n elements, from IN to OUT. n is the geometric grid's.

| Suite | Op | q | Cases |
|---|---|---|---|
| `bw.copy` | COPY | 4 | 61 |
| `bw.zero` | ZERO of OUT | 2 | 31 |
| `bw.cmul` | CMUL by a COMPLEX table of n entries, stride 1 | 2 | 31 |
| `bw.addb` | ADDB y_k = x_k + x_0: AUX is IN at offset 0 with stride 0, as `planner/compose.cpp` uses it | 2 | 31 |

### Stride and conflict (191 cases)

A COPY that reads or writes at stride s: two loops, the inner one of c elements.
- **read** (`stride.read`): SRC strides (s, 1), DST strides (1, c), counts (c, s). The inner loop
  reads at stride s and writes at stride 1.
- **write** (`stride.write`): DST strides (s, 1), SRC strides (1, c), counts (c, s).

n = c·s, with c = ⌈level / s⌉ raised until c·s is a train or unlisted length. Both slots tile
[0, n) once.

The strides: s ∈ {1, 2, 3, 4, 6, 8, 12, 16} (line use) and s ∈ {2^k, 2^k + 1, 3·2^(k−1)} for k = 5
to 14 (set conflicts and the TLB, `docs/plan.md` §3, Stride): 38 strides, the largest 24 576. A
level takes the strides with 2s ≤ its target, so L1 takes 21 of them (up to 512) and L2 and DRAM
all 38. With s = 1 both directions are the same plain copy, so `stride.write` leaves it out.

| Suite | L1 | L2 | DRAM |
|---|---|---|---|
| `stride.read` | 21 | 38 | 38 |
| `stride.write` | 20 | 37 | 37 |

At L1, three strides raise c: s = 192 (n = 1344), 257 (1285) and 384 (1536).

### Gather and scatter (124 cases)

A COPY over n elements with one INDEXED slot through a PERM table of n entries; n is the q = 2
geometric grid's.
- **gather**: SRC is IN through the table, DST is OUT at stride 1.
- **scatter**: DST is OUT through the table, SRC is IN at stride 1.
- The table is **ident** (j ↦ j) or **rand** (a uniformly random permutation, Fisher–Yates with
  SplitMix64 seeded `'FCPGATHR'` xor n).

| Suite | Cases |
|---|---|
| `gather.ident`, `gather.rand`, `scatter.ident`, `scatter.rand` | 31 each |

### Codelets (227 cases)

Radices R = {2, 3, 4, 5, 7, 8, 16}, each in three kinds: **notw**, **twin** (TW_IN) and **twout**
(TW_OUT). The plans are forward, out of place, from IN to OUT.

- **vec**: the vectorised loop. Blocks of r·B contiguous elements, as `fcp_context`'s unit plans:
  counts (B, K), SRC and DST with inner B and strides (1, r·B), so n = r·B·K. A twiddled op's AUX is
  a COMPLEX table of r·B entries, ω_{rB}^{j·b} for element j of batch b, with inner B and strides
  (1, 0): the same table for every block. Points: B = 4, 16 and 64 at L1, and B = 64 at L2 and at
  DRAM. K = ⌈level / (r·B)⌉, raised until n is a train or unlisted length.
- **gen**: the general loop, as a Stockham first pass: one loop of V = n / r invocations; SRC with
  inner V and stride 1; DST with inner 1 and stride r. A twiddled op's AUX is a COMPLEX table of n
  entries, ω_n^{j·v}, with inner V and stride 1. At L1, L2 and DRAM, with V = ⌈level / r⌉ raised
  until n is a train or unlisted length.
- **staged**: notw with SRC INDEXED through a PERM table of n entries (ident or rand, as in the
  gather grid), which `fcp_execute` runs through its stage blocks. The vec layout with B = 16 at
  L1.

| Suite | Per radix | Cases |
|---|---|---|
| `codelet.r<r>` | 3 kinds × (5 vec + 3 gen) + 2 staged | 26 × 7 = 182 |

**The generic direct DFT** (`codelet.generic`): radices G = {2, 3, 5, 7, 11, 16, 19, 23, 27, 31, 36,
43, 47, 49, 64}, every one a train or unlisted length, with its roots ω_g^m as AUX (inner 1,
strides 0). Three points per radix: vec with B = 4 at L1 and at L2, and gen at L1, with K and V as
above. 15 × 3 = 45 cases.

The unit of a codelet case is one invocation (a butterfly); cases.tsv also gives the elements.

### Op chains (27 cases)

`chain.e<e>.k<K>`: K COPY ops, op k copying the e elements at offset k·e from IN to OUT, so
n = K·e. K ∈ {1, 2, 4, 8, 16, 32, 64, 128, 256} and e ∈ {3, 12, 48}. All 27 products are train or
unlisted lengths as they stand. The unit is one op.

### In all

759 cases: 36 machine loops, 154 bandwidth, 191 stride, 124 gather and scatter, 227 codelet and 27
chain cases. The largest n is 2 113 536. `fcp_micro --list` prints every case with its n, and a
unit test checks its count per suite against this page.

From `fcp_context`'s batches (about 0.11 s each, nearly all of it the spin), a run is about
759 × 12 batches with the probes, plus 11 sentinel batches for each of the 48 groups: **about 20
minutes**.

## What a run writes

Run K goes to `results/dev/stage-a-<K>/`, like the other train-length runs; `results/prereg/` holds
pre-registered data only, and the harness refuses it. The fits record the prior values they take
from it, and `model-v1` freezes the fits. The directory must exist, and the tool never overwrites a
file.
- `config.tsv`: the values in force, the case and group counts, the preflight's lines, the
  machine and the build; at the end the groups' order, the reference and `exit`.
- `ledger.tsv`: `fcp_context`'s columns with the group first; the id is the case's, `sentinel` or
  `round`, and the probes' rows have the round `probe`.
- `cases.tsv`: one row per case, written after its group. The columns that do not depend on a
  run (suite, op, kind, layout, level, stride, block, count, n, elements, units), then m, T (the
  median ns per call over the kept rounds, §3's way), T per unit, and the median cycles and
  instructions per unit over the accepted batches of the kept rounds. A case is `missing` as
  `fcp_aa` has it: a batch still flagged after its re-runs makes its case missing, and a round
  whose four tries were all flagged makes every case of its group missing.
- `power.tsv`: the battery at the preflight, before each group and at the end.
- `summary.tsv`: per suite, the cases and how many are missing; the logical batches still flagged
  after their re-runs; `incomplete`.

The exit codes are `fcp_context`'s: 0 every group ran; 1 a sentinel batch stayed flagged in the
preflight; 2 a usage, length, build or `--out` refusal; 3 a write failed; 5 the reference guard
failed; 6 the preflight or QoS failed; 8 the directory is missing, a file is there already, or one
could not be created.

`--smoke` times the first case of each of the 25 units, in 2 groups, for 3 rounds, to see that the
tool works; it refuses a directory under `results/`, and no number from it is used. `--list`
prints every case and times nothing.

## The run of record

The first launch that reaches its first group is run 1, the run of record, whatever it shows. If
more than 25% of its cases are missing, or `config.tsv` has no `exit` line or `exit 3`, it is
incomplete, and a second run (`--run 2`) needs the author's word. The files of every run are
committed as they are.

## Running it

From a clean checkout of `main` at the commit that adds `fcp_micro`, with the `release` preset
(Apple clang, Release, `FCP_NATIVE` on), on a quiet Mac with nothing else running, on external
power:

    cmake --preset release
    cmake --build build/release --target fcp_micro -j2
    mkdir results/dev/stage-a-1
    build/release/bench/fcp_micro --out results/dev/stage-a-1 --max-load15 1.5

`--max-load15 1.5` is the limit every `fcp_aa`, `fcp_clockdiag` and `fcp_context` run used. This
Mac idles above the tool's default of 1.00, which never passed in 2 hours (`results/dev/m1-aa-1`).
The limit for the eval sessions is the one `model-v1` fixes (`docs/prereg.md`, Attempts).

`fcp_micro --list` prints the 759 cases and times nothing. The unit tests check that list against
a SHA-256 fixed when this code was committed, and check the plans of every case with n ≤ 4096
against what the grids above say they compute.

## Run 1

Run 1 is the run of record, `results/dev/stage-a-1`. The files are as `fcp_micro` wrote them, with
the log of the script that waited for a quiet Mac (`wait-log.txt`). The binary was the Release
build of `05b896a` from 8 Dec. Since the commit that adds `fcp_micro` (`2bc0e13`), its sources had
only gained a function that returns the lengths table's text.

The waiter first started on 12 Dec and waited almost all of the time on the load. It launched
`fcp_micro` on 14 Dec 2026 at 16:25:46 UTC. By then the 15-minute load had been under 1.5 at 3
checks a minute apart and the battery was full at 0 mA. Before launching, it also waited for two
30 s windows with at most 0.5 of a core busy. The run took 1201 s and exited 0, with `incomplete 0`.

The preflight read a 15-minute load of 1.34 and the battery at 0 mA, 100% and full, on a 17 W
adapter. All 50 battery readings were 0 mA with the adapter connected. The reference guard read
4.4146 GHz.

**721 of the 759 cases were timed and 38 are missing** (5%, under the limit of 25%):
- **13 are group 42, the radix-16 codelets.** Round 9's four tries were all flagged for host load
  (flag 4), so every case of the group is missing, as the rule says.
- **25 are the largest working sets, about 1 to 2.1 million elements:**
  - `stride.read` 8 and `stride.write` 8;
  - `bw.addb` 3, `bw.copy` 2 (the two largest, `n1763488` and `n2097152`) and `bw.cmul` 1;
  - `scatter.ident` 2 and `gather.ident` 1.

  Each of these had a batch still flagged after its re-runs for the clock (flag 2). The clock
  those batches measured was 2.0% to 6.2% under the reference.

148 of the 9347 logical batches (1.6%) were still flagged after their re-runs. Stage A has no pass
or fail.

## What comes after

The prior of each coefficient is read from `cases.tsv` by a rule fixed in PR C, before any fit:
which cases set it, and how. The rule is in [fit.md](fit.md) §2, and `fcp_prior` applies it.

No Stage A value chooses a feature or a grid point, except the two memory levels T₁ and T₂: the
bend-point rule of [fit.md](fit.md) §2 sets them from the `bw.copy` cases. The author decided this
on 9 Dec, before Stage A's run of record. Besides its part in the fits, the prior has one
use: it ranks half of Stage B's top 16 training plans for each N, as `docs/plan.md` §3's
"B1′/B2-prior top-16" says ([fit.md](fit.md) §4). The author decided this on 8 Dec, before Stage A's
run of record.
