# Repair Master Mold V3: final report

Dated 2026-11-30. **Final status: PARTIAL.** This is not a finished solution of the directive.

Step-by-step evidence: `MASTER_MOLD_V3_EXECUTION.md` (the ledger). Logs: `D:\CraftNative\logs\mm-v3\` (written `LOG\`), outside source control.
Statements below are measurements or observations unless marked **inferred** or **proposal**.

## 1. What was measured

| Item | Value |
|---|---|
| Audited commit | `9c3d4f4` (`craftNa` main); identical tree to the starting commit |
| Starting commit | `7593b5c` on `feature/native-desktop-migration` (remote `mohammed09001/craft`) |
| Measured final source | `ebbfbfb`, 13 commits on top; 53 files, +4,726 / -2,157 lines. Nothing pushed |
| Machine | Windows 11 Home 10.0.26100, i7-8550U (4/8), 15.9 GiB, Radeon 530 + Intel UHD 620 |
| Toolchain | MSVC 14.44, CMake 4.4.3, Ninja 1.13.2, Qt 6.8.3, Manifold v3.5.1 (`MANIFOLD_PAR=OFF`) |
| Test build | preset `windows-release` (RelWithDebInfo); package preset `windows-package` (Release) |
| GPU / VRAM | NOT MEASURED |
| Physical printing or casting | **NOT RUN.** A print kit was prepared (`D:\CraftNative\logs\print-test\`) |

## 2. Acceptance rules

| Rule | Result |
|---|---|
| 1. Exactly two printable masters and two virtual halves from the original geometry | Met (contract, wire and planner tests) |
| 2. Both release stages verified on finished outputs; no unverified success | **Not met.** On thin-column seams, overlap in films up to 0.2 mm is certified (owner decision). One fixture the independent check rejects is reported as success |
| 3. No source geometry loss hidden by healing | Partly. Repairs are stated on the plan; a rebuilt surface that changes bodies or holes now warns. Fidelity distances are sampled, not bounded |
| 4. Feasible pass, invalid refused, obstructed never succeed, inconclusive labelled | Partly. No false success on obstructed shapes; 2 of 32 feasible holdout shapes refused as `search_exhausted`; 1 fixture ends in `kernel_stalled` |
| 5. Non-opposing release directions | **Not met.** Not implemented |
| 6. Direct Mold and Split by Face functional; builds and tests | Met in the automated suites; no manual UI session |
| 7. Cancel, reset, timeout and fault contain all work | Met with limits: a looping kernel call lives until its worker process ends |
| 8. One production engine, replaced code removed | Met, except a piece planner that only tests call, kept by owner decision |

## 3. What changed

**Input.** An unfinished self-intersection check refuses the mesh; overlap beyond a shared vertex or edge is detected; large triangles use the shared triangle tree;
duplicate faces and a minority of reversed faces are repaired without moving a point; far-off models are planned in a local frame.

**Search.** The seam solver no longer allocates a polygon per triangle and vertex; the direction scan uses up to four threads; one job budget (time, memory,
sweep threads, cancel) ends the plan with a structured resource outcome; running out of memory is no longer reported as a geometry failure.

**Construction.** Inlet positions are pre-filtered by rays; keys have 3 degrees of draft; each master's containment is checked and its minimum wall measured;
a master that fits the printer only turned is handed over turned; warnings for thin product features and print overhangs.

**Verification and reporting.** Sweep threads are joined and cancellable; a stalled kernel call ends the plan; a separate lump can no longer be averaged into a
contact film; release checks state what was counted as contact; the "max deviation" that was an average is named so and a sampled maximum reported.

**Structure.** The 2,900-line planner is seven modules (`ARCHITECTURE.md`). Removed: three unused helpers, a debug switch.

**Resource budget as shipped.** Application time limit 180 s, the planner given 175 s; memory limit four fifths of free physical memory and never below the
start estimate (256 MiB + 3.5 KB per triangle); release sweeps at most 8 threads, direction scan at most 4.

## 4. Performance, original build against final

Three runs each, alternated, whole test process (planning plus, on a success, the test's independent check). Wall seconds. n = 3, so no percentiles are claimed.
Raw: `LOG\096-perf.csv` (CPU, memory, threads), script `LOG\perf-campaign.ps1`.

| Case | Original | Final | Median change | Peak working set MiB | CPU s (median) |
|---|---|---|---|---|---|
| duck, 243k (no plan, both) | 69.6 / 69.2 / 81.4 | 16.8 / 16.2 / 18.2 | -76% | 205 -> 205 | 69.2 -> 17.5 |
| boat, 128k (refused, both) | 23.5 / 24.7 / 26.6 | 26.8 / 26.6 / 29.3 | +9% | 267 -> 267 | 69.2 -> 70.4 |
| sphere, 249k | 87.0 / 89.2 / 105.0 | 86.4 / 85.3 / 109.5 | -3% | 1070 -> 1071 | 89.0 -> 87.4 |
| dense sphere | 6.8 / 6.7 / 8.2 | 6.3 / 6.2 / 7.0 | -7% | 178 -> 178 | 6.8 -> 6.5 |
| torus | 1.1 / 1.1 / 1.2 | 1.1 / 1.1 / 1.2 | +3% | 28 -> 28 | 1.1 -> 1.1 |
| wavy plate | 6.6 / 6.7 / 7.6 | 6.0 / 6.0 / 6.9 | -10% | 64 -> 66 | 6.6 -> 6.0 |
| rotated wavy plate | 8.8 / 9.5 / 9.5 | 8.8 / 10.5 / 12.3 | +11% | 86 -> 88 | 9.4 -> 10.3 |
| hollow sphere (obstructed) | 6.8 / 9.1 / 7.7 | 3.3 / 3.6 / 3.6 | -54% | 44 -> 44 | 7.7 -> 3.5 |

The third round of runs is slower in both builds (**inferred:** thermal). The boat's extra time is **inferred** to be the added neighbour-overlap check. Rows
within about 10% are not distinguishable from run-to-run variation. Boolean counts and per-stage times were not tabulated.

**Against the directive's provisional targets** (generated spheres, one run each): 49k 5.6 s (< 5), 249k 27.8 s (< 15), 497k 60-73 s (< 30), 998k 136 s
(< 60): **missed at every size.** Worker peak working set 229 MiB at 49k and 338 MiB at 249k, within target; larger sizes not measured in the worker.

## 5. Correctness

**Fixture suite, 208 records** (`LOG\009-baseline-fixtures.json`, `LOG\097-fixtures-final.json`): successes 178 -> 177; sum of plan times 907 -> 790 s; process
peak 769 -> 3,742 MiB (**inferred:** the stuck thread of the stalled case). Two misses:
- `knife-edge lens, wavy underside #1`: success -> `unresolved_verification/kernel_stalled`, a regression from the new key mesh (reproduced; owner accepted);
- `thin-rim lens, wavy underside #5`: success that the independent check rejects (0.013 mm^3), present before this work.

**Fresh holdout** (`tests/tst_master_campaign.cpp`, seed = first 16 hex digits of `ebbfbfb...`, planner frozen, run once; `LOG\095-campaign.csv`), 39 shapes:

| Class | Result |
|---|---|
| feasible by construction (32) | 30 success passing the independent check; **2 refused**: cup #3, two merged balls #3 (`no_feasible_plan/search_exhausted`) |
| needs two release directions (3) | 3 refused (`search_exhausted`) |
| obstructed (4) | 4 `witnessed_obstruction` |
| false successes | 0 |

The two refusals are real misses of the bounded search and were not fixed. Longest plan 8.1 s. This holdout has no thin-column shapes, so it does not exercise
the known 0.2 mm allowance, and its self-intersecting family is only two boxes pushed through each other (the case the exact union handles).

**Suites and package** (`LOG\097-*`): 56 of 56 CTest entries pass in one run (the campaign entry skips without its seed). Package build and
`verify-install.ps1` pass, including Master Mold from the installed layout in its own worker. **MSI installer: NOT RUN.**

**Unexplained:** `tst_master_split` failed once during the work with no captured message and has not recurred.

**Review** (`7593b5c..ebbfbfb`): the one assertion removed from an existing test was replaced by two on the renamed field; one skip added (non-Windows);
no dependency added; source encoding check clean over 300 files; no temporary code left. The exported print-kit masters are each one closed manifold body by
a separate script (it does not test self-intersection).

## 6. Open

- **Release in two directions**, and the directive's search, curved-seam and release-verification research steps.
- **Thin-column contact** (needs a seam builder that does not cut into the product).
- **Kernel stall** (any geometry change can move it to another part).
- **Boat** (needs a mesh arrangement: new algorithm or library). **Single-triangle holes** are refused, pending a decision.
- Vents; draft on containment walls; caching; large-model speed and memory; piece planner removal.

**Update, 2 Dec 2026:** vents (two-part, addendum 8), drafted outer sides on flat seams (addendum 6) and three-piece molds with side cores for products whose two directions are square (addenda 9-19) have been done since this list was written; the ledger has been re-scored (008, 018, 020, 021, 061, 070, 072, 074, 075, 078, 080, 084, 085, 087, 089, 096, 65, 056, 011, 022, 024, 028, 031, 032, 035, 036, 037, 038, 039, 040, 041, 043, 044, 045, 033, 034, 042, 046, 047, 049, 050, 051, 052, 054, 055, 057, 058, 059, 060, 066, 067 and 068 now PASS, and on 8-9 Dec 053, 073, 075, 076 and 077 were built at the owner's request, 98 PASS in all, 2 BLOCKED, 0 FAIL; 056: distinct failures round-trip through the wire, the worker process and the panel, with tests that fail if the subcode is lost). Still open: steps 029 and 030 (owner decisions, BLOCKED), two halves for a block that needs three directions (turned or not it takes a side core, or gets no plan when turned), an intermittent kernel stall on one lens fixture (unexplained), caching, large-model speed and memory, piece planner removal, curved-seam draft, thickness and support as checks, and physical validation.
- Physical validation.

**Proposals, not done:** print and cast the kit before further geometry work; draft the containment walls; investigate why the planner misses the cup and
merged-balls cases (move them to the regression set when doing so).

## Addendum: the cup refusal, fixed after close-out

Sections 1-6 describe `ebbfbfb`. The two refused holdout shapes were then investigated; both are now regression material, not holdout.

**Cup (fixed).** (1) It separates only within a few degrees of its own axis; curved seams were tried only on sampled axes, the closest 9 degrees off. The
shape's largest flat directions and principal axes are now tried **after** the sampled ones. (2) Along its axis the seam is pinned onto the rim face, where
the Boolean left zero-thickness membranes in half B. Such faces are now extended through a curved seam as they already were through a flat one (not on
adaptive seams). Test: `search_aTiltedFlaredCupIsFoundAlongItsOwnAxisAndItsRimDoesNotPinchTheHalf` (fails without the change).

Measured after: 56 of 56 CTest entries pass; the 208-record fixture suite has no changed outcome (177 successes, the same two misses); the 39 earlier
shapes give 31 successes, 8 refusals, no false success (only cup #3 changed); duck 17.3 s and boat 26.3 s, one run each, outcomes unchanged.

**Merged balls (open).** On general directions perpendicular to the line of centres the seam solver reports about 2 mm of conflicting column bounds, while
`rankAxesByTrappedMold` measures 0 mm^3 on five such directions. It succeeds only within about 0.2 degrees of particular directions. **Inferred:** the
grid-neighbourhood bounds are too conservative on steep surfaces.

## Addendum 2: merged balls

**Correction to addendum 1:** the inference that grid-neighbourhood bounds were too conservative was wrong. Along a general direction the reported gap falls
only from 1.91 to 1.58 mm as cells shrink from 0.8 to 0.025 mm, so a finer grid does not help. **Inferred:** the seam would have to be nearly vertical there.
A height-field seam does exist very close to particular directions square to the line of centres. The solver itself is unchanged.

**Fix:** for a body nearly symmetric about one axis, when nothing else produced a seam and six directions square to that axis all measure no trapped mold,
that ring is swept every 3 degrees and the best two places narrowed in. Test: `search_twoMergedBallsAreFoundByTheSweepSquareToTheirAxis`. It does not help
shapes without such symmetry. A first version without the exact measurement as a gate nearly doubled the duck's time (31.5 s); with it the duck takes 17.9 s.

Measured after: 56 of 56 CTest entries pass; no changed outcome in the 208-record fixture suite; the 39 earlier shapes give 32 successes, 7 refusals, no
false success (all 32 feasible shapes now succeed; having been used for fixes they are no longer a holdout).

**Fresh holdout after both fixes** (same generator, seed `07449162326dbdbd` from the hash of the uncommitted balls change, run once): 39 shapes, 31 successes
passing the independent check, 8 refusals, 0 false successes. Of 32 feasible shapes 31 succeed; **ring #3** is refused
(`unresolved_verification/sweep_interval`), not investigated. The 3 two-direction and 4 obstructed shapes are refused.

## Addendum 3: the refused ring

Refused identically before addenda 1 and 2. Its flat seam is found and built; release fails on a 1.3e-6 mm^3 film of mean thickness 2e-6 mm, over a contact
limit of 1e-6 mm while the input's coordinates resolve 1.8e-5 mm. The ring's inner wall is parallel to the pull, but rounding tilts it about 1.2e-5 rad.

**Fix, as a last resort only:** when everything else has failed and an attempt ended in `sweep_interval`, it is rebuilt with short edges along the pull put
exactly parallel (no vertex moves more than the input resolution) and verified as usual. No threshold changed. Test:
`search_aRingWhoseVerticalWallIsTiltedByRoundingAloneIsReleased`.

Two earlier designs were rejected by the suites: straightening every such edge made a box succeed that the independent check rejects (0.017 mm^3); applying
a length-limited version to every build turned a knife-edge success into `kernel_stalled`.

Measured with the final design: 56 of 56 CTest entries pass; no changed outcome in the 208-record fixture suite; both 39-shape sets give 32 successes, 7
refusals, no false success. Timings on this machine varied widely during the runs (boat 26 to 41 s for either the original or the current build).

## Addendum 4: the thin-rim false success

`thin-rim lens, wavy underside #5` was reported as a success while 0.013 mm^3 overlapped once half B was moved. The film rule bounds an overlap's thickness
(0.2 mm on an adaptive seam, owner decision, unchanged), not its amount. The planner's forgiven volume did not separate this case (0.203 mm^3; a passing case
forgives 0.212), the moved overlap did (0.0132; next worst of 28 thin shapes 0.0085).

**Fix:** on adaptive seams the halves and the product are also moved apart in six steps and 0.01 mm^3 or more of overlap refuses that candidate
(`thin_seam_overlap`). The lens then succeeds on another axis and passes. 0.01 mm^3 **is the independent check's own limit**, so for this property that check
is no longer an independent witness. Test: `release_aThinRimSeamThatCutsTooDeepIsNotCertified`.

Measured: 55 of 56 CTest entries pass in the full run; `app_smoke_plane_drag` (mouse hover) failed there and passed when rerun alone. Fixture suite: 177
successes unchanged, lens #5 now passes, one miss left (knife-edge #1, `kernel_stalled`). Both 39-shape sets unchanged. Planning on thin shapes is slower
(suite plan time 742 to 886 s, one run each, not controlled).

## Addendum 5: the sampled reproduction deviation

The "farthest sampled point" figure shown on a plan could report millimetres for an exact reproduction (6.68 mm on the print-test pebble): the union of two
touching halves keeps a sheet of no volume on the seam, and its far corner was sampled. Half A is now pressed into half B by the input resolution for that
measurement only (pebble: 0.000009 mm). The sampled-deviation figures reported earlier in this work should not be relied on. Test:
`fidelity_theSampledDeviationIsNotTakenFromASheetWhereTheHalvesTouch`. 56/56 CTest; fixture outcomes unchanged. The pebble print kit's master files are
byte-identical when regenerated; only its manifest carries the old figure.

## Addendum 6: drafted outer sides, flat seams only

The working mold block's outer sides now taper (`sideDraftDeg = 2`), narrowest at the parting face, on **flat** seams. Master outer size is unchanged; the
inset is limited so each registration key keeps its room, so a tall part can get less than the declared angle. Curved seams stay straight and say so.
Test: `construction_theContainmentWallsOfAFlatSeamMasterAreDrafted` (a box; also checks 0 degrees with draft off). The first committed test measured a
registration pin instead of the cured half and could not fail; it was replaced.

A first version also drafted curved seams. It passed 56/56 CTest and the fixture suite but gave **two false successes** in a 39-shape set (a cup half
overlapping the product; a wavy-plate half overlapping its master by 6.8 mm^3), so it was removed. **This shows the planner's own checks can accept real
overlap that the independent check finds** (R-MM-Verify).

Measured with the final version: 56/56 CTest; fixture outcomes unchanged; both 39-shape sets 32 successes, 7 refusals, no false success. Not physically
tested. Masters differ from earlier ones for every flat-seam plan, including the print-test pebble kit.

## Addendum 7: the exported meshes are read back

**Owner decision: curved seams only**; flat-seam plans are not read back. Before such a plan is reported as a success, its exported halves and masters are re-read and compared: each half against the product, each cast half against its
master, the halves against each other (`exported_overlap`). With the removed curved-seam draft temporarily restored, this refused both false successes of
addendum 6. The limits are the independent check's own, so that check is no longer independent for these comparisons. No automated test forces a refusal.

Measured: 56/56 CTest; fixture outcomes unchanged; both 39-shape sets 32 successes, no false success. **Cost:** the check took 1.9 of 3.7 s (print-test pebble),
31.9 of 57.7 s (250k sphere), 1.6 of 4.5 s (wavy plate), 10.4 of 41.9 s (thin-rim lens); fixture suite plan time 911 to 1302 s. Those figures are with the check on every
plan, which was not kept; with the decision above, flat-seam plans (pebble, sphere) pay nothing.

## Addendum 8: air vents

Each local high point of the cavity that the inlet does not serve gets a 2 mm channel through half A (`ventRadiusMm`, up to `maxVents` = 8, highest first,
none within 4 radii of another). The channel's base disc must lie wholly inside the product and nothing of the product may lie above the point, so a channel
runs through mold only and can hold no hook. Points that do not fit are counted and reported. The reproduction reference includes the vents.
Not generated on adaptive (thin-column) seams: with vents there a knife-edge lens that succeeded stalled the kernel in a release sweep (reproduced), so they
are left unvented and reported. Test: `construction_aSecondPeakOfTheCavityGetsAnAirVent`. The cast product carries a stem per vent to trim; the Master A post
for a vent is 2 mm across and can break. Not physically tested; no fluid simulation.

Measured: 55/56 CTest in the full run, the remaining one (the fixture suite) passing in a rerun under the stall watchdog (an earlier run of it ended in a
9.7-hour `Timeout`, **inferred** to be the machine sleeping); 208 fixtures, 177 successes, same single miss; both 39-shape sets 32 successes, no false
success; the drafted pebble kit's STL files are byte-identical. Planning time on the fixture suite 1269 to 1414 s (uncontrolled).
## Addendum 9: two-direction release, a geometry spike (no code kept)

Question: can the existing architecture (two halves, each poured in its own master, A pulled along u then B along v) handle a block with one blind hole
opening on +x and another on +y? Construction tried on that block (u = +x, v = +y): A is the mold whose +u ray meets no product; B is the rest, extended along
+v to the envelope so that it can be poured open at the top; A is what is left.

Measured: A and B fill the mold space exactly (131,562.7 mm^3; overlap 0.003). B is pourable (sweeping it along +v adds nothing) and slides off along +v with
A gone. **A fails:** sweeping it along +u adds 1,270 mm^3 (so it is not pourable) and moving it 5 mm along +u overlaps B and the product by 790 mm^3.

**Inferred cause:** making B pourable pushes a channel of B out to the envelope along +v, through the mold that wraps the block; the part of A behind that
channel is then blocked when A moves along +u. A pocket that is enclosed along u and open along v needs its own piece (a side core), which is a third part.
The census figure "two directions: nothing trapped" is necessary for such a split, not sufficient for two pourable halves. Not tried: other direction pairs,
shapes where the channel does not meet A, a core as a third piece (the piece planner in `MasterPieces` is separate and unused by the app).
## Addendum 10: a three-piece split, stage one (diagnosis only)

Addendum 9's block needs a third piece. Construction (`MasterSideCore`): A = the mold whose +u ray meets no product; B = the mold hidden from +u whose -u ray meets
none; core = what is seen along neither, released along v between A and B. **Nothing is built from it:** the plan format, the masters, the keys, the export and
the app all assume exactly two halves and two masters (the directive's acceptance rule 1), so stage two would change that contract and needs the owner's say.

What the planner now does: when it has refused a product whose census finds nothing trapped for some pair of directions, on products of up to 4,000 triangles it
tries that split for pairs of the census directions and the product's flat-face directions (either sense of the core's), each direction first fitted to the faces
that run along it (a plug leaves only along its exact axis; a census direction is up to about 12 degrees off). If a pair holds, the refusal has subcode
`needs_side_core` and names the pull directions and piece volumes. Otherwise it is the old `search_exhausted`. Capped at 24 attempts or 60 s.

Checks used: the pieces add up to the mold; each piece, moved along its release in steps of 0.05, 1, 5, 20 mm and half the mold's size, overlaps the others by
less than 0.01 mm^3 (**obstacles tested one by one: the union of touching bodies gave 0.64 mm^3 where each gave 0.0002**); each core's faces that look along its pull
lie on one plane. Not checked: that B and the core can be poured in masters, keys, registration, more than one core direction, a core that does not hold its
shape. Sweeping a body along a direction with prisms of its faces needs faces parallel to the sweep left out (flat prisms gave nonsense).

Measured: 56/56 CTest; 208 fixtures unchanged; two 39-shape sets: 5 of 6 'blind holes on adjacent faces' blocks (some rotated) are refused as `needs_side_core`,
one stays `search_exhausted` after 97 s (cap since lowered from 90 s to 60 s, not rerun). **Cost:** those refusals take 12 to 97 s, previously about 3 s.
## Addendum 11: three-piece molds, stage two (owner changed acceptance rule 1)

**Owner decision, 2026-12-02: the contract is no longer 'exactly two masters'.** A plan holds Master A and Master B, in that order, and optionally one to three side
cores (Master C, D, E), each with its own cast piece, master, release checks and material estimate. The default plan still has exactly two, and a two-part plan is
unchanged. `masters`, `halves` and `materials` are lists (two entries to start); `validateMasterPlan` requires every piece to leave its master and then the product,
in order (A, each core, B). The export writes `_master_C.stl` and the 3MF object per master; the viewer, panel and manifest list every master.

**Builder (`buildThreePiece`):** the same shadow split as the diagnosis, in the pull frame, then each piece poured in a master of its own (A with +u up, B with -u up,
each core with its pull up), inlet through A, every release swept (A first, each core, B last), fidelity measured by taking the pieces from the envelope one at a time.
No registration keys, vents or side draft on a three-piece mold; the plan says so. `allowSideCores` (default on) switches it off.

**Verified:** on a block with blind holes on two adjacent faces, axis-aligned, the three-piece plan is built, all eight release checks verify, and the independent check
(extended: pieces one by one, release in order, each cast piece in its master) passes; the export writes three masters. 56/56 CTest; 208 fixtures unchanged.

**Limit, measured:** the same block turned by an arbitrary rotation is not built. In the pull frame the kernel leaves sheets and specks of no volume among the pieces
(the rotation rounds coordinates to float32, so faces that should coincide are a millionth of a millimetre apart); a piece then fails its closed-solid check and the
product is refused as `needs_side_core`, never published wrongly (test: `construction_aRotatedBlockIsEitherBuiltAndVerifiedOrRefusedWithItsReason`). In the model frame
the same split is clean, so the cause is the pull-frame build. Tried and rejected: a coarser kernel tolerance (no effect) and straightening every near-parallel edge
(worse: 51 bodies). All six generated blind-hole blocks of the two 39-shape sets are random rotations and are still refused. **In practice this works only for
parts whose features line up exactly with the pull direction.**

Not done: robustness for rotated parts; vents, keys and draft on three-piece molds; pour checks for the cores beyond a flat top; more than one core direction;
physical test.
## Addendum 12: the rotated three-piece case, investigated and not fixed (no code kept)

Goal: build the three-piece mold of addendum 11 for a part in any orientation. Everything below was measured on the block with two blind holes, turned by one
arbitrary rotation. The experiments are saved as `LOGotated-case-experiments.patch` (384 lines) and were backed out; the source is as committed in `a108beb`.

**Found:**
- The model-frame split is clean; the pull-frame build is not. The cause is not one thing: (1) faces meant to run along the pull have tilts from 1e-9 to 1.5e-5 from
  rounding, and a cutoff of 1e-6 kept 44 of them as razor-thin shadow prisms; a cutoff of twice the input's resolution across the face's own size (a physical rule)
  removes that. (2) The kernel's single-precision input (kept on purpose to match the reference) adds more near-coincident faces; a double-precision twin of the
  engine (`makePreciseTwin`, used only for this build) made halves A and B come out as one clean closed solid each, after dropping the specks of no volume beside
  them. (3) **The side core (the 549 mm^3 plug) always comes out with zero-thickness fins** (9 edges where two triangles lie on each other facing opposite ways,
  18 to 26 non-manifold edges), however it is computed.

**Tried on the core, none worked:** a coarser merge tolerance (single and double precision), kernel `simplify` (once changed a piece's volume from 9,000 to
10,592 mm^3: unsafe), snapping every near-parallel edge to exactly parallel (51 bodies), rebuilding from the piece's own mesh with merge distances from 1e-7 to
1e-4 mm, removing identical opposite-facing triangle pairs, and computing the core as the mold minus the clean A and B.

**So:** with A and B clean the remaining blocker is the fin geometry at the core's mouth, where the core, half A and the product's face meet. A different construction
of the core (not as a Boolean remainder), or a mesh-level repair that removes fins that are not identical triangle pairs, is needed. Not started. Rotated parts stay
refused as `needs_side_core`.
## Addendum 13: the fins of the side core, fixed at their source; the rotated block still not built

**Cause of the fins (found, not guessed):** the core was computed as `hidden - B` with `B = hidden - behind`: a body subtracted from a body whose faces are exactly its
own, and `behind` (the product swept along +u) already contains the product, so subtracting the product separately cuts the same faces twice. Both leave
zero-thickness fins.

**Change:** each shadow contains the product, so A = envelope - facing, B = (envelope n facing) - behind, core = (envelope n facing n behind) - product: no second cut
and no remainder. The three-piece build runs on a double-precision twin of the kernel (`IMeshGeometryEngine::makePreciseTwin`; the engine given to every other plan is
unchanged), keeps each piece's real bodies only (the Booleans leave specks of no volume beside them), tries the parallel cutoff at 1, 3, 10 and 30 times the input's
resolution and keeps the first that gives clean pieces, and stands each master's head space on its piece's own top face (not on a box over the bounding rectangle). A
piece leaving along -z is turned with exact signs.

**Measured:** for the rotated block all three pieces now pass the closed-manifold check, which the old core never did; the failure has moved on to the next stage.
It is **Master B** (the printed tool around the slab): 2 edges used twice the same way, inherited from sliver triangles in B itself (B is a plain 30 x 30 x 10 mm slab
of 9,000 mm^3 in hundreds of triangles; welding it at 1e-6 mm (1 nanometre) or simplifying it changes its volume to 9,153.8 mm^3, so neither is allowed). A rotated block is still
refused as `needs_side_core`. Test: `construction_aRotatedBlockGetsPastTheSplitIntoCleanPieces` (the failure must name a Master, never a Working half).

**Side effects measured:** all six generated blind-hole blocks of the two 39-shape sets now reach the side-core diagnosis (one that gave up after 97 s before), and
those refusals take 5 to 19 s instead of 12 to 97 s. 56/56 CTest in the full run apart from two window-focus smoke tests that passed on rerun; 208 fixtures unchanged.

**Not done:** the slivers in piece B (a construction of B that does not triangulate the slab by its shadows, or a repair of slivers that keeps the volume).
## Addendum 14: Master B of the rotated block, investigated and not fixed (no code kept)

Experiments saved as `LOG\master-b-experiments.patch`, backed out; the source is as committed in `846cfb5`.

**Measured on piece B** (the piece whose master fails; the rotated block, pull frame): 488 triangles in 28 planes, one plane holding 222 triangles (759 mm^2) and
another 165 (459 mm^2); the smallest triangle is **1.2e-17 mm^2** and the shortest edge 3.5e-10 mm. They are needles of no width, not short edges. Piece B passes the
closed-manifold check (vertices are welded only when exactly equal) and the master built from it carries two edges used twice the same way at three heights
(also found in the piece itself when edges are compared to 1e-7). B is not the plain slab its volume (9,000 mm^3) suggests.

**Tried, none worked:** a weld of vertices closer than 1e-6 mm, i.e. 1 nanometre (changed the volume by 153.8 mm^3, refused); the kernel's merge distance at 1e-9 to 1e-7 mm, i.e. 1 to 100 picometres (488 to 482
triangles, still needles); collapsing edges shorter than 1e-8 mm (10 picometres, needles are long, not short); the kernel's simplify at 1e-10 to 1e-7 mm (0.1 to 100 picometres) (488 to 480); subtracting
the head space from the master one body at a time instead of as a union; standing the head proud of the tool's top; an exact half-turn for the print frame.

**So:** the needles come from how the shadow Booleans cut B's contact surface, and no cleanup of the finished mesh at a safe tolerance removes them. A construction
of B that does not difference shadows (for example extruding only the product's lowest visible faces down to the floor, which needs a visibility test per face) is
what is left to try. The diagnostics that reported this (edges used twice the same way, planes holding the triangles) are in the saved patch, not in the source.
## Addendum 15: Master B of the rotated block fixed; the side core's master is next

**Cause (found by dumping the bad edges of the finished master, not by guessing):** the head space of a master is built from columns stood on the triangles of the
piece's top face. A Boolean leaves slivers in that face: three vertices on one line to 4e-7 mm (0.4 nanometre; length 10 mm). The kernel's merge tolerance
is 5e-7 mm, so the column over a sliver was dropped and the head space had a crack of that width: a wall of the mold 4e-7 mm (0.4 nanometre) thick over the whole height of the
head, which the closed-manifold check reads as two edges used twice the same way. (Addendum 14's conclusion, that the needles come from the shadow Booleans and
could not be removed, was right about the cause and wrong about the remedy: they cannot be removed from the piece, but they can be taken out of the *top face* the
head stands on.)

**Change:** before the columns are made, a sliver in the top-face triangles is snapped: where a triangle lies across the face's outline (nothing across its long edge) it
is dropped and its vertex put on the line; where a neighbour lies across it, the sliver and that neighbour are re-cut around the vertex (q-r-d and r-p-d). Slivers
are those within 2e-6 mm (2 nanometres) of a line; the change to the head is below that, the loop stops if it does not settle, and the head volume is now the sum of the columns'
footprints times their height instead of a Boolean.

**Measured:** Master B (17 slivers snapped) and Master A now build and pass the closed-manifold check for the rotated block; the plan fails at **Master C**, the side
core's tool. The core's cap is level (1 - cos = 4e-16) but in two heights 1e-6 mm (1 nanometre) apart (413 and 520 triangles); levelling the vertices within 5e-6 mm (5 nanometres) of the
top gave a non-manifold piece, so that was not kept, nor was a leveling of the print frame (the cap needs none). 56/56 CTest, both 39-shape sets unchanged (32 verified
successes, 7 refusals, 0 false), 208 fixtures unchanged (177 successes, only knife-edge #1 failing). A rotated block is still refused as `needs_side_core`; the test now
asserts that the failure is no longer at Master B.

**Not done:** the core's two-level cap (a step of 1e-6 mm, one nanometre, from cutting the core out of shadows of a rotated part). Building the three-piece split in an exactly
axis-aligned frame, or rebuilding the core's cap as one plane, is what is left.
## Addendum 16: the side core's master builds; the rotated block now stops at the core's release check

**Two causes, both found by dumping the finished master's bad edges and the top-face triangles around them:**
1. *A needle with two ends:* the core's top face held a triangle 7.6 mm long and 0.7e-6 mm (0.7 nanometre) wide whose short end was two vertices 1e-6 mm (1 nanometre) apart. It is not
   between the ends of its long edge, so the sliver snap of addendum 15 passed it by, its column was dropped and the head space had a crack along it. Vertices within 5
   5e-6 mm (5 nanometres) of each other are now joined first; the needle then has a repeated vertex and goes.
2. *A cap in two heights:* 413 and 520 triangles of the core's cap lie on two planes about 1e-6 mm (1 nanometre) apart (the cap is level to 4e-16, so a tilt is not the cause; the
   core is cut from shadows of a part that is not in axis). A piece whose top is not on one plane is cut by a plane 1e-5 mm (10 nanometres) below its lower level, so that the cap
   is one face; a piece with a flat top is left alone. Without this cut Master C fails again (tested). Moving the vertices within 5e-6 mm of the top instead made the
   piece non-manifold; widening the head by 5 micrometres (in case lobes of the cap met at a point) changed nothing, and is not in the source.

**Measured:** for the rotated block all three masters (A, B, C) now build and pass the closed-manifold and containment checks. The plan then fails at the release check:
`Working half C (side core) off half B, the product and the other cores is blocked: swept overlap 88.6 mm^3 near (-8.39, -8.30, 9.5) from 112 opposing faces`. Whether that
is a real obstruction (the core's path along its direction meets B or the product, which the finite-step check of the analysis did not see) or a flaw in the check on
a direction that is not an axis is **not yet known**. The test now asserts that the failure is at a release check, never at a piece or a master. 56/56 CTest, both 39-shape
sets unchanged (32 verified, 7 refusals, 0 false), 208 fixtures unchanged.

**Not done:** diagnosing that release overlap (which obstacle, how far along the path it begins).
## Addendum 17: the core's release block diagnosed; a delivered-precision read-back added; one rotated block now gets a verified three-piece mold

**The 88.6 mm^3 block of the core (addendum 16) is not an obstruction.** Sliding the core up along its direction against B and the product at 0 to 30 mm leaves 1e-6 mm^3
of overlap at every step (the volume of a sheet 2e-9 mm, 2 picometres, thick over 459 mm^2). Piece B has a layer of that thickness at its top (459 mm^2 of faces looking down and 759
mm^2 looking up, all at one height to 1e-6 mm). The sweep took the sheet's underside for a face to run into, extruded it back over the core and found the core's whole
column under it. When a sweep reports Blocked in a three-piece build it now asks whether each opposing face has material behind it (along the motion) thicker than the
kernel's contact limit (2 x tolerance, 1e-6 mm, one nanometre); faces with less are not obstacles, are counted, and the second sweep's note says so and quotes the first.

**With that, the rotated block was reported as a success, and the independent check disagreed:** piece B overlapped the product by 417 mm^3 in the single-precision
engine. B as built has 9,000.0008 mm^3; read back it has 9,153.89 mm^3 at every merge tolerance from 1e-12 to 2e-6; with its coordinates simply rounded to single
precision it is no longer a closed manifold (open edges, non-manifold edges). So the piece is not robust to the precision in which the viewer, the file export and the reference's
kernel hold it, although it is a valid solid in double precision. (This is also why every earlier attempt to weld, simplify or merge B changed its volume by the same 153.89.)

**Change:** the planner now reads the delivered pieces back in the engine it was given and refuses a plan whose pieces overlap the product or one another there (5e-2 mm^3, the
independent check's bound): `readback_overlap`, with the volumes as built and as read back and whether the single-precision rounding keeps a closed manifold. This closes a false
success that the sweep change would otherwise have opened.

**Measured:** the rotated test block is refused at that read-back, naming it. In the second generated set one of three blind-hole blocks (random rotation) now **succeeds with an independent
check that passes** (a three-piece mold of a rotated part), the other two are refused as before; the first set is unchanged. 56/56 CTest, 208 fixtures unchanged (177 successes, only knife-edge #1
failing), 0 false successes in both sets.

**Not done:** pieces that are float-safe: layers of picometres in B (and the nanometre cap steps of the core) come from the shadow Booleans on a part rotated by a general rotation. A
piece built so that no two faces are within 1e-5 mm of each other (a frame where u or v is an axis, or rounding the part's input to a grid before the shadows) is what is left.
## Addendum 18: rounding the product to a grid, tried and not kept; a unit correction

**Unit correction for addenda 13 to 17 and the comments in the source:** they gave lengths of 1e-6 mm as micrometres. 1e-6 mm is **one nanometre**, and 1e-3 mm is a micrometre. The
slivers and cap steps found there are 0.4 to 5 nanometres, and the sheet in piece B is 2e-9 mm, **2 picometres**. They have been corrected in the text. Nothing else changes:
the conclusions concern features far below anything a printer, a slicer or a mold can resolve, which is why they matter only to the geometry kernel and to single-precision consumers.

**Tried:** the product's vertices rounded to a grid in the pull frame before the shadows (so that faces that should be in one plane are either exactly or visibly apart), with the
film allowance of the sweeps set to match. Results on the rotated test block:
- grid 2^-17 mm (7.6e-6): Master B fails again (8 non-manifold edges);
- grid 2^-15 mm (3.1e-5): the side core is not a closed solid (2 pinched edges);
- grid 2^-14 mm (6.1e-5, with the cap window widened to 2e-4 mm and films up to 2e-4 mm counted as contact): the planner **succeeds, the read-back in single precision passes**, and the
  independent check fails: half A "touches the rest while leaving" by 0.033 mm^3 after 0.05 mm. That is the grid's offset (up to 3e-5 mm) over the faces that slide along the product
  (about 1,000 mm^2): an interference of 0.03 mm^3 that is real but 0.03 micrometre deep. Loosening the independent check to pass it was not done.

**So:** the result depends on the grid in no orderly way (one size works for the pieces, its neighbours both fail), which makes it a lucky window and not a fix. It is not in the source
(`LOG\MasterConstruction.g1-grid.cpp` keeps the 2^-15 variant). What it does show is that the pieces can be made float-safe for this block; the remaining difference is between that
geometry and the unrounded product, at 3e-5 mm. A construction that is exact by design (the frame in which u or v is a coordinate axis, so that the faces that must coincide do) is still the open
route.
## Addendum 19: the three-piece mold built in the frame of its two release directions; the rotated blocks now get verified molds

**Why the grid did not work, and what does:** the product arrives as single-precision coordinates that were rotated, so a face that is flat in the part is in one plane only to a few
nanometres, whatever frame it is in; two faces that should be one (the core's cap and the top of half B, both on the block's face) are then picometres apart and the shadow Booleans
leave layers there. Rounding to a grid (addendum 18) moves every face by more than that and by an amount that is not the same in neighbouring faces. What is needed is for the faces
that are meant to be flat to be exactly flat.

**Change:** when the two release directions u and v are square to each other (within 0.02), the product is put in the frame z = u, x = the part of v square to u, and each vertex of a
triangle square to an axis (normal within 1e-6 of it) is put on the mean of the cluster of such coordinates within 5e-5 mm of it (`snapSquareFacesToPlanes`, `squareFrameFor` in
`PlannerCommon`). Faces square to the coordinate axes are then exactly on their planes; smooth surfaces have no such triangles and are unchanged; the farthest a vertex moves is the
scatter of the single-precision input, a few nanometres. The core leaves along exactly +x. The side-core analysis (stage one) and the build both use this frame. The attempt at a side core
is also made when the census leaves up to 2 % of the mold trapped (it was 0.01 %, below the census's own voxel noise on a rotated block, and a turned block was refused there before any
split was tried).

**Measured:** blocks with blind holes in two adjacent faces, turned by three different rotations (37, 71 and 113 degrees), each get a three-piece mold that passes the independent check; all six
generated blind-hole blocks of the two 39-shape sets succeed with the independent check passing (35 verified successes and 4 refusals in each set, from 32 and 7; 0 false successes), and
their analysis plus build takes 3 to 8 s. 56/56 CTest, 208 fixtures unchanged (177 successes, only knife-edge #1 failing). The earlier read-back, film and sliver changes stay.

**Limits:** the frame needs u and v square to each other and a part with faces square to them; a three-piece split of a part whose directions are not square, or whose holes are not square
to its faces, is built in the old frame and meets the old limits (it is refused at the read-back if its pieces are not float-safe). Not tried: more than one side core on a rotated part, a
core whose pull is not square to u.
## 7. Reproducing

```powershell
. .\scripts\native\windows-env.ps1
cd native; cmake --preset windows-release; cmake --build --preset windows-release
ctest --preset windows-release                       # about 37 minutes
$env:CRAFT_CAMPAIGN_SEED='ebbfbfbc45e1bc34'; $env:CRAFT_CAMPAIGN_REPORT='campaign.csv'
..\..\..\build\windows-release\tst_master_campaign.exe
# package, with outputs kept away from D:\CraftNative\staging (tracked by the release repository):
$env:CRAFT_STAGING_ROOT='D:\CraftNative\logs\mm-v3\staging'; $env:CRAFT_BUILD_ROOT='D:\CraftNative\logs\mm-v3\pkgbuild'
.\scripts\native\build-package.ps1 -InstallDir "$env:CRAFT_STAGING_ROOT\Craft-install"
.\scripts\native\verify-install.ps1 -InstallDir "$env:CRAFT_STAGING_ROOT\Craft-install"
```

Build artifacts: `LOG\pkgbuild\windows-package\packages\Craft-0.1.0-windows-x64.zip` (71 MB), `LOG\staging\Craft-install`.
Baseline binaries for comparison: `LOG\bin-baseline\`.
