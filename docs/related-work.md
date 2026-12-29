# Related work

What this project takes from earlier work, and where it differs. The sources were read on 29 Dec
2026, some only in part, as the table at the end says. **This page claims no speed for this
project:** its evaluation has no result yet ([README](../README.md)), and does not measure FFTW or
SPIRAL.

## FFTW: the planner and wisdom

FFTW splits a transform by rules into smaller ones, times candidate plans and keeps the fastest.
Generated straight-line code, its codelets, solves the smallest [1]. This project takes from it the
planner apart from the executor, generated codelets, and dynamic programming (DP).

- **Cost without timing.** FFTW's estimate mode only counts floating-point operations and extra
  loads and stores. In the paper's test, on powers of two on one machine, its plans lost 20% of the
  speed in the median and 72% at worst [1, §V-B]. This project asks how far a richer cost can go: B2
  adds memory, strides, re-indexing and twiddles to the arithmetic and dispatch of B1′-fit, and its
  gate is to beat B1′-fit ([prereg.md](prereg.md) §5).
- **Context.** FFTW's DP solves each sub-problem on its own, which the paper says can miss the
  fastest plan, as speed depends on context [1, §IV-E]. The state of B2's DP is a node's whole
  context ([planners/b2.md](planners/b2.md) §4). So it is exact for the model, though not for the
  machine. B2⁻ leaves the context out, to measure what it is worth.
- **Wisdom** saves the planner's results to a file [2]: for each problem a hash and the solver that
  made its plan, which then builds the plan again [1, §IV-E]. The manual warns of slow plans from
  another machine's or build's wisdom [3], and says nothing there of a hostile file. Here the plan
  itself is saved, a blob of ops, strides and tables that the core runs as it is. A bad one could
  name any address, so `fcp_load` checks it first ([format.md](format.md) §6).

## SPIRAL

SPIRAL writes a transform as a formula of matrix factors, compiles it to C or Fortran, and searches
for the fastest by run time or by a model [4], with learning as well [5]. Here nothing is compiled
for a length: a plan is data that joins codelets fixed when the core is built. That gives up code
made for one length, and in return a small checker can judge a plan before it runs.

## Cost models for planning

- **Learned.** Regression trees trained at N = 2^16 alone predict each node's time from sizes and
  strides, and a formula's time is the sum. From 2^12 to 2^18 the mean error was 5% to 19% [6,
  §3.5]. Of the sources read, this is the closest to this project: costs add over nodes, and are
  judged at sizes not trained on.
- **Analytical.** A model of the memory system, with TLBs, physically addressed caches and
  prefetching, took the place of timing in the search at little cost in speed [7].
- **Here** the cost is linear in 41 coefficients, none negative, pulled toward microbenchmarks and
  fitted to the times of whole plans ([fit.md](fit.md) §3). A sum over ops lets the DP find the
  model's exact minimum. Its view of the caches is coarser than that of [7].
- **The test here is fixed in advance.** The lengths, primes among them, were split into train and
  test before the harness timed anything, and the rule for a pass was fixed then too
  ([prereg.md](prereg.md) §1, §5).

## vDSP

Apple's complex DFT takes N = f·2^n with f = 1, 3, 5 or 15 and n ≥ 3, and gives no setup for another
length [8]. This project takes its split real and imaginary arrays ([format.md](format.md) §1), and
plans any length up to 2^20. In the evaluation vDSP is a column for reference, not a rival
([vdsp.md](vdsp.md)).

## Verified loaders: the eBPF verifier

Linux checks an untrusted eBPF program before it runs. As documented, one pass refuses loops, and
the next walks every path with the kind and range of each register's value. It refuses an access out
of bounds, and a read of a register or stack slot that nothing has written [9]. The run then does
without costly checks [10, §2]. This project takes both ideas: check once, then run with no check on
each access; and refuse a read of memory that no op has written (rule I1).

- **A plan is much less than a program.** It has ops with fixed loops and strides, and no branches,
  registers or pointers. So there are no paths to walk: the loader compares each op's largest index
  with its buffer ([guarantee.md](guarantee.md)). The price is that a plan can express little but an
  FFT.
- **Verifiers have bugs too.** A check of the kernel's range analysis, made from its C code over 16
  versions, found bugs in older ones and none in 5.13 to 5.19 [11]. Here CBMC proves the
  executor's accesses for every op the loader accepts, but in parts fitted together by hand, with
  two steps read, and the loader's own accesses only for blobs of up to 224 bytes
  ([known-gaps.md](known-gaps.md)).

## Sources

| | Source | Read |
|---|---|---|
| 1 | [*The Design and Implementation of FFTW3*](https://www.fftw.org/fftw-paper-ieee.pdf), Proc. IEEE 93(2), 2005 | §I, §II, §IV-D to §VI |
| 2 | FFTW manual, [Words of Wisdom](https://www.fftw.org/fftw3_doc/Words-of-Wisdom_002dSaving-Plans.html) | all |
| 3 | FFTW manual, [Caveats in Using Wisdom](https://www.fftw.org/fftw3_doc/Caveats-in-Using-Wisdom.html) | all |
| 4 | [*SPL: A Language and Compiler for DSP Algorithms*](https://doi.org/10.1145/378795.378860), PLDI 2001 | §1, §2 |
| 5 | [*SPIRAL: Code Generation for DSP Transforms*](https://doi.org/10.1109/JPROC.2004.840306), Proc. IEEE 93(2), 2005 | abstract |
| 6 | [*Learning to Construct Fast Signal Processing Implementations*](https://www.jmlr.org/papers/v3/singer02a.html), JMLR 3, 2002 | §1, parts of §3 and §4 |
| 7 | [*Automatic Tuning of Discrete Fourier Transforms Driven by Analytical Modeling*](https://doi.org/10.1109/PACT.2009.11), PACT 2009 | abstract |
| 8 | Apple, [`vDSP_DFT_zop_CreateSetupD`](https://developer.apple.com/documentation/accelerate/vdsp_dft_zop_createsetupd) | all |
| 9 | Linux kernel, [eBPF verifier](https://docs.kernel.org/bpf/verifier.html) | all |
| 10 | [*Simple and Precise Static Analysis of Untrusted Linux Kernel Extensions*](https://doi.org/10.1145/3314221.3314590), PLDI 2019 | §1, §2 |
| 11 | [*Verifying the Verifier: eBPF Range Analysis Verification*](https://doi.org/10.1007/978-3-031-37709-9_12), CAV 2023 | abstract; the versions are from [the talk's page](https://lpc.events/event/17/contributions/1590/) |
