# Stage B's random plans

Each seed of Stage B's sample takes 6 random plans at every train length, out of place
([../fit.md](../fit.md) §4). `planner/random_plans.hpp` draws them. It times nothing and reads no
model, and the tests check it against a simulation over every tree of small lengths. The rules
below are proposals of 9 Dec for the author to confirm; each is a line of code.

## 1. The rule

1. **U1, the generator.** For seed f (FCPFIT01 to FCPFIT03) and length n, SplitMix64 starts at the
   seed XOR (n << 8). A length's draws then depend on neither the other lengths nor the folds'
   generator, which starts at the seed itself ([../fit.md](../fit.md) §3). With one start for every
   length, as the audit has, every length would draw from the same words. The shift matters: the
   three seeds differ only in their last two bits, so the seed XOR n would start two seeds alike
   at 13 pairs of train lengths that differ there, such as seed 1 at 16 and seed 2 at 19. Shifted,
   every seed and length up to 2^20 starts apart, and never at a seed (a test checks both).
2. **U2, the draw.** Each draw takes a root kind first, uniformly among the kinds 1 to 7 that have
   trees of n (the audit's strata, [audit.md](audit.md)). It then takes a uniform tree of that
   kind, `first_rank(n, false, k) + uniform_below(count(n, false, k))`, by the plan space's draw
   ([plan-space.md](plan-space.md) §4). A tree with no plan in format v1 is drawn again.
3. **U3, repeats.** A tree whose plan has the bytes of a plan already in the seed's sample (its top
   16 and the earlier places) is drawn again. Plans are compared by a 64-bit FNV-1a hash of their
   bytes, and in full when two hashes match. A place that takes 1 000 draws without a usable plan
   stays empty, and so do the places after it. At every length up to 256 that was checked (4, 5,
   6, 8, 9, 10, 12, 16, 27, 64 and 256), each tree lowers to its own bytes, so a repeat is in
   practice the same tree drawn again; bytes are compared because `fcp_stageb` refuses two plans
   with the same bytes.
4. **U4, other seeds.** A plan that a lower seed drew too keeps that seed's id (`shared_ids`), so
   the list `fcp_stageb` times holds it once and `fcp_fit` finds it under one id in both seeds'
   lists. Ids are `f1u01` to `f3u06`.

U3 and U4 cover the top 16 and the random plans. The neighbours, still to come, are drawn after
the random plans and will need both: a neighbour must differ from the seed's random plans too, and
U4 must then run over the random plans and the neighbours together, or the union list could hold
one plan's bytes under two ids, which `fcp_stageb` refuses.

The draw needs the seed's top 16 for U3, so its real run waits for θ0, as `fcp_top16` does.

## 2. Why the root's kind comes first

fit.md first wrote the draw as a tree of the whole space, `at(n, false, uniform_below(count(n,
false)))`. At 27 of the 160 train lengths, all prime_rough or large_pf, none of 2 000 such draws
had a plan, and at 3 more under 5% did. Nested Rader trees fill almost all of those spaces, and
each nesting level adds tables until the plan passes format v1's caps. Drawn that way, those
lengths would get no random plans.

Drawn by kind at the 30 worst lengths (300 draws per kind and length):
- **Rader (b) and Bluestein** had a plan in 14 692 of 14 700 draws;
- **Rader (a)** in at most 15 of 300, and at most 2 of 300 at all but one length (22273);
- **Cooley-Tukey and Good-Thomas** at the large_pf lengths in none: a child with the large prime
  factor is a nested Rader tree.

So at those lengths the random plans have Rader (b) or Bluestein roots, and now and then Rader
(a).

This reads `docs/plan.md` §3, "20% uniformly random plans", the way the plan words its audit sample
in §4: "uniformly random valid plans …, stratified by top-level algorithm". Each plan is uniform
within its root's kind, and the kinds come up alike; it is not uniform over all plans, which at 27
lengths would give none. The audit deals its kinds in turn and draws without replacement
([audit.md](audit.md)); the random plans draw a kind at random each time. The author decides
whether this reading stands.

## 3. Sizes

A random plan's bytes hold its tables, and at large lengths they are large: about 40 MB per plan
at 101833 and 360 to 450 MB near 2^20, mostly Bluestein roots there. So the draw keeps a hash and a
size per plan, never the bytes. A full compare, on a hash match, lowers one plan and then the
other, so it holds two plans' bytes at once.

`fcp_stageb`'s duplicate check ([../stage-b.md](../stage-b.md) §2) keeps every plan's bytes of a
length at once. With such plans in a list it would need several GB at the largest lengths, so it
has to compare hashes in the same way before Stage B times the sample.

## 4. A run with a stand-in top 16

The top 16 of PR 68's trial run (θ with every coefficient 1, `fcp_top16`) stood in for each
seed's taken plans. Release build, by kind, U1 as above, three seeds, all 160 train lengths:
- **every place filled:** 2 880 plans in 238 s, from 3 572 draws; 586 draws had no plan and 106
  repeated a plan already in the seed's sample;
- **22 plans shared** between seeds (U4), all at 12 lengths of at most 64;
- **root kinds:** direct 33, Cooley-Tukey 820, Good-Thomas 625, Rader (a) 248, Rader (b) 427,
  Bluestein 727, codelet none;
- **cost:** the slowest length was 785033 at 27 s; 16 lengths had a plan over 100 MB, the largest
  447 MB at 966056; peak memory 2.0 GB.

## 5. Tests

`tests/random_plans_test.cpp` (`fcp_random_plans_tests`, 9 tests). Every length passes
`require_non_test`.
- **The rule:** both ways of drawing against a simulation that walks its own generator, for every
  seed, with part of the plans taken, for 6 and 40 places: the same ranks, trees, ids, sizes,
  hashes (FNV-1a of the bytes, computed apart) and counts. At 4, 5, 6, 12, 16, 27, 64 and 256 the
  simulation's kinds come from the roots of a table of every tree; every tree there has a plan.
  At 1237 and 4421 (prime_rough train lengths; of 2 000 random trees, 1 513 and 14 had a plan in
  a scratch count) they come from `first_rank` and `count`, and a test checks that trees with no
  plan were drawn again.
- **Uniformity at 16,** 40 000 single draws per rule: every tree as its rule says (all alike by
  tree; in proportion to 1 / c_k by kind), by a chi-square bound six standard deviations out, and
  the kinds on their own by a second, sharper one.
- **Train lengths** 1024, 1051, 1089, 1176, 1215 and 1237, one of each class, both rules: six
  plans with plans, none twice, a taken plan stays out, the counts add up, determinism, and the
  seeds differ.
- **By kind where by tree fails:** at 13049 and 101833, 300 draws by tree find no plan, and by
  kind finds 3 plans in under 30 draws.
- **Running out:** with every plan of 16 taken, the draw stops after 50 draws; with two left, it
  finds both and stops.
- **Comparing plans:** `fnv1a` against known values, `plan_hash` against the bytes of every tree
  of 16, every tree of 16 with its own bytes, and a `plan_set` that holds two plans under one hash
  tells them apart.
- **Seeds' ids:** shared plans take the lowest seed's id, a hash clash with other bytes does not,
  and on real draws at 16, equal ids go with equal plans across the three seeds.
- **The starts:** the seeds spell 'FCPFIT01' to 'FCPFIT03', and the 3 × 2^20 starts are all
  different and never a seed.
