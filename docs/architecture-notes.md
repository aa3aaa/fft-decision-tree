# Architecture notes

Three case studies of what the M4 does with this project's code, from
[Stage A](stage-a.md)'s run of record (`results/dev/stage-a-1`) and the machine code of a release
build. They are exploratory (`docs/prereg.md` §7): no gate reads them, and nothing was timed for
them. [plan.md](plan.md) §5 asks for the three. The first came out as it hoped, the second with
another reason than it gives, and the third not at all.

- **§1**: a radix-8 butterfly costs what its floating-point instructions cost. Four units take one
  each a cycle, and that alone predicts the loop to 3%, and to 1% with twiddles. The compiled
  twiddle multiply has an instruction it could do without.
- **§2**: the cost of a strided store jumps when one inner loop puts more than 8 lines in one set
  of the L1 cache. No plan the model picks has such a loop, and the scratch adapter is not why.
- **§3**: there is no cliff at a stride of a page, and the model's page coefficient is 0.

**§4** is not one of the three: it is what `-fbounds-safety` costs the core, which
[plan.md](plan.md) §5 asks for in its item 5. Its session ran on 27 Dec 2026: a plan's run takes
3.1 times as long with the checks, and its load 5.6 times.

`tools/arch_notes.py` makes the tables:

```
python3 -I tools/arch_notes.py codelets build/release/core/libfcp_core.a
python3 -I tools/arch_notes.py sets
python3 -I tools/arch_notes.py chase
python3 -I tools/arch_notes.py bounds CELLS_TSV
```

## The machine

| Fact | Value | From |
|---|---|---|
| L1 data cache, line, page | 128 KiB, 128 bytes, 16 KiB | `sysctl hw` on this Mac |
| L2 cache | 16 MiB, shared by the 4 performance cores | the same |
| Floating-point and vector units | 4, one instruction each a cycle | published for the M1 [1] |
| Load and store units | 4: two load, one stores, one does either | published for the M1 [1] |
| First-level data TLB | 160 pages (2.5 MiB); a miss costs 6 cycles | published for the M1 [2] |
| Second-level TLB | about 3 000 pages (47 MiB); a miss costs 26 cycles | published for the M1 [2] |

The M1's figures are measurements by others, and stand in for the M4's. Stage A agrees where it can
tell: 0.2605 cycles per independent fused multiply-add is 3.84 a cycle, and 0.2533 cycles per
stored double, in pairs of 16-byte registers, is two 16-byte stores a cycle. Its `ls.load` cannot
tell. The loop adds into 8 sums, each add waits for the one before it, and 8 adds per 2.49 cycles
(`fp.add_lat`) is 0.311 cycles per double, against the 0.305 measured. So that case measures the
add's latency, not the loads.

## 1. A radix-8 butterfly, from C to cycles

`tools/gen_codelets.py` writes the codelet in C, on doubles, with a loop over the batch. One output
of the plain radix-8 butterfly (`fcp_dft8_fwd_none`), and what Apple clang makes of it:

```c
const double t36 = t28 + t29;
const double t38 = t36 * 0x1.6a09e667f3bcdp-1 /* 0.7071067811865476 */;
const double t40 = t12 + t38;
yr[i + 1 * yj] = t40;
```
```
fadd.2d v23, v18, v17
fmul.2d v18, v23, v0
fadd.2d v23, v25, v18
str     q23, [x3]
```

The compiler takes two butterflies at a time, one in each half of a register, and changes no
arithmetic: the 52 adds and 4 multiplies of the C are 52 `fadd.2d` and `fsub.2d` and 4 `fmul.2d`.
Around them are 16 loads and 16 stores (8 complex values each way, real and imaginary parts apart)
and 30 integer instructions for addresses and the loop. That is 118 instructions for two
butterflies.

**The prediction.** Each kind of unit sets a floor on the cycles of a pass through the loop:

- floating point: 56 / 4 = 14;
- loads and stores together: 32 / 4 = 8, and the stores alone 16 / 2 = 8.

The highest wins: 14 cycles for two butterflies, **7.0 each**.

**The measurement** is 7.88 at the longest batch, 64 butterflies. That includes calling
`fcp_execute` (37.7 cycles, from the one-op chain) and calling the codelet once per block. Batches
of 16 and of 64 give the cost per block, about 25 cycles, and leave **7.20 for the loop itself**.

The same sum for every codelet Stage A has at both batches. The counts are per pass, so for two
butterflies; the cycles are per butterfly, in L1:

| Codelet | FP | of them `fneg` | Loads | Stores | All | Bound | Measured | Loop | Loop / bound |
|---|---|---|---|---|---|---|---|---|---|
| 2 | 4 | 0 | 4 | 4 | 18 | 1.00 | 1.68 | 1.14 | 1.14 |
| 3 | 18 | 4 | 6 | 6 | 33 | 2.25 | 2.91 | 2.50 | 1.11 |
| 4 | 16 | 0 | 8 | 8 | 35 | 2.00 | 3.38 | 2.70 | 1.35 |
| 5 | 44 | 8 | 10 | 10 | 82 | 5.50 | 6.05 | 5.62 | 1.02 |
| 7 | 82 | 16 | 14 | 14 | 139 | 10.25 | 10.86 | 10.34 | 1.01 |
| 8 | 56 | 0 | 16 | 16 | 118 | 7.00 | 7.88 | 7.20 | 1.03 |
| 2, twiddles in | 14 | 2 | 8 | 4 | 29 | 1.75 | 2.33 | 1.80 | 1.03 |
| 3, twiddles in | 33 | 7 | 12 | 6 | 54 | 4.12 | 4.53 | 4.24 | 1.03 |
| 4, twiddles in | 36 | 4 | 16 | 8 | 63 | 4.50 | 5.17 | 4.66 | 1.04 |
| 5, twiddles in | 69 | 13 | 20 | 10 | 125 | 8.62 | 9.25 | 8.86 | 1.03 |
| 7, twiddles in | 117 | 23 | 28 | 14 | 201 | 14.62 | 15.37 | 14.84 | 1.01 |
| 8, twiddles in | 96 | 8 | 32 | 16 | 188 | 12.00 | 12.75 | 12.11 | 1.01 |

Radix 16 is missing, as Stage A lost its cases ([stage-a.md](stage-a.md)). With twiddles all six
are within 4% of the floor, so in L1 they cost what their arithmetic costs. The small plain ones do
worse. Radix 4 is the worst: its arithmetic and its stores both need all of the loop's 4 cycles,
and nothing is left for a unit that falls behind.

**Out of L1 the arithmetic stops mattering.** Twiddles cost a radix-8 butterfly 62% more in L1
(12.75 cycles against 7.88) and 5% more from DRAM (22.78 against 21.63).

**The loop for strided data** is scalar, one butterfly a pass. Plain, it has the same 56
floating-point instructions for one butterfly, so 14.0 cycles; measured, 14.8.

### An instruction too many

A twiddle multiply needs x·c − y·d and x·d + y·c. The generator writes the first as
`__builtin_fma(x, c, -(y * d))`. The scalar loop has an instruction for the negated product,
`fnmul`. There is no vector one, so the vectorised loop spends an `fneg.2d` on it: 5 instructions
for each multiply, not 4. Written `__builtin_fma(-y, d, x * c)`, it compiles to `fmul.2d` and
`fmls.2d` with no `fneg`. That was checked by compiling both on their own; the codelets have not
been changed.

With twiddles, radix 8 has 8 such `fneg` in 96 floating-point instructions. Without them its floor
is 11 cycles, not 12. In radices 3, 5 and 7 the constants inside the butterfly bring more, and
`fneg` is a fifth of the arithmetic. The plain radix 8 has a smaller saving of another kind: each
of its 4 products by √½ is added once and subtracted once, and two fused operations would do for
the three.

**Neither is made, on purpose.** Both would change the last bits of the results, and the speed. All
six fits come from times of these codelets, and others would need Stage A and Stage B again. From
`model-v1` the codelets are frozen. After `freeze-end` this is the first thing to try for speed in
L1.

## 2. The stride cliff is the L1's 8 ways

A 128 KiB cache with 128-byte lines holds 1 024 lines. The sweep's `write` cases copy 65 536
elements, reading in order and writing at stride s. The inner loop takes 65 536 / s steps, and the
next one starts one element on, in mostly the same lines. If those lines are still in L1, the
stores are cheap.

Whether they are depends on where they land. Suppose the cache has 8 ways, so 128 sets. Address
bits 7 to 13 then pick the set, and lines 16 KiB apart share one. The table has every stride from
16 up, where each step is on a new line, by the most lines one inner loop puts in one set. `lines`
counts both arrays, the real parts and the imaginary parts; `in one set` counts one, as each starts
at its own random line. Cycles are per element, and the last column is the same sweep reading at
stride s:

| s | steps | lines | in one set | write | read |
|---|---|---|---|---|---|
| 257 | 256 | 512 | 3 | 4.53 | 4.66 |
| 24576 | 3 | 6 | 3 | 4.83 | 4.83 |
| 513 | 128 | 256 | 4 | 4.63 | 5.00 |
| 16385 | 4 | 8 | 4 | 4.85 | 5.55 |
| 16384 | 4 | 8 | 4 | 5.52 | 5.56 |
| 129 | 509 | 1018 | 5 | 4.91 | 5.84 |
| 12288 | 6 | 12 | 6 | 5.07 | 5.17 |
| 1025 | 64 | 128 | 8 | 4.85 | 5.89 |
| 8193 | 8 | 16 | 8 | 4.90 | 4.89 |
| 8192 | 8 | 16 | 8 | 4.97 | 5.08 |
| 48 | 1366 | 2732 | 11 | 7.77 | 5.83 |
| 96 | 683 | 1366 | 11 | 7.98 | 5.83 |
| 192 | 342 | 684 | 11 | 11.91 | 6.01 |
| 768 | 86 | 172 | 11 | 12.87 | 5.76 |
| 384 | 171 | 342 | 11 | 13.11 | 6.00 |
| 6144 | 11 | 22 | 11 | 14.79 | 5.28 |
| 1536 | 43 | 86 | 11 | 15.30 | 6.14 |
| 3072 | 22 | 44 | 11 | 16.42 | 5.97 |
| 65 | 1009 | 2018 | 16 | 7.30 | 5.61 |
| 2049 | 32 | 64 | 16 | 7.67 | 6.13 |
| 33 | 1986 | 3972 | 16 | 8.45 | 7.24 |
| 4097 | 16 | 32 | 16 | 9.07 | 6.33 |
| 4096 | 16 | 32 | 16 | 22.46 | 7.81 |
| 32 | 2048 | 4096 | 32 | 7.63 | 5.78 |
| 16 | 4096 | 8192 | 32 | 7.77 | 5.88 |
| 64 | 1024 | 2048 | 32 | 7.96 | 5.70 |
| 128 | 512 | 1024 | 32 | 12.77 | 6.18 |
| 256 | 256 | 512 | 32 | 14.18 | 5.93 |
| 512 | 128 | 256 | 32 | 17.97 | 6.50 |
| 1024 | 64 | 128 | 32 | 23.07 | 7.08 |
| 2048 | 32 | 64 | 32 | 25.26 | 7.87 |

- **Up to 8 lines in a set, a store costs 4.5 to 5.5 cycles. From 11 it costs 7.3 to 25.3.** No
  stride breaks the rule, so the sweep itself puts the cache's ways between 8 and 10. With 128 KiB
  and a power of two of sets, that is 8.
- **It is not the stride's size.** Stride 8 192 is cheap: its inner loop has only 8 steps. Stride
  4 096 has 16 and costs 4.5 times as much.
- **It is not only powers of two.** The strides 3·2ᵏ put 11 lines in a set and cost 12 to 16
  cycles from s = 192 on. One element more than a power of two is the cure at 129, 257, 513 and
  1 025, where the extra 8 bytes a step spread the lines over enough sets.
- **Strides 16 to 96** touch more than the L1's 1 024 lines, so they miss however the sets fall.
- **Reads barely show it**: 4.7 to 5.9 cycles up to 8 lines, 5.3 to 7.9 from 11. A likely reason is
  that the core can wait for many loads at once, while stores leave in order. Stage A does not test
  that.
- **One thing is not explained.** Strides 2 049 and 4 097 put 16 lines in a set, and cost 7.7 and
  9.1 cycles where 2 048 and 4 096 cost 25.3 and 22.5. They touch as many lines and as many pages.

128 sets of 128 bytes are 16 KiB, exactly a page. So the set comes from the part of an address that
translation leaves alone, and the core can look in L1 before the TLB answers.

### What keeps plans off it

Not the scratch adapter, as plan.md expected. The Stockham layout does. Each pass runs its inner
loop along a batch that is next to itself in memory on at least one side, and the planner checks
that of every plan ([composition.md](lowerings/composition.md) §5). The other side has a stride of
the radix, or a small product.

Counted with `fcp_explain` on the plans that the fit `b2_1` picks for the 160 train lengths:

| Plans whose innermost loop has | Of 160 |
|---|---|
| a stride of 16 elements or more | 2 (n = 524 288 and 663 552) |
| a stride the model calls a conflict | 0 |
| a stride of a page or more | 0 |
| a `to_scratch` adapter | 53 |

The planner offers `to_scratch` only for a source read through an index table, or in place
([b2.md](planners/b2.md) §4). All 53 plans are out of place, so there it copies a permuted input,
Rader's, into order once, before the first pass reads it.

### Where the model is rough

- `conflict` charges every element at a stride that is a multiple of 256 elements. The table says
  the number of steps matters too: 8 192 is charged and does not conflict, and 128, 192 and 384 do
  and are not charged. The 160 plans have no such loop either way.
- The model looks at the innermost loop only. A pass also reads its r inputs n / r elements apart.
  When that is a multiple of 2 048 elements they all share a set: 8 lines for radix 8, which just
  fit, and 16 for radix 16, which do not. By this section's rule such a radix-16 pass should be
  slow. Stage A has no case for it, so this is a guess, not a result.

## 3. No cliff at a page

A stride of 2 048 elements is 16 KiB, so every step of the inner loop is on a new page. plan.md
expected a jump there. The sweep over 2 097 152 elements is where it should show: at stride 2 049
the inner loop crosses about 2 048 pages, far more than the first-level TLB holds. Only the strides
one past a power of two are fair to compare, as the others conflict (§2):

| s | Bytes per step | Pages per inner loop | write | read |
|---|---|---|---|---|
| 1 025 | 8 200 | 2 048 | 18.28 | 8.46 |
| 2 049 | 16 392 | 2 048 | 21.84 | missing |
| 4 097 | 32 776 | 1 024 | 20.24 | 8.34 |
| 8 193 | 65 544 | 512 | 21.53 | missing |
| 16 385 | 131 080 | 256 | 21.36 | missing |

From half a page a step to a whole one, a write costs 3.6 cycles more. Beyond that it stays level.
Reads do not rise at all, on the one pair there is. That is no cliff.

**Why not.** 2 048 pages fit in a second-level TLB of 3 000. So no step has to walk the page
tables, and a first-level miss is a few cycles, which the core hides behind other work. A cliff
would need more than 47 MiB of strided data, and the sweep stops at 32.

**Where pages do show** is the pointer chase, one load at a time, each waiting for the last. The
nodes are 128 bytes, in random order:

| Nodes | Size (KiB) | Pages | Cycles per step |
|---|---|---|---|
| 512 | 64 | 4 | 3.2 |
| 724 | 90 | 6 | 3.1 |
| 1024 | 128 | 8 | 3.4 |
| 1448 | 181 | 12 | 18.2 |
| 2048 | 256 | 16 | 24.9 |
| 2896 | 362 | 23 | 25.4 |
| 4096 | 512 | 32 | 21.1 |
| 5793 | 724 | 46 | 21.6 |
| 8192 | 1024 | 64 | 21.4 |
| 11585 | 1448 | 91 | 23.3 |
| 16384 | 2048 | 128 | 21.5 |
| 23170 | 2896 | 182 | 30.4 |
| 32768 | 4096 | 256 | 30.7 |
| 46341 | 5792 | 363 | 40.1 |
| 65536 | 8192 | 512 | 31.1 |
| 92682 | 11585 | 725 | 51.1 |
| 131072 | 16384 | 1024 | 76.1 |
| 185364 | 23170 | 1449 | 136.7 |
| 262144 | 32768 | 2048 | 281.4 |
| 370728 | 46341 | 2897 | 370.3 |
| 524288 | 65536 | 4096 | 391.5 |

- The first jump, past 128 KiB, is the L1's size.
- The second is inside the L2: 21.5 cycles at 128 pages, 30.4 at 182. The M1's first-level TLB
  holds 160 pages, which is between the two. The step of 9 cycles is near the 6 published. Two
  sizes further on, 363 pages give 40 and 512 give 31, so a few cycles here are noise.
- From 16 MiB the L2 runs out and DRAM takes over. The second-level TLB should run out near 3 000
  pages, but there the chase already costs 370 cycles, and nothing separates a 26-cycle miss from
  the rest.

**What the model makes of it.** `tlb` charges each element at a stride of a page or more. Its
coefficient came out 0 in the Stage A prior and in all three B2 fits ([fit.md](fit.md)). That
agrees with the sweep, and no plan above has such a loop.

A clean test would chase one node per page, so that the pages grow and the lines hardly do. Stage A
has no such case. The answer would change no plan, so none is planned.

## 4. What `-fbounds-safety` costs

Status: **timed on 27 Dec 2026** (`results/dev/bounds-1`), at 16 train lengths.

CI's macOS part builds the core with Apple clang's `-fbounds-safety` and replays the C tests and the
fuzz corpus on it ([guarantee.md](guarantee.md)). There every access through a pointer is checked
against the length that `include/fcp/annot.h` gives it, and a failed check stops the program. The
release build does without, because the loader has already checked the plan. This is what
the second line of defence would cost.

**What is compared.** `fcp_core_checked` has the sources and flags of the release core, with
`-fbounds-safety` added and its functions renamed (`bench/CMakeLists.txt`). So both cores are in one
program, and are timed in the same shuffled rounds. The plans are `b2_1`'s at the 16 train lengths
of E1's rehearsal ([rehearsals.md](rehearsals.md) §2). Four things are timed at each: the plan's run
and its load, on each core. The two cores give the same bits, and the checked one stops at a read
outside IN (`tests/bounds_test.cpp`).

**What to expect: the loss of the vector loops, not only the checks.** The release build's two
archives hold:

| Core | Instructions | Traps | Two-wide floating-point instructions |
|---|---|---|---|
| release | 58 195 | 0 | 5 676 |
| with `-fbounds-safety` | 92 415 | 100 | 0 |

Each check is an exit from the loop to a trap. The compiler does not vectorise a loop with more than
one early exit, and says so for all 66 codelet loops that ask for it. So where the release core's
loop does two butterflies at a time, this one does one, and checks every access as well.

**The session** is `fcp_stageb`'s ([stage-b.md](stage-b.md) §2), 11 rounds a length:

```
mkdir results/dev/bounds-1
build/release/bench/fcp_stageb --plans bench/bounds_plans.tsv --out results/dev/bounds-1 \
    --max-load15 1.5
python3 -I tools/arch_notes.py bounds results/dev/bounds-1/cells.tsv
```

The last line prints this table. "With checks" is the checked core's time over the release core's:

| N | Run (ns) | with checks | Load (ns) | with checks | Load / run |
|---|---|---|---|---|---|
| 26 | 202 | 2.44 | 888 | 2.12 | 4.39 |
| 72 | 111 | 4.01 | 280 | 3.07 | 2.51 |
| 127 | 943 | 2.98 | 1425 | 3.16 | 1.51 |
| 245 | 427 | 3.35 | 311 | 4.97 | 0.73 |
| 500 | 987 | 3.77 | 432 | 6.75 | 0.44 |
| 839 | 11685 | 3.39 | 4060 | 7.38 | 0.35 |
| 1621 | 14625 | 3.13 | 5997 | 5.74 | 0.41 |
| 3181 | 47042 | 3.36 | 13932 | 7.19 | 0.30 |
| 7149 | 115917 | 2.96 | 21766 | 4.95 | 0.19 |
| 16384 | 58958 | 3.57 | 5038 | 13.85 | 0.09 |
| 30161 | 567833 | 3.21 | 106917 | 6.60 | 0.19 |
| 54880 | 171833 | 3.60 | 15969 | 14.74 | 0.09 |
| 121501 | 1608667 | 2.77 | 391542 | 4.41 | 0.24 |
| 235298 | 931833 | 3.38 | 71521 | 14.04 | 0.08 |
| 465761 | 14822125 | 2.58 | 2068625 | 5.12 | 0.14 |
| 966056 | 29814000 | 2.00 | 5607125 | 2.21 | 0.19 |
| geometric mean | | 3.11 | | 5.62 | 0.34 |

- **A run takes 3.1 times as long**, from 2.0 at N = 966056 to 4.0 at N = 72. It executes 3.9 times
  the instructions.
- **A load takes 5.6 times as long**, from 2.1 to 14.7. The three largest ratios are at 16384, 54880
  and 235298, where the release core's load is cheapest beside a run. Why they are so large was not
  looked into.
- **In the release build, a load costs 0.34 of one run** in the geometric mean, and under a tenth at
  those three lengths. A plan is loaded once, however often it runs, so checking it first is far
  cheaper than checking every access.

All 64 plans were timed in 11 rounds each, with none missing and no batch still flagged. The
session took three minutes.

## What these notes do not show

- They are one run on one Mac, with no intervals.
- The instruction counts belong to the compiler that built the library. Another one may differ.
- The floors of §1 are floors. That the loops come so close to them says the count of units is
  right, not that every cycle is understood.
- The M4's own unit counts and TLB sizes are in Apple's CPU optimisation guide, which needs a
  developer account and was not read.

## Sources

1. D. Johnson, *Firestorm overview*, <https://dougallj.github.io/applecpu/firestorm.html>: four
   floating-point and vector units, four load and store units, one instruction each a cycle.
2. 7-cpu, *Apple M1*, <https://7-cpu.com/cpu/Apple_M1.html>: the two TLBs with 16 KiB pages, 160
   entries and 3K, and what a miss costs.
