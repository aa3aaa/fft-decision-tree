# The vDSP wrapper

Status: **a piece of PR D of M4**. It is the vDSP row of `docs/plan.md` §3 (Baselines): Accelerate's
complex DFT in double precision, a descriptive column only. `model-v1` freezes it with the planners
(`docs/prereg.md` §2), and E1–E3 and T1–T3 time it for every test N it accepts. The rule that picks
its entry point is in §4. Its train timing ran on 21 Dec 2026, and gives the DFT routine.

- Code: `bench/vdsp.hpp`, `bench/vdsp.cpp` (`fcp_vdsp_lib`, macOS only, links Accelerate).
- Tests: `tests/vdsp_test.cpp` (`fcp_vdsp_tests`); the `vdsp:` lines of `fcp_stageb`'s list in
  `tests/stageb_test.cpp`.

Nothing here times anything. The tests run vDSP on train lengths only, each through
`require_non_test`.

## 1. The transform

Split re/im arrays, out of place, unscaled: y[k] = Σ_j x[j] e^(∓2πi jk/N), forward (−) or inverse
(+). This is the layout and the convention of the plans it is compared with. vDSP has two entry
points for it:

| Entry | Setup, then call | Lengths it takes |
|---|---|---|
| `dft` | `vDSP_DFT_zop_CreateSetupD`, `vDSP_DFT_ExecuteD` | by its header, 2^k, and f·2^k for f = 3, 5, 15 with k ≥ 3 |
| `fft` | `vDSP_create_fftsetupD` (radix 2), `vDSP_fft_zopD` | powers of two |

- `accepts(n, e)` asks vDSP itself: it makes the setup, notes whether one came back, and destroys
  it.
- `transform(n, e, inverse)` owns one setup. It refuses a length vDSP does not take, and leaves its
  input unchanged.

## 2. As a harness candidate

`vdsp_factory(n, e)` builds forward instances the way `plan_factory` does:
- **Buffers.** Each `make()` places in_re, in_im, out_re and out_im, in that order, at 128 B-aligned
  offsets drawn from the session RNG. That is one draw each, as for a plan with no work buffers.
- **Input.** It is the fixed input of length N (`fill_input`, from 'FCPINPUT' ^ N).
- **Setup.** Each `make()` makes a vDSP setup, and `release()` destroys it with the buffers, just as
  each plan instance loads its blob into a fresh arena.
- **Layout.** It lists the four buffers and their slots. It has no arena, and vDSP's setup is not in
  it.

`plan_instance`'s placement and input fill are now the public `place_buffer` and `fill_input`,
unchanged, so plans and vDSP draw and fill the same way. `fcp_bench_tests` still pass.

## 3. On the train lengths

Of the 160 train lengths, the DFT routine takes 10, exactly as its header says: 16, 64, 192, 240,
256, 1024, 16384, 65536, 524288 and 1048576. The FFT routine takes the 8 powers of two among them.
The tests pin both lists.

The error is taken on §4's four inputs and reference, forward: the naive double-double sum up to
16384, the double-double FFT above. It is at most 4.7·10⁻¹⁶ (at 1 048 576). The two entry points
give the same error at every power of two. Their outputs are bit for bit the same there, in both
directions, so they appear to share one transform.

| N | 16 | 64 | 192 | 240 | 256 | 1024 | 16384 | 65536 | 524288 | 1048576 |
|---|---|---|---|---|---|---|---|---|---|---|
| error (×10⁻¹⁶) | 1.0 | 2.6 | 3.4 | 3.3 | 2.4 | 2.9 | 3.5 | 3.9 | 4.4 | 4.7 |

The tests hold the error below 10⁻¹³ for both entries in both directions, up to 65536. vDSP has no
§4 bound of its own, so that limit only tells a transform from a wrong one. Flipping either entry
point's direction fails the test at every length and direction it runs that entry on.

## 4. The entry-point rule

- **The rule's place.** §2 of the prereg fixes it at `model-v1` from train timings, and plan §3
  says "the faster of the DFT and FFT entry points". Only powers of two have a choice; every other
  length takes the DFT routine. The train lengths give 8 powers of two to time both on.
  - **The rule:** one entry point for every power of two, the one with the lower sum of ln T over
    the 8. A length where either has no T is left out of both sums. A tie goes to the DFT routine.
  - **Why this form.** It is one bit, with nothing to extrapolate, and the sum of ln T is the scale
    on which vDSP's regret is reported. The two routines give the same bits (§3), so they differ in
    call overhead at most, which shows at small N.
  - **What it replaced.** The first proposal counted at how many of the 8 each was faster. Noise at
    the large N, where the two are equal, could then outvote a real difference at the small ones: in
    a model with a 3 ns difference and 1% noise it chose right 71% of the time, and the sum 100%. A
    threshold (the FFT routine from 2^t up) fits a cut to noise when there is none.
  - Settled on 19 Dec 2026, by the review that [outcomes.md](outcomes.md) §9 describes.
- **The timing that fixes it** is `fcp_stageb`'s session over `bench/vdsp_rule_plans.tsv`: both
  entry points at each of the 8 train powers of two, as `vdsp:dft` and `vdsp:fft` lines
  ([stage-b.md](stage-b.md) §2). The session is Stage B's: preflight, sentinel and 11 shuffled
  rounds per length. Its `cells.tsv` gives T for each entry at each length, which the rule
  reads.

  ```
  mkdir results/dev/vdsp-rule-1
  build/release/bench/fcp_stageb --plans bench/vdsp_rule_plans.tsv --out results/dev/vdsp-rule-1 \
      --max-load15 1.5
  ```
- **The result: the DFT routine** (`--vdsp dft`). The session ran on 21 Dec 2026, and its files are
  in `results/dev/vdsp-rule-1/`. The sum of ln T over the 8 lengths is 72.494 for the DFT routine
  and 72.825 for the FFT routine, so the FFT routine is 4.2% slower in the geometric mean.

  | N | 16 | 64 | 256 | 1024 | 16384 | 65536 | 524288 | 1048576 |
  |---|---|---|---|---|---|---|---|---|
  | FFT over DFT | 1.209 | 1.024 | 1.013 | 1.040 | 1.021 | 0.989 | 1.029 | 1.026 |

  Every plan was timed, and no batch was still flagged after its re-runs. Length 64's first try was
  lost, and it was timed again after a wait of 27 minutes for a quiet Mac.
- **The error column** that plan §3 gives vDSP comes from `fcp_vdsp_accuracy`, at step 2 of the
  model freeze ([freeze.md](freeze.md) §2): for each test length that vDSP takes, the entry point
  and the largest error over §4's four inputs. It is a file beside the accuracy file, not part of
  it: vDSP has no plan bytes to list and no bound to pass. `--rehearsal` runs it on train lengths.
  It ran on 26 Dec 2026 (`results/prereg/vdsp-accuracy.tsv`): the DFT routine takes 13 of the 238
  test lengths, with errors from 1.2·10⁻¹⁶ (N = 8) to 5.9·10⁻¹⁶ (N = 122880).
- **Plan §3's list of lengths** (24, 48, 80, 240, 3072, 5120, 15360 accepted; 1000, 17, 112
  rejected) is not the pre-registered split: in `results/prereg/lengths.tsv`, 240 is a train length
  and 24, 48 and 80 are not listed. The wrapper asks vDSP, so it does not use the list.
