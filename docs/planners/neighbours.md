# Stage B's neighbours

Each seed of Stage B's sample takes 10 one-edit neighbours of the top 16 at every train length, out
of place ([../fit.md](../fit.md) §4). `planner/neighbours.hpp` draws them. It times nothing and
reads no model. `docs/plan.md` §3 says only "one-edit neighbours of those". The author chose what an
edit is on 9 Dec (decision 2): (i), a subtree redraw, with three rules that an adversarial review
found it needed. That is the rule below.

## 1. The rule

1. **The generator.** The neighbours continue the generator the seed's random plans drew from
   ([random-plans.md](random-plans.md), U1): SplitMix64 started at the seed XOR (n << 8), first
   the 6 random plans, then the 10 neighbours.
2. **A draw** takes three ranks, each by `uniform_below` ([plan-space.md](plan-space.md) §4):
   1. a top plan, uniformly among the top 16 that have a place below the root. A top plan with
      none, a leaf (`codelet n` or `direct n`), is skipped (rule 3 of 9 Dec);
   2. one of its places, uniformly;
   3. a tree of those the place takes, uniformly, which replaces the subtree there.
3. **The places.** Every node below the root is a place, and so is every pass of a split, whether
   or not the tree writes it as a child (rule 2 of 9 Dec). Each place takes the trees the plan
   space allows there ([plan-space.md](plan-space.md) §1):
   - **a split's pass** of radix r: the trees of a pass of r. Its source is mapped if it is the
     first pass and the split's source is, and its destination if it is the last pass and the
     split's destination is;
   - **a Good-Thomas factor:** the trees of a factor of its length. The first reads through the
     input map and the last writes through the output map;
   - **a convolution's first transform:** any tree of M. Its source is mapped in Rader form (a);
   - **a convolution's second transform:** any tree of M, unmapped. Under a fused Rader node, the
     fused transforms of M instead, and pass 1 of the fused transform takes only its codelet.
     No edit switches fuse (rule 1 of 9 Dec);
   - **the tree inside an adapter:** a tree of the kinds 1 to 7, not an adapter, with the maps
     the adapter leaves it.

   So every neighbour is a tree of the plan space. The draw checks this with `plan_space::rank`,
   and the tests check that each place takes exactly the trees of the space that agree with the
   top plan everywhere else.
4. **Repeats, as U2 and U3.** A neighbour is drawn again, from step 2.1, if it has no plan in format
   v1, or if its plan has the bytes of a plan already in the seed's sample: its top 16, its random
   plans or an earlier neighbour. A redraw that puts back the tree that was there gives the top
   plan itself, so it is such a repeat, and the draw counts it without lowering anything. A place
   that takes 1 000 draws without a usable plan stays empty, and so do the places after it.
5. **U4, other seeds.** A neighbour that a lower seed also drew, as a random plan or a neighbour,
   keeps that seed's id. `shared_ids` runs over each seed's random plans and neighbours together,
   so the list `fcp_stageb` times holds each plan once. The ids are `f1n01` to `f3n10`.

A neighbour is written without kernel depths (K), as the plan space's trees are; lowering records
them.

## 2. Why the three rules

An adversarial review of the plain rule on 9 Dec, run on a stand-in top 16, found two faults:
- **A fused Rader's second transform:** a redraw from every tree of M left the plan space 88% of
  the time. A fused second transform must be a DIT split whose pass 1 is a codelet. Rule 1 draws
  from the fused transforms instead.
- **Default passes:** if only the children a tree writes were places, 256, 1024 and 16384 had no
  neighbours at all. Their top plans are splits whose passes all run their default leaves, so they
  write no child. Rule 2 counts every pass.

Rule 3 only says what happens to a top plan that has no place at all.

**What an edit near the root does.** An edit at a place just below the root redraws a large
subtree, so that neighbour is close to a random tree of that place. A variant that picked deeper
places more often was considered and not taken.

## 3. A run on θ0's top 16

On 15 Dec a scratch driver over the release build drew, for each seed at each of the 160 train
lengths, the random plans and then the neighbours of θ0's top 16 (`results/dev/stage-b-top16`),
as Stage B draws them. `fcp_sample` writes the lists themselves ([sample.md](sample.md)).
- **Every place filled:** 4 800 neighbours from 5 969 draws. 23 draws had no plan and 1 146
  repeated a plan of the seed's sample, a redraw that gave back the top plan included. No seed
  needed more than 32 draws at a length.
- **The places edited:** a pass, factor or transform for 4 396 neighbours, the tree inside an
  adapter for 273, and a fused second transform for 131. Pass 1 of a fused transform is never
  kept: a redraw there gives back its codelet.
- **Depth below the root:** 1 for 1 942 neighbours, 2 for 1 500, 3 for 936, and 4 to 7 for the
  other 422.
- **Roots:** no edit reaches the root, so each neighbour keeps its top plan's root: 2 271 splits,
  1 800 Rader nodes, 720 Good-Thomas nodes and 9 Bluestein nodes.
- **U4** gave 110 plans a lower seed's id, over random plans and neighbours together.
- **Sizes and time:** 13 neighbours have plans over 100 MB, the largest 385 MB at 966 056. The
  random plans and neighbours together took 573 s, the slowest length 785 033 at about 22 s per
  seed, with a peak of 2.0 GB.

## 4. Tests

`tests/neighbours_test.cpp` (`fcp_neighbours_tests`, 9 tests, 7 s in a release build). Every
length passes `require_non_test`. A read-only review on 15 Dec found no fault in the rule's code,
checked every tree of 7 as well as the lengths below, and ran every place of θ0's 2 560 top plans;
its points on the tests, the header and a redraw that changes nothing are taken up here.
- **Each place against the space:** for every tree of 2, 3, 4, 5, 6 and 16, and about 50 trees
  each of 10 and 12, out of place:
  - the number of places equals an independent count of the nodes below the root, each pass of a
    split counted;
  - at each place, putting there each tree the place takes gives a tree of the space, each a
    different one, and the top plan among them;
  - those trees are exactly the trees of the length that agree with the top plan everywhere but
    at that place, found by comparing with every tree of the length.

  Every kind of place comes up: a pass or factor or transform, a fused second transform, the tree
  inside an adapter, and pass 1 of a fused transform.
- **Passes and fusing by hand:** `stockham 16 dit [4 4]` has its two passes as places and writes
  them out once one is not the default; a fused Rader of 5 keeps `fuse` under every redraw of its
  second transform, and an unfused one takes the unfused trees of 4.
- **Uniformity at 12:** 40 000 single draws from a leaf and six top plans whose places take 2 to
  40 trees, not all alike, so that a place and then one of its trees differs from one of all the
  (place, tree) pairs. Each kept tree's frequency matches the rule's chance, given that the draw
  kept it, by a chi-square bound six standard deviations out. The leaf is never edited.
- **Train lengths** 16, 1024, 1051, 1089, 1176, 1215, 1237, 1637 and 13049, with B1′'s 8 best
  plans as the top plans, for each seed after its random plans. At 16 a top plan is the leaf
  `codelet 16`, and at 1637 some neighbours drawn have no plan:
  - the neighbours, their ids, top plans, places and statistics equal a simulation that walks its
    own generator and finds repeats by their full bytes;
  - each neighbour has its rank, hash and size, is new to the seed's sample, and agrees with its
    top plan outside its place;
  - the draw is deterministic, and the seeds differ.
- **Skipping and running out:** top plans that are all leaves give no draw; with one non-leaf top
  plan, every neighbour edits it, and once its 2 neighbours are drawn the next place stays empty.
  At 4, with every plan taken, the draw stops after `max_tries`; with two top plans freed that
  the others reach, it finds both and stops.
- **U4:** at 16, over each seed's random plans and neighbours together: equal ids go with equal
  plans across the three seeds, and no plan has two ids.
- **Refusals:** a seed outside 1 to 3, a length outside [1, 2^20], a top plan of another length
  or outside the space, a split not in its canonical form, a place not below the tree or of
  another tree, a tree of another length at a place, and a rank beyond a place's trees.
