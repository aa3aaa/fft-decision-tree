# The M4 gate: the analysis of S1 to S3

Status: **the first piece of PR E of M4**, built early because it depends on nothing else. It
computes the gate of `docs/prereg.md` §5 from a table of times, and the CI fixtures of §5 check it.
`fcp_read` makes that table from the slot ledgers ([reader.md](reader.md)), for S1 to S3 and, for
test-B's confirmation (§6), for T1 to T3.

- Code:
  - `analysis/gate.*` and `fcp_gate`: the gate, with `analysis/table.*` (shared with the outcomes of
    §6);
  - `analysis/bootstrap.py`: the separate stdlib Python bootstrap;
  - `analysis/gen_fixtures.py`: the fixtures' generator.
- Fixtures: `results/fixture/`.
- Tests: `tests/gate_test.cpp`, and the six ctest tests named `gate_fixture*`.

Everything under `analysis/` is frozen at `model-v1` (`docs/prereg.md` §2).

## 1. Input: the times table

The gate reads one row per (n, session):
- n, its class and the session: S1, S2 or S3, or T1, T2 or T3, never both sets in one table;
- T in ns for the seven candidates `b1fit_1..3` (B1′-fit_f), `b2_1..3` (B2_f) and `twin`, or `NA`
  where the cell is missing.

An optional second table lists the lengths excluded before the gate, each with its reason. The
reason is one of:
- an accuracy failure of B1′-fit_1..3 or B2_1..3 in `accuracy-model-v1.tsv` (§4);
- a planner with no plan at that length.

**The gate set 𝒩** is the lengths whose seven cells are present in all three sessions and that are
not excluded. Every other length is reported by reason, with ln T_s(B1′-fit_1) − ln T_s(B2_1) in
each session where both are present, as §5 asks.

## 2. The statistics

With all logs natural, and s and f from 1 to 3:
- r_{N,s,f} = ln T_s(B1′-fit_f) − ln T_s(B2_f);
- a_{N,s} = ln T_s(twin) − ln T_s(B2_1);
- D_{f,s} = the mean of r over 𝒩;
- M_s = the mean of |a| over 𝒩;
- Δ_{f,s} = D_{f,s} − M_s.

**The bootstrap** follows §5 word for word:
1. SplitMix64 starts at 'FCPBSTR1' (`0x4643504253545231`) and makes 10 000 replicates.
2. In each replicate, for each class in the order pow2, smooth, coprime, prime_smooth,
   prime_rough, large_pf, it draws n_c indices with `below(n_c)` into that class's members of 𝒩,
   sorted by n.
3. All nine Δ are computed on that one resample.
4. With each Δ's values sorted ascending:
   - the 500th value is the one-sided 95% lower bound;
   - the 9 501st is the upper bound;
   - the 250th and 9 751st give the two-sided interval.

**Verdict.** The gate passes if all nine lower bounds are above 0 (strictly). An empty 𝒩 does not
pass.

**Same doubles in C++ and Python.** Every mean is a sum taken in the order the rows (or draws)
come, divided by their number. The point values take 𝒩 in class order, ascending n. The analysis
is compiled with `-ffp-contract=off`. So the stdlib Python bootstrap gets the same doubles.
`fcp_gate --ra` and `bootstrap.py --ra` print identical text on fixture 3. CI requires only a
relative 1e-12, as §5 says.

## 3. The fixtures

`analysis/gen_fixtures.py` writes the three files deterministically (SplitMix64 'FCPFIXT1').
- Their 150 lengths are 10⁷ + k, so none is a length of `lengths.tsv`.
- The classes have 10, 28, 28, 28, 28 and 28 lengths.
- No time in them was measured.
- The generator uses only +, −, × and ÷ of doubles, with no libm call, so it writes the same bytes on
  every platform.
- `--check` proves that the committed files are what the generator writes.

| Fixture | What it holds | Result |
|---|---|---|
| `gate-shared.tsv` | B1′-fit_f and B2_f share every plan, so their T are equal and r = 0 exactly; the twin is off by up to 1% | Δ = −M ≈ −0.005 in all nine conditions, lower bounds −0.0051 to −0.0054: **the gate fails**, as §5 requires |
| `gate-planted.tsv` | r within 0.015 of 0.1, \|a\| under 0.01; three lengths miss the twin in one session | 𝒩 = 147, three left out ("missing in S1/S2/S3"); Δ ≈ 0.095, every lower bound above 0.093: **the gate passes** |
| `gate-bootstrap.tsv` | r and a for 150 lengths, with class-dependent shifts and a 5% heavy tail | `fcp_gate --ra` and `bootstrap.py` agree on all 36 values, bit for bit |

The ctest tests:
- `gate_fixture_shared_plans_fail` and `gate_fixture_planted_effect_passes` run `fcp_gate --expect`;
- `gate_fixture_shared_plans_pass_no_condition` and `gate_fixture_planted_effect_is_no_null_control`
  run `--expect none` (§6), which the first must meet and the second must not;
- `gate_fixture_bootstrap_matches_python` runs `bootstrap.py --check`, which runs `fcp_gate`;
- `gate_fixtures_are_generated` runs the generator's `--check`.

## 4. Tests

`tests/gate_test.cpp` (5 tests):
- constant rows give their values;
- one condition at Δ = 0 fails the gate with the other eight passing, and so does an empty 𝒩;
- the bootstrap, written out again for 40 replicates, gives the same sorted values at the same
  ranks;
- the gate set: ordering, the reasons for leaving out, r1, and refusals;
- parsing and the report.

## 5. Not yet

- **The null control's place in the freeze** (§6). It ran on 21 Dec 2026, and no condition passed.
  Its session, tables and report are not under `results/prereg/` yet.
- **The secondary outcomes of §6** (G, regret, τ_b, the sign tests) are in [outcomes.md](outcomes.md).
  `fcp_gate --above-64` gives the gate statistics with N ≤ 64 removed, which §6 reports, and
  `--without` test-B's without N = 8 or without deviation 10's 18 lengths.

## 6. The null control

§5 runs the gate code on one train session in which a second copy of each B2_f's plan plays
B1′-fit_f. Every r is then A/A, and none of the nine conditions may pass.

- **The session** is a rehearsal of S1 on a list of its own, `fcp_slotlist --null-control`'s
  ([slot.md](slot.md) §8). Each length has `b2_1..3` and `copy_1..3`, where `copy_f` is B2_f's plan
  again. `fcp_slot` gives plans with the same bytes one candidate, but never a copy: it is loaded,
  placed and probed on its own, as B1′-fit_f is. With the twin, a length has five to seven
  candidates.
- **Its tables** come from `fcp_read --null-control`, which checks the attempt against its ledger
  and puts each `copy_f` in `b1fit_f`'s column. No other command takes its list, and this one takes
  no other.
- **The commands**, with the 160 train lengths, one a line, in `TRAIN`:

  ```
  fcp_slotlist --null-control --rehearsal --out results/dev/rehearsal-lists/null-control.tsv \
      --lengths TRAIN --b2_1 results/dev/stage-b-fits/b2_1.txt ... --b2_3 ...
  fcp_launch --rehearsal --series null1 --slot S1 --records DIR --max-load15 1.5 \
      --list results/dev/rehearsal-lists/null-control.tsv
  fcp_read --null-control --list results/dev/rehearsal-lists/null-control.tsv --out OUT \
      DIR/S1-K
  fcp_gate --times OUT/gate-times.tsv --expect none
  ```

  The session, its tables and the gate's report are committed under `results/prereg/` before
  `model-v1` (§2).
- **The result: 0 of 9.** The session ran on 21 Dec 2026 over all 160 train lengths (attempt S1-2,
  in `results/prereg/rehearsal/null1/`). Its tables and the gate's report are in
  `results/prereg/null-control/`. None is missing, so the gate set is all 160. D is 0.0005 to
  0.0006 for the three fits, against a floor M of 0.0036. Every lower bound of Δ is about −0.004,
  and every two-sided interval lies below 0.
- **A test** runs a made-up session through all of it. With copies as fast as their plans, no
  condition passes. With copies 10% slower, all nine do, so the copies are what r is made of.

**A reading: nine conditions from one session.**

§5 runs the null control on "one train session" and says "none of the 9 conditions may pass", but
one session gives only three, f = 1 to 3. Settled on 19 Dec 2026, by the review that
[outcomes.md](outcomes.md) §9 describes:
- **The one session is read three times**, as S1, S2 and S3. The gate code drops a length missing
  from any session, so a session read once leaves an empty gate set and tests nothing.
- **Each of the nine is tested by itself:** `fcp_gate --expect none` asks for a gate set that is not
  empty and no lower bound above 0. `--expect fail` would not do: it says only that not all nine
  pass, and the reviewers made a table where six do.
- The nine conditions then hold three distinct values, and three equal sessions cannot show a bug
  that mixes sessions up. The tests of §4 use sessions that differ.
