# Stage B's sample: the seeds' plan lists

Stage B's training sample ([../fit.md](../fit.md) §4) is, for each train length, its top 16 and,
for each of the three fit seeds, 6 random plans ([random-plans.md](random-plans.md)) and 10
neighbours ([neighbours.md](neighbours.md)). `planner/sample.hpp` draws a length's sample and
`fcp_sample` writes it as four plan lists. It times nothing and reads no model: the top 16 come
from `fcp_top16`'s list ([top-plans.md](top-plans.md)).

```
fcp_sample --top16 FILE --out DIR
```

## 1. What it writes

FILE is `fcp_top16`'s list: 16 plans of every length, each a train length. In DIR, which must hold
none of them already, the tool writes four plan lists in `fcp_stageb`'s format
([../stage-b.md](../stage-b.md) §2):
- **`seed1.tsv`, `seed2.tsv`, `seed3.tsv`:** each seed's 32 plans of every length, in order: the
  top 16 (`t01` to `t16`), its random plans, then its neighbours. `fcp_fit --seed F` reads seed
  F's list.
- **`union.tsv`:** the plans of the three lists, each once, which `fcp_stageb` times: the top 16,
  then each seed's random plans and neighbours in seed order, skipping an id already listed.

All four are written or none, and never over an existing file. A line per length and seed goes
to standard output: the draws of the random plans and of the neighbours, how many of each were
drawn again for having no plan or for a repeat, the places left empty, the plans shared between
seeds, and the seconds taken.

## 2. The draw at a length

For each seed f in turn, one generator, SplitMix64 started at the seed XOR (n << 8) (U1), draws
the random plans with the top 16 taken, then the neighbours with the top 16 and those random plans
taken. Then U4 runs over each seed's random plans and neighbours together: a plan that a lower
seed drew too takes that seed's id, which may be of the other kind: in the tests at 16, a random
plan of seed 2 takes the id of a neighbour of seed 1. A seed's own plans all differ (U3), and one plan has one id,
so the union never holds two plans with the same bytes, which `fcp_stageb` refuses. With no plan
shared the union has 64 plans at a length, `fcp_stageb`'s cap.

## 3. The lists of record

On 15 Dec the release build of this change ran `fcp_sample --top16
results/dev/stage-b-top16/top16.tsv` on θ0's top 16 ([top-plans.md](top-plans.md) §5). The
four lists and the tool's standard output (`run.tsv`) are in `results/dev/stage-b-sample`, as
written:
- **every place filled** at all 160 train lengths, for all three seeds: 2 880 random plans from
  3 557 draws (586 with no plan, 91 repeats) and 4 800 neighbours from 5 969 draws (23 with no
  plan, 1 146 repeats);
- **110 plans shared** between seeds at 44 lengths, so the union holds 10 130 plans: 64 at 116
  lengths and fewer, down to 49, at the other 44;
- **542 s** in all, the slowest length 785 033 at about a minute, with a peak of 2.0 GB;
- each seed's random plans and neighbours are those of the scratch run in
  [neighbours.md](neighbours.md) §3, line for line.

These lists are the sample `fcp_stageb` times and `fcp_fit` fits. They were committed before any
of Stage B was timed.

## 4. Tests

`tests/sample_test.cpp` (`fcp_sample_tests`), with B1′'s 16 best plans standing in for the top
16, at the train lengths 16, 1024 and 1237:
- each seed's list is the top 16, then the random plans and neighbours drawn straight from the
  seed's generator, with the ids U4 gives them;
- no id names two plans, no two plans of a list or of the union are alike, every id of the three
  lists is in the union once, and the union has 64 plans less those shared;
- the draw is deterministic, and at 16, which has 106 trees, the seeds share plans;
- refusals: other than 16 top plans, an id twice, a top plan of another length, a seed outside
  1 to 3.
