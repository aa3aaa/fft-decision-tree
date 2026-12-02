# The context test: a codelet in its parent against unit strides

`docs/plan.md`'s M2 row asks for a "context matters" test: a codelet at stride 1 against the strides
it has inside a plan. `fcp_context` (`bench/context.hpp`) is that test. This page fixes what it
measures and reports before any run. **It has not been run.** It is exploratory (`docs/prereg.md`
§6): it has no pass or fail, its times are never used as T for any N, and no Stage A grid is drawn
from them.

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

Run K (1 to 9) uses the seed `0x4643504354585431` + K − 1. A run has 616 probes and 23,312 batches
before any re-run. From clock-diag-2's batches that is an estimated 42 to 46 minutes.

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
- One parent's blobs stay in memory while it is timed, as in `fcp_aa`; §3 reads them from files.

## Choices for the author before the first run
The code has these defaults.
1. Radix 8 is not timed. The prereg lets the test time it at in-parent strides, and N = 8 is a test
   length, so its unit side is left out; `--radix8-unit` times both sides and is recorded.
2. The unit baseline is the one above, with the same limit of 1024 elements for every radix.
3. The parents are the 69, with `planner::plan`'s plans.
4. 31 rounds, so that T is §3's T.
5. One twin per parent.
6. The run of record is the first launch that reaches its first parent, whatever it shows. If more
   than 25% of the timed passes are missing, `summary.tsv` says `incomplete 1`, and a second run
   (`--run 2`) needs the author's word. Both are committed.
7. This page is on GitHub before any run.
8. First passes have no third candidate that would split the code path from the memory effect.
