# Repair Master Mold V3: execution ledger

Status of the whole directive: **PARTIAL**. The directive is `Repair Master Mold V3.md` (kept outside the repository).

Statuses are the directive's: PASS, FAIL, BLOCKED, NOT_APPLICABLE, DEFERRED_DEPENDENCY. **FAIL includes "not attempted yet"** (the row says "not started"); nothing is
marked PASS because it compiles. "Limited" in a PASS row names what the evidence does not cover.

Logs and binaries are outside source control in `D:\CraftNative\logs\mm-v3\` (written `LOG\` below).

## Record

| Item | Value |
|---|---|
| Source tree | `D:\CraftNative\worktrees\native-desktop-migration`, branch `feature/native-desktop-migration` |
| Baseline commit | `7593b5c6414d0a968dd1d4f1f6059e10f6f8bebb`; its tree is identical to the audited `9c3d4f4` (0 differing files) |
| Current state | committed locally, not pushed: `a23f9bf`, `d698ff9` (second round), then ledger-only commits; source is that of `d698ff9` |
| Remote of this tree | `github.com/mohammed09001/craft` (the audit names `craftNa`; `craftNa` `main` is `9c3d4f4`) |
| Note | the checkout at `D:\CraftNative` itself tracks only packaged and SDK files, no engine source |
| Machine | Windows 11 Home 10.0.26100; i7-8550U 4 cores / 8 threads; 15.9 GiB RAM; Radeon 530 and Intel UHD 620 |
| Free disk at start | C: 118 GiB, D: 1441 GiB |
| Toolchain | MSVC 14.44.35207, CMake 4.4.3, Ninja 1.13.2, Qt 6.8.3, Manifold v3.5.1 (`cc8a7f66`, `MANIFOLD_PAR=OFF`) |
| Configuration | preset `windows-release`, which is **RelWithDebInfo**; `CMAKE_BUILD_PARALLEL_LEVEL=4` |
| Build commands | `. .\scripts\native\windows-env.ps1`; in `native\`: `cmake --preset windows-release`, `cmake --build --preset windows-release` |
| Test commands | `ctest --preset windows-release`; single binaries in `D:\CraftNative\build\windows-release\` |
| GPU / VRAM | NOT MEASURED |
| Physical print or casting | NOT RUN |

## Call graph (step 003)

UI `Inspector.qml` / `ViewportToolbar.qml` / `Main.qml` -> `AppController::generateMasterMold` (`app/AppControllerMaster.cpp`): memory estimate guard
(`estimateMasterMoldPeakBytes`), `buildMasterMoldSeedSnapshot`, `MasterMoldStore::beginGenerate`, `encodeMasterMoldRequest` -> `WorkerProcess::start`
(`app/GeometryWorker.cpp`, `Craft.exe --geometry-worker`) -> `runMasterMoldJob` -> `evaluateMasterMoldGeneration` -> `worldMeshFromSnapshot`,
`runMasterMoldEngine` -> `planTwoPartMasters` (`core/master/MasterTwoPart.cpp`): `runMeshPreflight` (+ `mergeOverlappingBodies` / `remeshSkin` repair),
`candidateAxes` / `scanAxis` / `refineAxis`, `rankFlatSeams`, `buildCandidate` -> `verifySweep` and mating-interference checks, fidelity; then
`analyzeTwoDirectionCoverage`, `solveHeightField` / `solveAdaptiveHeightField` and `buildCandidate` for curved seams; `rankAxesByTrappedMold` at the end of a
failed search -> `encodeMasterMoldResult` -> `decodeMasterMoldResult` -> `MasterMoldStore::commitGeneration` -> `showMasterBodies`;
export `AppController::exportMasterToolingTo` -> `io/tooling/MasterToolingExport`.
Failure: `failGeneration`. Cancel, timeout (180 s) and reset: `abandonMasterRun` kills the worker process; `clearMasterRun` also resets the store and scene.
(The comment above the timeout still describes a background thread; the run is a process.)

## Reuse map and dependencies (step 004)

- Spatial: `core/geometry/SignedDistance` (AABB tree: nearest distance, 3-ray inside vote; no public ray query), uniform grid inside `runMeshPreflight`.
- Predicates: `core/master/TriangleIntersection`. Tolerances: `core/geometry/GeometryTolerance`, `inputResolution` and profile fields in `MasterProfile.h`.
- Kernel: Manifold behind `IMeshGeometryEngine` (`engines/mesh/ManifoldMeshEngine.cpp`, float32 ingress). Fault guard: `MasterGuard`.
- Test helpers: `tests/MasterFixtureMeshes.h`, `MasterIndependentCheck.h` (discrete steps, not continuous).
- Licences: Manifold Apache-2.0; Clipper2 licence file present in its source; notices in `native/packaging/THIRD_PARTY_NOTICES.txt`. No library added.

## Fixture manifest (step 007)

| SHA-256 | Triangles | File | Expected class |
|---|---:|---|---|
| `0b3032280fb6dbb882f7a0389e36af0946f8b505ebecfcc0703f98350726fdce` | 242,884 | `D:\Downloads\Tubby Duck (No Supports) - 7380978\files\Tubby_Duck_in_Parts.stl` | unknown; never planned |
| `a62f8b798c6eb7378056ffa6e9d98677f54c66eea85472bbeb09efb4b4366155` | 127,752 | `D:\Downloads\MBK-161 (late) armoured motor gun boat - 7380393\files\MBK-161.stl` | self-intersecting input |
| `5835f600e4ec394bd4e4d9a489628c170cf2328d02e91b1dc8e89db3d2cb7ca3` | 242,884 | `D:\CraftNative\temp\duck\duck_smooth10.stl` | derived duck; not used |
| `a78454a98351cb7574ce423b425d96033c554285bdde74d64a7aa6a71e7ba470` | 242,884 | `D:\CraftNative\temp\duck\duck_smooth100.stl` | derived duck; not used |
| `8b7993f9d72ef486a7ba3bf4f6b56aa7d61229fc7edaf0132581906f4ee21a5a` | | `native/tests/fixtures/models/bracket.stl` | app fixture |

Generated families (box, sphere, torus, ring, gear, mushroom, spool, blob, wavy plates, knife-edge lenses, cross-holed cube, hollow sphere, linked rings) are in
`tst_master_fixtures.cpp` with fixed seeds in the source. Not found: the files behind the historical small/medium/large cup and gear timings, and the input of the
reported "37 triangles" error.

## Baseline (steps 006, 009, 010)

- 13 focused suites passed (`LOG\006-ctest-baseline.log`). Fixture report `LOG\009-baseline-fixtures.json`: 208 records, one holdout failure
  (thin-rim lens, wavy underside #5: success published, independent check finds 0.013241 mm^3), process peak 769 MiB, sum of plan times 907 s.
- Three runs each, `LOG\measurements.csv` (script `LOG\measure.ps1`, frozen binaries `LOG\bin-baseline\`):

| Case | Wall s | CPU s | Peak working set MiB | Threads | Outcome |
|---|---|---|---|---:|---|
| duck | 69.6 / 70.4 / 75.8 | 69.1 / 70.3 / 75.7 | 205 | 5 | `no_feasible_plan` |
| boat | 23.8 / 24.1 / 24.2 | 66.6 / 68.0 / 68.6 | 267 | 12 | `invalid_input` |
| dense sphere | 6.8-6.9 | 6.7-6.9 | 177 | 5 | success |
| torus | 1.07-1.09 | 1.06-1.11 | 27 | 5 | success |
| wavy plate | 6.7-6.9 | 6.7-6.9 | 64 | 5 | success |
| hollow sphere | 6.9-7.0 | 6.9-7.0 | 44 | 5 | witnessed obstruction |

Warm file cache; no other heavy job started by this work; other desktop applications were open and load was not controlled.

Bottlenecks, duck (`LOG\008-trace-duck-baseline.log`, about 75 s): preflight 1.5 s; axis scan 3.4 s; coverage 1.9 s; **curved height-field search about 67 s**
(about 17 s over six axes, about 50 s in four refinements). Boat: surface rebuild about 22 s of 24 s. Curved successes spend most time in release sweeps
(not broken down per sweep). Transport and viewport costs: not measured.

## Changes made

| Area | Change | Files |
|---|---|---|
| Preflight completeness (027) | an unfinished pair check is an error; outcome `resource_limit/preflight_incomplete`; budget is a parameter | `MasterPlanning.*`, `MasterTwoPart.cpp` |
| Neighbour overlap (026) | `adjacentTrianglesOverlap` for pairs sharing a vertex or an edge | `TriangleIntersection.*`, `MasterPlanning.cpp` |
| Sweep threads (014-016) | joined; stop on cancel; one mutex when a solid would be shared; a stalled kernel call ends the plan (`kernel_stalled`) | `MasterTwoPart.cpp` |
| Contact film (075) | `isContactFilm`: the old mean-thickness rule, plus every edge-connected body on its own (floor 0.01 mm) | `MasterTwoPart.*` |
| Job time budget (013, 016) | `MasterMoldEngineHooks::deadline`; one `throwIfCancelled` replaces four copies; outcome `resource_limit/deadline`. The app passes its own timeout, less a margin of at most 5 s, to the worker as `budgetMs` (none under 20 s) | `MasterEngine.h`, `MasterTwoPart.cpp`, `GeometryWorker.cpp`, `AppControllerMaster.cpp` |
| Seam solver speed (048) | the clipped footprint is a fixed-capacity polygon instead of a heap vector; a box that cuts nothing is skipped; same arithmetic | `MasterTwoPart.cpp` |
| Tests | preflight budget, neighbour cases (three scales, tilted), film cases, sweep cancel, stalled-sweep subcode, spent budget, worker budget | `tst_master_twopart.cpp`, `tst_master_split.cpp`, `tst_geometry_worker.cpp` |

### Failed attempts (kept as negative results)

1. Local thickness by sampling with the inside/outside vote: rejected good plans (the vote is unreliable on a scattered sheet of films). Removed.
2. Local thickness by sampling halfway to the first hit: a film whose faces coincide in float32 was read as a lump; `feasible-holdout / frustum #2` went from
   0.12 s to a search of more than two minutes, and the fixture suite ran about 113 minutes without finishing. Removed, with the ray query added for it.
3. A 1 um floor for the local limit: refused a releasable curved plan over micrometre wedges. The floor is 0.01 mm.
4. A stall watchdog that read Qt's `-o` log: Qt holds it exclusively. It now follows the planner trace (`LOG\find-stall.ps1`).

### Verification after the changes

- `LOG\stall-fixed-full.json`: all 208 records have the baseline outcome and pass flag; sum of plan times 902 s (907 s); process peak 769 MiB (769 MiB).
- `LOG\097-ctest-rest.log`: the other 54 of 55 CTest entries pass. The fixture suite was run directly, not through CTest, after the fix.
- Duck preflight: unchanged verdict (41 contact triangles), 2.1 s against about 1.5 s. Boat: 582 flagged triangles against 209; still refused.
  `LOG\adjacency_oracle.py` (exact rational arithmetic, welds by exact position) finds 983 crossing neighbour pairs on the boat, 625 triangles deeper than 1 um,
  and none on the duck deeper than 1 um.
- The duck was re-measured on the final build (below). Boat, one run (`LOG\final-boat.txt`): still `invalid_input`, 25.5 s (baseline 23.8-24.2 s), 582 flagged triangles.

### Seam solver speed-up (step 048), measured on the final build

| Case | Before | After |
|---|---|---|
| duck, wall / CPU s (`LOG\measurements.csv`, one run each) | 68.9 / 68.8 | 19.0 / 16.9 |
| duck, planner time of two further runs (`LOG\047-duck-2.txt`, `-3.txt`) | | 16.7 s, 16.8 s |
| wavy plate, wall s (3 runs) | 6.4-6.6 | 5.7-5.8 |
| rotated wavy plate, wall s (3 runs) | 8.3-8.6 | 7.6-8.0 |
| fixture suite, sum of plan times (`LOG\stall-opt047.json`) | 907 s (baseline) | 791 s |

Peak memory unchanged (duck 205 MiB; fixture process 770 MiB against 769). The 12 search-log lines of the duck are identical before and after
(`LOG\047-duck-before.trace`, `-after.trace`). All 208 fixture records have the baseline outcome, pass flag and detail text. The duck is still `no_feasible_plan`.

### Unexplained intermittent failure

`tst_master_split` failed once under CTest on the final build (`LOG\047-ctest-rest.log`, 43.7 s, no assertion text captured). It then passed 8 direct runs,
9 CTest runs, 25 repeat-until-fail runs and a second full run of the 54 entries (`LOG\047-ctest-rest-2.log`). Which test function failed is unknown, so
neither a pre-existing flake nor a fault of these changes can be ruled out. One candidate, unproven: the stalled-sweep test sets a 1 ms limit, and a wait that
wakes late can find the sweep already finished (the old `wait_for` code had the same property).

### Limits of the changes

- The budget is checked between kernel calls; the preflight and a single Boolean can overrun it. The application's process kill remains the hard limit.
- The budget has been tested in the planner and through a worker job, not by driving the application to a real timeout.

- A hook fused into the same edge-connected body as a film is still averaged away (as before the change). A test case for it was written and then removed.
- The profile's thin-column allowance (up to 0.2 mm on adaptive seams) is unchanged; the lens #5 disagreement is still open.
- A stalled kernel thread stays until its process ends. In the application that is the worker; a library caller keeps it.
- `frustum #2` is a holdout fixture: reported, not asserted. No gating test pins that regression.

## Second round (after `a23f9bf`)

- **Fidelity (081).** `maxDeviationMm` was an average; it is now `meanDeviationMm` (still the gate, tolerance 1e-3 mm). New `sampledMaxDeviationMm`
  (5,000 samples per surface, reported, not gating, not a bound) in the plan, wire and export manifest (`deviationMm` keeps its meaning). Control: a pin lost
  from a 20 mm ball gives mean 0.0002 mm, sampled maximum 2.016 mm. The reference is the prepared part plus inlet, not the unrepaired source.
- **Release reports.** Each release check states the overlap counted as contact and the film limit; assembly contact and the sampled maximum are in the plan's
  residual uncertainty. One trace line per sweep gives opposing faces and milliseconds.
- **Stall recovery (019).** The stalled-sweep test now plans a second part in the same process and requires success.
- **CTest output.** `QT_FORCE_STDERR_LOGGING=1` so that a failure's assertion text is captured next time.
- Verification: 54 CTest entries pass (`LOG\081-ctest-2.log`). Fixture suite with 30,000 fidelity samples: all 208 records as baseline
  (`LOG\stall-fid081.json`). Re-run on the committed source (5,000 samples, `01889d5`, clean tree, `LOG\stall-committed-01889d5.json`): all 208 records have
  the baseline outcome, pass flag and detail (178 successes; the one failure is lens #5); sum of plan times 792 s (baseline 907 s), slowest 77 s, process
  peak 768 MiB (769). Medians of the quick classes are up to 27 ms higher than baseline; dense median 2.4 s (2.0 s).
- Cost: fidelity stage on the dense sphere 2.18 s -> 2.44 s (`LOG\081-dense-*.trace`); test wall time 6.6 s (frozen baseline, same day) -> 7.4 s, the rest
  being the neighbour check in preflight and variation.

### Owner decision needed (075): how much overlap is "contact"?

On adaptive (thin-column) seams a sweep overlap whose films are on average up to **0.2 mm** thick (`2 * thinColumnToleranceMm`) is counted as contact and the
release is reported verified. In the fixture suite 185 release checks used a limit of 0.1 mm or more, 43 of them wrote off more than 0.01 mm^3, and the largest
single write-off was 0.32 mm^3 (`LOG\stall-fid081.trace`). Thin-rim lens #5 (`LOG\075-lens5.trace`): up to 0.20 mm^3 on one release; the independent check, with
a 0.01 mm^3 limit, finds 0.013 mm^3 and rejects it. Rigid halves do not give way, and nothing here shows that such a part demolds.

Options, none taken: (a) keep the allowance, now disclosed on the plan; (b) report such plans as unverified; (c) lower the allowance and measure how many
thin-column successes are lost. (b) and (c) change which parts succeed, so they need the owner's approval.

### Decision (owner): option (a), keep the allowance

After the measurements below the owner chose (a). The (b) code was discarded (copy: `LOG\option2-allowance-unverified.patch`). Consequences, open:

- The directive's rule "never output unverified success" is **not met** on adaptive (thin-column) seams: overlap in films up to 0.2 mm is certified. Each
  release check and the plan's residual uncertainty state how much.
- Thin-rim lens #5 still succeeds while the independent check rejects it.
- No physical trial shows that such a part demolds. Print and test one before relying on it.
- Closing this needs a seam builder that does not cut into the product.

### Option (b) tried: measured, then discarded

The owner chose (b). Implemented in the working tree (`MasterTwoPart.cpp`): contact only at kernel resolution; anything more within the old allowance is
`unresolved_verification/thin_column_allowance`. Parts without an adaptive seam are unaffected. Results (`LOG\stall-opt2.json`, `LOG\075-opt2-ctest.log`):

- Fixture successes 178 -> 148 of 208. **Every thin-column success is lost**: `curved-thin` 12/12 -> 0/12, `curved-holdout-thin` 17/18 -> 1/18 as expected,
  `feasible-curved-fill` 8/8 -> 7/8. 29 end in `thin_column_allowance`, 1 in `kernel_stalled`.
- Gating tests fail: two functions of `tst_master_fixtures`, and `tst_master_split::aHollowSphereGetsMastersForItsTwoBowls`. The other 53 CTest entries pass.
- Some refusals are tiny: the hemisphere bowls are refused over 9e-5 mm^3 (seams without an allowance are already held to this).
- Process peak 769 MiB -> 7,004 MiB. It is level until the stalled sweep (record 199, knife-edge/thin-rim holdout), then rises about 1 GiB per later record.
  Inferred, not isolated: the abandoned kernel thread keeps allocating. In the application the worker process ends after a stall.
- Plan times: sum 907 s -> 737 s, none over 180 s.

No test expectation was changed. A volume threshold between (a) and (b) would be a new manufacturing rule and has not been invented here.

## Third round: preflight broad phase (025)

Large triangles (over 2,048 grid cells) were compared with every triangle. They are now looked up in `core/geometry/TriangleTree` (it replaced `BoxTree`; closed boxes, so the same
overlapping pairs are tested). Preflight alone, generated closed meshes (`LOG\gen_tiers.py`; one run each; `LOG\025-*.txt`):

| Mesh | Triangles | Frozen baseline | Before this change | After |
|---|---:|---:|---:|---:|
| sphere | 249k / 497k / 998k | 1.2 / 2.5 / 5.7 s | 2.1 / 4.6 / 10.1 s | 2.0 / 4.2 / 9.8 s |
| plate with a fan of large slivers | 253k / 506k / 1,008k | 4.7 / 13.6 / 39.7 s | 7.1 / 17.6 / 44.1 s | 4.8 / 9.8 / 19.0 s |

All six are `valid` and fully checked before and after, so counting neighbour pairs toward the pair budget refused none of them. Boat (582 flagged) and duck
(41 contacts) unchanged. Peak memory of baseline and current binaries matched (175 / 340 / 675 MiB spheres) before this change; not re-measured after.
Differential test of the tree against brute force: `boxTree_findsExactlyTheOverlappingBoxes`. 54 CTest entries and the preparation and dense fixture groups
pass; the full fixture suite was not re-run.

**Open:** the neighbour check (026) costs about 4 s per million triangles on the sphere. An early exit in the predicate gave 3 % and was removed; where the
time goes has not been profiled.

## Fourth round: a faster release check (069-080) — not achieved

**Continuous check (069, 071, 072).** For a rigid translation, bodies that do not overlap at the start collide exactly when obstacle material lies ahead of
moving material on some line along the motion; comparing the trailing faces of one with the leading faces of the other over their shared footprint decides it
without time steps or Booleans. Implemented and now kept as test code (`tests/TranslationClearance.*`). Controls: pocket, rounded walls, thin sheet 500 mm
away, lip, tapered socket, and 37 blocked / 735 clear motions of random boxes with exact depths.

**Shadow comparison (079), 1,076 release sweeps of the fixture suite** (`LOG\stall-shadow079.trace`, `analyze_shadow.py`): all 833 verified sweeps with no
contact written off are clear (<= 8e-6 mm); both blocked sweeps are found; one sweep the current check calls unverified over 1e-5 mm^3 is clear (not
investigated further). Time 44 s against 272 s, slowest 1.1 s against 44.8 s.

**Why it was not promoted.** It reports how far material travels before a line clears, not how thick the interference is, so it cannot apply the owner's film
rule: 52 sweeps verified today with films report more than the film limit.

**Two ways of using it to cheapen the sweep, both rejected:**
- run the sweep only when the check finds something: slower (315 s against 272 s), because 270 s of sweep time is in releases that do overlap;
- sweep only faces with moving material behind them: identical overlap volumes, sweep time 272 -> 250 s, plan time 792 -> 732 s, but
  `curved-holdout-thin / knife-edge lens, wavy underside #1` went from success to `kernel_stalled` (reproduced 2/2: the different prism grouping hits a
  looping kernel Boolean). Removed; copy in `LOG\option-exact-reach-filter.patch`.

The production release check is unchanged. A faster one needs a measure of film thickness that does not come from the Boolean overlap (for each line, the
length of moving material that has obstacle ahead of it), or a replacement for the film rule.

### Column thickness measurement (073, 075), shadow only, not enabled

For sample lines in each interfering overlap: the length of moving material that has the obstacle ahead, times the larger |n_z| of the two faces
(`TranslationClearance::columnThicknessMm`, test code). Lines that do not enter and leave the body equally often are discarded (9 samples in 7 sweeps; without
this check three plain-contact releases read 1-4 mm). Compared against the production sweep on 1,076 release sweeps (`LOG\stall-column2.trace`,
`analyze_column.py`), passing when the figure is within the sweep's film limit (or 1e-5 mm):

| Current verdict | Sweeps | Measurement passes | Measurement refuses |
|---|---:|---:|---:|
| verified | 1,073 | 1,059 | 14 |
| blocked | 2 | 0 | 2 |
| unverified | 1 | 1 | 0 |

- Of the 14: 13 are adaptive-seam sweeps verified with films, with column figures of 0.2-0.9 mm against the 0.2 mm limit; 1 had no film written off.
- Time 60 s against 279 s for the sweeps; slowest 1.3 s.
- Blind spot, pinned by a test: an overlap sideways along a wall parallel to the motion reads as the wall's height. Whether any of the 14 is that blind spot or a
  real interference the volume rule averages away is **not known**: it needs a third, independent measurement.
- It is a maximum over samples, where the current rule is a mean per body: stricter by construction, and a sample maximum can miss a thicker spot.

**Not enabled.** Replacing the sweep with this would change the verdict of 15 of 1,076 sweeps (14 new refusals, 1 new pass), i.e. change the film rule the owner
chose. A sweep verdict is not a plan outcome: how many plans would change was not measured.

Owner decision: work on the release check stops here. The production sweep stays; the speed gain of 069-080 is recorded as not achieved.

## Fifth round: safety and resource limits (013, 017, 012)

**One job budget** (`MasterMoldEngineHooks`): cancel token, deadline, `memoryLimitBytes` (private bytes of the job's process), `maxThreads` (release sweeps).
`jobStopCode` / `throwIfCancelled` check all of them in one place. Outcome on a spent budget: `resource_limit/deadline` or `resource_limit/memory`.

- Memory is checked wherever cancel is, plus reservations before the coverage bitsets and the surface-rebuild lattice. Sweep threads are reduced when the
  room left is small (150 MiB per thread: an allowance, not a measurement).
- `std::bad_alloc` now passes through the handlers that turn errors into failed candidates. Before, running out of memory while building was reported as a
  geometry failure and the search carried on.
- The application passes the worker a limit of four fifths of the free physical memory, never less than the estimate that let the run start
  (`memoryLimitMb` in the job; none if free memory cannot be read).

Verification (`LOG\013-ctest.log`, `017-*.txt`, `012-app.txt`):
- tests: spent budget before and during a plan; `bad_alloc` thrown while building and while verifying; one sweep thread gives the same plan fingerprint;
  a worker job with an 8 MiB limit returns `resource_limit/memory`;
- cancel, reset, importing another model, the time limit and destroying the controller each leave no child process (counted with the Windows process list;
  each case first requires that one exists);
- 54 CTest entries pass; fixture suite: all 208 records unchanged (`LOG\stall-budget013.json`), process peak 769 MiB. Sum of plan times 853 s against 792 s
  in the previous run, with no memory limit set in the suite; not repeated, cause not established;
- duck through the application with the limit active: 16.8 s, worker peak working set 270 MiB (`LOG\017-duck-app.json`).

Limits: one kernel call can overshoot the memory limit, and a kernel allocation failure may surface as a fault or a worker crash rather than `bad_alloc`.
The thread cap does not cover the kernel adapter's own level-set threads. Allocations bounded by existing caps (adaptive seam leaves, sweep prisms, column
census) have no reservation of their own. The reduced-thread path under low memory has no dedicated test. "Application closes" was tested by destroying
the controller, not by closing the window; CPU use after a stop was not sampled (the process is gone).

## Sixth round: mesh repair (028-031)

**Anatomy** (`LOG\mesh_anatomy.py`): the boat and the duck are each one closed, manifold, consistently wound body. The boat's only defect is crossing surfaces.

**Why the boat's rebuild is refused, and rightly** (temporary diagnostic, `LOG\030-boat-diag2.err`): lattice of 320 cells, deviation 1.834 mm, budget 0.85 mm.
Of the sampled original points farther than the budget, all lie inside the rebuilt solid; by winding number **1,040 are on the original's true outer
boundary** (worst 1.816 mm: gaps narrower than the lattice were filled) and 344 are buried overlap. The rebuilt surface itself is everywhere within budget of
the original. So the refusal is real shape loss, not a measuring artefact.

**What fixing the boat needs (030):** cutting the crossing surfaces of one body against each other exactly (a mesh arrangement with winding-number
classification). Neither the kernel nor anything in the project does that. It means a substantial new exact-predicate algorithm or a new library, which needs
the owner's approval.

**Repairs added (029),** `core/master/MeshRepair`, on a private copy, no vertex moved, added or merged: duplicate faces listed once; a minority (under a third by
area) of a body's faces turned the other way are reversed; revalidated by preflight; the counts and area are a plan warning. Refused as before: holes, edges
with more than two faces, a body with comparable orientations, an entirely inverted body. A duplicate face previously ended in a confusing construction failure.

**Far from the origin (028):** from 10,000 mm releasable shapes became unverifiable or planless (the kernel stores float32). Models whose centre is beyond
500 mm are now planned in a frame shifted by whole millimetres (exact subtraction) and the halves, print transforms, flat seam offset and failure region are
returned to the model frame. Control: box and torus at 10,000 and 100,000 mm give the same outcome code as the same coordinates brought back, with matching
half volumes, bounds and print placement. The kernel does offer `MeshGL64`; the shared adapter feeds float32 like the reference, and direct Mold uses the same
adapter, so it was not switched.

Verification: 54 CTest entries pass (`LOG\029-ctest.log`), including the unchanged test that a box missing one triangle is refused; fixture suite: all 208
records unchanged (`LOG\stall-repair029.json`).

**Owner decision open:** should a hole of exactly one triangle be closed? The directive allows closing small boundaries when the closure is unambiguous; an
existing test states that closing is a choice and requires refusal. Left as refused.

## Seventh round: inlet, keys, print checks (062-066)

**Inlet (062).** The search built a cylinder and intersected it with the product for every position. Vertical rays over a `TriangleTree` of the triangle footprints
now skip positions whose disc centre or rim lies outside the product; an unsure ray defers to the Boolean, which still decides. Over the development, dense and
first holdout fixtures (91 searches, temporary counter): 12.8 s -> 0.17 s, worst 650 -> 24 ms, identical answer in all 91. Position order and sizes unchanged
(radius floor 1.2 mm).

**Keys (063).** Unchanged: three flange corners at half the margin, two pins one side and one the other. The margin check keeps each at least 1 mm from the
product's footprint and the envelope's edge. They are inside the single-body checks and the release sweeps. New control: half A turned half a turn about the
release axis clashes with half B (234 mm^3 on a box), so the halves assemble one way.

**Inversion (064).** Existing code, verified: one body per master, fill volume equal to its half, and the independent check seats each half flush in its master
across the fixture suite.

**Print fit (066).** The printer check compared width with width only. A master that fits turned a quarter about the vertical is now accepted and handed over
turned (mesh, bounds and print transform; a warning says so). Control: oblong bed, independent check on the turned plan, and refusal when neither way fits.

Verification: 57 planner tests, 54 CTest entries (`LOG\066-ctest.log`), fixture suite all 208 records unchanged (`LOG\stall-inlet062.json`); `feasible-dev`
p95 4.0 -> 2.6 s, `feasible-holdout` p95 3.9 -> 2.6 s; process peak 773 MiB (771).

Not done: minimum feature thickness is not checked (thin product details become thin master details); no draft is added to keys or walls; support needs are
not stated; vents are not generated, only warned about; no leak test of the containment; the turned-bed case is not exercised through export.

## Eighth round: containment, draft, print warnings (065, 066)

**Containment (065).** Each finished master's empty space (its bounding box minus the master) must be one body, open at the top, with walls at least the
declared 4 mm and floor at least the declared base under the key pits; otherwise `construction_failure/containment`. `MasterTool::minimumWallMm` is now this
measured figure. Controls: slot through a wall, enclosed void, lid, and a real plan.

**Draft (066).** Keys and sockets taper by `keyDraftDeg` (3, new profile field, in the wire format and staleness identity) with the same 0.25 mm radial
clearance at every depth. About 200 mm^2 of drafted surface per master; independent check passes. Containment walls stay vertical.

**Warnings (066).** Product walls or gaps under 1.2 mm (a short ray from sampled face centres, only between faces turned toward each other), and master
overhang steeper than 45 degrees over 1 mm^2. Warnings only.

**Owner decision:** keep the draft and accept the regression below.

**Regression:** `curved-holdout-thin / knife-edge lens, wavy underside #1`, success -> `unresolved_verification/kernel_stalled` after 67 s (reproduced).
Successes 178 -> 177 of 208 (`LOG\stall-draft065b.json`); suite process peak 773 -> 3,643 MiB, as seen before after a stalled sweep.
Isolated by temporary variants: it stalls at draft 0 and with the containment check off; it succeeds only with the old kernel-primitive keys. So the cause is
the new key mesh changing which prisms the release sweep groups together, which trips the kernel's looping Boolean. The caps were then triangulated as
minimal fans (kept on its own merits); it still stalls, and no further variants were tried, to avoid tuning a mesh to one fixture. The underlying kernel stall
is unfixed and other geometry changes could trigger it elsewhere.

Verification: 60 planner tests and 54 CTest entries pass (`LOG\065-ctest-final.log`). Nothing printed or cast: that draft helps parts separate is not tested.

## Ninth round: cleanup (088-093)

**Split (088).** `MasterTwoPart.cpp` (2,900 lines) was divided by moving its text into `PlannerCommon`, `MasterAxisSearch`, `MasterSweep`, `MasterSeamField`,
`MasterConstruction`, `MasterPreparation` and a 590-line `MasterTwoPart` (module table in `ARCHITECTURE.md`). `LOG\verify_move.py` against the committed file:
the only old code lines not found as before are two constants (now `inline`), three forward declarations and default arguments that moved to headers.

**Removed (089),** callers checked: `stableJsonNumber`, `stableHashOfJson`, `stableJsonVolume`, the `CRAFT_SWEEP_SERIAL` switch; stale comments about a
background thread and a flat-seam-only planner corrected. Kept: `MasterPiecesFlyout.qml` (the two-master panel), `masterOutcomeCodeFromName` and the outcome
codec (contract API, tested).
**Owner decision open:** `MasterPieces`, `proposeSplit` and `trapProfileAlong` (a piece planner, about 500 lines with its tests) have no caller outside tests.
The directive forbids a product-splitting workflow in this task and also says to preserve product-splitting functionality; not deleted without approval.
**Owner decision: keep it.** 089 therefore stays open.

**Export (091).** New test: a real plan is exported (STL and 3MF), each STL is re-imported, welded and found to be one closed solid with the planned volume
standing on the bed, with its working half seated in it through the plan's print transform.

**Docs (093).** Current module inventory in `ARCHITECTURE.md`, current risks in `RISKS.md`, the two repair reports marked historical.

Verification: 61 planner tests, 54 CTest entries (`LOG\093-ctest.log`, including the app smoke runs and direct Mold), fixture suite identical to the previous
run (`LOG\stall-split088.json`).

## Tenth round: fidelity, tolerances, memory, parallel work (082-087)

**Topology (082).** `surfaceTopology` (bodies, through holes). A rebuilt source whose make-up changes now says so in the plan warning: the distance budget
cannot see a hole through a sheet thinner than the budget (control). Warning only; the exact union path is not reported on.

**Tolerances (083).** `MasterTolerances.h` holds the fixed limits by kind (numerical contact, repair budget, print constraint, computation), values unchanged.
Metamorphic control: torus, frustum and cylinder at scale 0.5, 1, 3, tilted, at two tessellations, all succeed. Smaller epsilons remain at their use sites.

**Fidelity cost.** The mismatched volume is now A + B - 2 (A and B), one intersection instead of two differences. 500k sphere, alternated builds
(`LOG\ab-fidelity.ps1`): fidelity stage 26.1 / 26.7 / 27.6 s -> 15.6 / 17.2 / 17.9 s; planner 69-75 s -> 60-73 s. No gain on one 250k run.

**Threads (086).** The direction scan runs on up to 4 threads (the job's cap applies; serial under 20,000 triangles). Same plan fingerprint at 1, 2, 4;
28k-triangle scan 716 / 564 / 491 ms. CPU seconds were not recorded. The release and overlap Booleans were left serial (the kernel has crashed under
concurrency before).

**Large meshes (085), against the directive's provisional targets.** Generated spheres, one run each:

| Triangles | Planner time | Target | Worker peak working set | Target |
|---|---|---|---|---|
| 49k (through the app) | 5.6 s | < 5 s | 229 MiB | <= 300 MiB |
| 249k (through the app) | 27.8 s | < 15 s | 338 MiB | <= 750 MiB |
| 497k (library) | 60-73 s | < 30 s | not measured in the worker | <= 1.2 GiB |
| 998k (library) | 136 s | < 60 s | not measured in the worker | <= 2 GiB |

**Time targets are missed at every size.** A sphere has nothing to sweep: most of the time is the assembled-overlap intersections (25 s at 500k) and the
fidelity Booleans. Spheres are an easy shape; the duck (243k) takes about 17 s and finds no plan.

**Caching (084).** None added. Results are reused across jobs by the store's identity; whether repeated work inside a job (per candidate) is worth caching
was not measured.

**Test fix.** The worker-lifecycle test (012) counted every child process and failed once in a full run on its precondition; the other process was not
identified. It now counts only the geometry worker executable.

Verification: 64 planner tests, 54 CTest entries (`LOG\087-ctest-2.log`), fixture suite outcomes unchanged (`LOG\stall-tol082.json`).

## Close-out (094-100)

The owner asked to close out. **Final status: PARTIAL.** Report: `MASTER_MOLD_V3_REPORT.md`. The planner was frozen at `ebbfbfb` for these steps; nothing
found was fixed. Added: `tests/tst_master_campaign.cpp` (skipped without `CRAFT_CAMPAIGN_SEED`).

- 095: 39 fresh shapes; 32 feasible gave 30 verified successes and 2 refusals, 3 two-direction and 4 obstructed all refused, no false success.
- 096: eight cases, three alternated runs of the original and final builds (report section 4). Duck -76%, obstructed ball -54%, boat +9%.
- 097: 56/56 CTest entries in one run; package build and `verify-install.ps1` pass; MSI installer not run.
- 098: diff reviewed; exported masters checked by a separate script.
- Note: while analysing, one Python cache file was written into `D:\CraftNative\sdk` (tracked area of the release repository) and removed.

## After close-out: cup refusal fixed

Structural axes after the sampled ones for a curved seam; faces lying on a curved seam extended through it. 56/56 CTest, fixture outcomes unchanged, cup
regression test added. Merged-balls refusal diagnosed as a conservative seam solver, left open. Step statuses unchanged. Details: report addendum.

## After close-out: merged balls fixed

Symmetry-ring sweep, gated on the exact trapped-mold measurement. Corrects the earlier inferred cause (grid conservatism): finer grids do not help.
56/56 CTest, fixture outcomes unchanged, test added. Step statuses unchanged.

## After close-out: refused ring fixed

Last-resort rebuild with edges along the pull straightened within input resolution, only after a `sweep_interval` failure. 56/56 CTest, fixture outcomes
unchanged, test added. Step statuses unchanged.

## After close-out: thin-rim false success removed

Moved-apart overlap check (0.01 mm^3) on adaptive seams. Lens #5 now succeeds on another axis and passes the independent check; the 0.2 mm film allowance is
unchanged. 55/56 CTest in the full run, the one app-hover failure passed alone. Step statuses unchanged.

## After close-out: three-piece molds (stage two)

Acceptance rule 1 changed by the owner: A and B, plus up to three side cores. Built and verified for axis-aligned parts; a rotated part is refused. Step statuses unchanged.
## Ownership and the kernel's thread-safety contract (step 011)

**Who owns what, and who may outlive whom**

```
app process (UI thread)                    geometry worker process (one per job; ends after the job, or is killed)
  AppController                              planTwoPartMasters(engine, seed, profile, hooks)          [job thread]
   WorkerProcess  --- request bytes --->      |  engine: one IMeshGeometryEngine, owned by the job; its makePreciseTwin() for
   (kills the worker on cancel/timeout)       |  three-piece builds, owned by the planning call that made it
                  <--- result bytes ---       |  solids (SolidPtr = shared_ptr<ISolid> over a Manifold): copies share one node
                                              |
                                              +- direction scan: up to 4 threads, joined before the scan returns (no solids shared)
                                              +- release sweeps: run one after another (the six at once crashed the kernel, see below);
                                                 each sweep starts up to 8 chunk threads over ONE shared ChunkJob
                                                   ChunkJob (shared_ptr, held by every thread and by the sweep call):
                                                     faces, movingMesh, moving solid, pieces[], errors[], flags, mutexes
                                                     ownEngine  <- engine.makeThreadCopy()   (own object; the threads use this one)
                                                   each thread: its own private copy of the moving solid; when it cannot make one it
                                                   locks `sharedSolid` around its use of the shared solid
                                                 on a time limit the sweep sets `stop`, DETACHES its threads, returns kernelStalled and
                                                 the plan ends; the threads run on holding only ChunkJob (and so only their own engine)
```

- **Lifetimes.** The chunk threads are joined before a sweep returns, except after a stall, when they are detached: then everything they touch is owned by the
  `ChunkJob` they hold. Until this change that included a raw pointer to the caller's engine, which the caller may destroy as soon as the call returns; the
  adapter can now give each job its own engine (`makeThreadCopy`), and a thread that is given up on never touches the caller's. A kernel adapter that cannot make one
  (none exists) falls back to the caller's engine; the application is safe either way, because the worker process ends after a stall.
- **Lazy evaluation.** A Boolean result is not computed when it is made but when it is first asked for anything. The sweep threads force it (`volume()`) on their own
  thread, so the work and its failures are on the thread that owns them, not on the caller's later.
- **Not shared between processes.** Nothing from the kernel crosses the worker boundary: only bytes (request, result).

**The kernel's contract, read from Manifold v3.5.1 (the source in `deps\fetchcontent\manifold-src`, unmodified, `MANIFOLD_PAR=OFF`, no TBB)**

- There is no prose statement of thread safety in the README or the documentation; the contract is in the code and its comments. A `Manifold` guards its CSG node with
  a mutex (`pNodeMutex_`), takes it in the copy constructor, assignment, `LoadPNode` and `GetCsgLeafNode`; a leaf node guards its lazily realised mesh with its own
  mutex; an operation node publishes its cached result under its guard ("a concurrent eval of a shared op node can't tear it"); the execution context is read and
  written with atomic shared pointers. Copies of one solid share the node, so concurrent reads and concurrent use as an operand are meant to be safe.
- Global state: the circular-segment settings are plain statics; this code never calls them and always gives its own segment counts. `QuickHull` is documented as safe
  only with one instance per thread; hulls are not used.
- Two things were not found in the source and are only evidence: that **two threads evaluating Booleans against one shared solid** are safe in practice, and that
  six sweeps at once are. The first is covered by a stress test (below); the second **crashed** (an access violation in the kernel, on a thin-column fixture, 3 of 3 runs, also
  with private copies of the moving solid), and the cause was **not found**. The sweeps therefore run one after another, and a chunk that has to share a solid takes a lock.
  Read the contract as "reads and copies of a shared solid are guarded", not as "any concurrent use is safe".

**Evidence**

- `aSolidSharedBetweenThreadsGivesTheAnswersOneThreadDoes`: a lazily evaluated solid, queried and used as an operand from eight threads at once, 12 rounds; every answer
  equals the one-thread answer. 30 repeated runs, no failure.
- `aSweepThreadThatIsGivenUpOnNeverTouchesTheCallersEngineAgain`: an engine that holds a sweep prism back until told to go on; the sweep gives up and returns; the
  prism is let go; the thread finishes its chunk. With the change: 0 calls on the caller's engine after the return. With the thread using the caller's engine again
  (the earlier code): **4 calls** on it, so the hazard was real, and the test fails.
- Not covered: a destroyed engine actually being called (the test counts calls on a live one); the kernel's behaviour under memory exhaustion in a detached thread.

## The triangle oracle and the contact semantics (step 022)

**Oracle.** `tst_triangle_oracle` holds an exact-integer oracle that shares no code with `trianglesIntersect` / `classifyTriangleContact`. For two triangles with integer corners it
finds the whole intersection of the closed triangles (none, one point, a segment of positive length, a region of positive area) and whether each triangle has corners strictly on both
sides of the other's plane: by sides of the planes, the range each triangle covers along the line where the planes cross (exact fractions), and for one plane a separating-axis test with
the edges' normals (strict for "no common point", weak for "no common area") and a collinear-edge test for a stretch of contact. It is checked three ways: nine pairs labelled from the
picture, in both orders; a second implementation in another language (`scripts/native/triangle_oracle_crosscheck.py`: exact fractions, a segment against a triangle by barycentric
tests, segments in one plane in two dimensions, nothing shared with the C++ oracle) that agrees on whether the triangles meet for all 150,000 pairs; and, during this work, three
disputed pairs settled by hand in that Python code.

**Contact semantics, as measured on 150,000 pairs of triangles with corners on the integers 0 to 3** (every shared corner, edge on edge, corner on edge and coplanar overlap there is):

| What the closed triangles share | Pairs | `classifyTriangleContact` | `trianglesIntersect` |
|---|---:|---|---|
| nothing | 85,124 | None, all | false, all |
| a region of positive area (one plane) | 343 | Coplanar, all | true, all |
| a segment, both triangles strictly straddling the other's plane (a crossing) | 32,638 | Cross, all | true, all |
| a segment, not both straddling (an edge along the other triangle, or along its edge) | 6,190 | Touch, all | true, all |
| **one point**, both straddling (two edges crossing, nothing passing through) | 6,598 | Cross 5,054; **None 1,544** | true / false likewise |
| **one point**, not both straddling (a corner or edge on a face, a corner on a corner) | 19,107 | Touch 18,840; **None 267** | true / false likewise |

So the predicates are **exact wherever the triangles share a segment or a region** (every real crossing, every sheet lying on a sheet, every edge resting on a face), at the three
sizes (0.01, 1, 1000) and tilted for the labelled pairs. They are **not exact at an isolated point**: most such contacts are reported (as Cross when both triangles straddle, else Touch)
and about one in four is missed; a point contact is never taken for a sheet on a sheet. That follows `three-mesh-bvh`'s tolerance rules, which the preflight copies on purpose so
that it agrees with the reference on borderline pairs, so it was **not changed**. It matters little: a point contact cannot make a closed surface pass through itself, and exact
point contacts do not occur in float32 geometry that has been moved or rotated. The one case where it could matter, an edge-edge kiss reported as Cross, would be a false refusal of a
mesh whose edges touch exactly; none of the 208 fixtures or generated shapes does. Exact resting contacts (edge on face) keep their class only while the coordinates are exact, so
the labelled test tries them untilted at sizes that are whole numbers.

Test: the oracle test fails if the predicate is wrong (with Cross answered as Touch it reports 32,638 disagreements and the labelled pair at 0.01).

## One triangle tree (step 024)

**Before.** Two trees were built separately over the same triangles. `BoxTree` held boxes the caller had made (48 bytes a triangle, kept by the caller) and answered only "which boxes
overlap this box" (the self-intersection pass's large triangles, the inlet search, thin features, and two test helpers). `SignedDistanceField` had its own tree over a private copy
of every triangle (72 bytes a triangle) with the closest-point and ray queries inlined in it, and no cancellation point.

**Now.** `core/geometry/TriangleTree.h`: one immutable tree over a mesh's triangles, read-only after it is built, so any number of threads may query it. It holds nodes and an order
(48 bytes a triangle at most, 40 measured) and **no copy of the mesh**: it reads the caller's positions and indices (float or double). Queries: `queryBox` (closed boxes), `nearest`
(exact closest point of a triangle, with an optional bound, answers "nothing nearer" distinctly), `rayCast` (both sides of each triangle, forward only, with a minimum distance), and
a build `checkpoint` that is called about every thousand nodes and may throw (cancellation, time and memory limits). Visitors return false to stop. `SignedDistanceField` is now a
thin layer over it (it keeps only the float32-quantised coordinates the reference's attribute holds); the self-intersection pass, the inlet search and thin-feature search use it
directly; `BoxTree` is gone. Results do not depend on a tree's shape (a minimum, a sorted set of crossings, a set of overlaps), so the move leaves them unchanged.

**Evidence** (`tst_triangle_tree`): a cube whose distances, ray crossings and touching boxes are known from the picture; brute-force agreement on three soups of 3,000 triangles of
mixed sizes (boxes that touch exactly: 900 box queries, 900 nearest queries with and without a bound, 600 ray queries, a stopping visitor); the single precision form against the double
form over the same numbers; eight threads querying one tree; a build stopped by a throwing checkpoint (and that a 20,000-triangle build asks at least eight times); the memory per
triangle; an empty tree. 58/58 CTest, 208 fixtures unchanged (177 successes, only knife-edge #1 failing), the reference equivalence of the signed distance unchanged; test times within
noise of before (`tst_master_twopart` 243 to 253 s, `tst_master_split` 71 to 72 s, `tst_reference_equivalence` 2.3 to 2.0 s; one run each).

**Not done.** The self-intersection pass keeps its uniform grid for small triangles (the tree is for the large ones: step 025's measurement); no query needs a "nearest along a ray" or a
tree over moving geometry; cancellation inside a single query is by the visitor returning false, not a callback; the geometry kernel's own bounding-volume hierarchy (inside Manifold's
Booleans) is not ours to share.

## Computation frame, precision and metamorphic controls (step 028)

**What the directive asks.** Use a stable local origin and explicit units; avoid unnecessary float conversions; investigate the kernel's Float64 interface, otherwise isolate the Float32
ingress and validate the loss; keep transforms and output units accurate. Gate: translated, rotated and scaled equivalent fixtures, no lost small features.

**Kernel precision, decided.** Manifold has `MeshGL64`. The adapter's double-precision twin (`makePreciseTwin`, used by the three-piece mold) runs the whole of `tst_master_metamorphic` as
the single-precision engine does, to the same verdicts (155 s single, 132 s double on this machine; one run each). There is nothing in these controls that double precision fixes and single
does not, so the planner keeps the reference's single-precision engine and the twin stays for the shadow construction that needs faces to coincide exactly. The loss is at the ingress: the
model arrives as float32 (an STL), rounded at its own distance from the origin.

**What the controls found** (`tst_master_metamorphic`: six shapes moved 2.5 m, turned, and turned and moved 1.2 m; at half and double size; a plate with a pin 1.2 mm across and a hole 1.2 mm
across, probed at the middle of each, at nine placements; and the existing far-origin test). Five defects, none in the shapes' as-made plans:
1. *Planned in a frame at the centre, judged at the wrong resolution.* A model more than 500 mm out is planned in a frame at its centre, whose coordinates are small, and the input's rounding was
   then taken from the small coordinates: a turned mushroom 1.2 m away was refused (`blocked_release`, 4.4 mm^3). The seed now carries the largest coordinate of the model as received
   (`coordinateScaleMm`) and the input resolution is the larger of the two (2e-7 of it: 2.4e-4 mm at 1.2 m).
2. *Specks of no volume in a working half.* The removal of disconnected specks (under 1e-3 mm^3, one of -4e-10 mm^3 and 0.2 mm across was found) ran only on curved seams of the adaptive kind; it now runs for
   every seam, and says so in the plan.
3. *Flat faces taken for air traps.* A vertex was a "high point of the cavity" if every neighbour was lower, however little: on a flat face that was turned or far away, rounding makes some vertices that,
   and each got an air vent through the mold. A plate's hole 1.2 mm across was swallowed by one (a vent 2 mm across through the plug: the hole came out of the cast as a stem). A high point now has to be
   higher than its neighbours by the input's resolution. The vents' places are now in the plan's notes.
4. *Tipped walls taken for undercuts.* A pin 0.8 mm high is tipped by about 1e-4 of an angle by the rounding of a turned plate 300 mm from the origin; the fixed limit for "parallel to the motion" is 1e-5, so
   both the axis search and the release sweeps took its walls for opposing faces: no release axis (search exhausted) or a blocked release. A wall that leans by less than the input's resolution over its own
   height (and is within 0.1 of square to the motion) now counts as parallel, in the scan and in the sweep.
5. *A reproduction tolerance finer than the input.* The declared tolerance (1e-3 mm) is below what a float32 coordinate holds beyond about 5 m; a plan there was refused as "reproduction deviates beyond the declared tolerance"
   (`internal_error`). The tolerance of such a plan is now the resolution of its input, and the plan says so.

**A check that was missing.** The independent check and the plan's fidelity measure (the mean over the area, and sampled distances) did not notice the plate's lost hole. Every plan now
measures the largest connected piece of the difference between what the pieces reproduce and the product with its inlet and vents; one of 0.05 mm^3 or more that is not a film (twice its volume
over its surface more than 20 times the input's resolution) refuses the candidate as `lost_feature`, with its box. (On a plan whose total difference is below 0.05 mm^3 the two differences are
not taken: on a 500,000-triangle plan they cost 20 s.)

**Measured after.** All six shapes agree in verdict under every rigid motion and at half and double size (the pieces' volumes agree within 5 % under a translation: the seam may sit at another
equally good height), and every success passes the independent check; the plate keeps its pin and its hole at all nine placements, including turned and 1.2 m away, on both precisions. 59/59 CTest.
Both 39-shape sets unchanged (35 verified successes, 4 refusals, 0 false). The 208 fixtures: **178 successes and no failing fixture**: knife-edge lens #1, which had stalled the kernel, now passes (a
side effect of the walls that count as parallel; the cause was not isolated, and it is one fixture).

**The far-origin test was redesigned.** It asserted that a model 10 km out plans as the same numbers at the origin. They no longer do, on purpose: the far plan judges at the resolution the coordinates were
rounded at, the near one at a finer resolution than the same numbers have, and the near one can fail where the far one succeeds (a film of 0.004 mm^3). The test now checks that the far plan succeeds whenever the
near one does, that its halves are where the model is and its print transforms agree, and compares the two only when they chose the same axis and kind of seam.

**Not done.** No real model larger than the fixtures was tried far from the origin; a scale metamorphic set for the three-piece molds; an unrounded (double) input path from the file, which the application's
STL import does not offer; plans beyond 100 m were not measured (the far-origin test goes to 100 km, one box and one torus).

## The surface rebuild: lattice from the error budget, cost before work, a stop that is labelled (step 031)

**Before.** A source that crosses itself was rebuilt on a lattice of 320 cells along its longest side, then 240, then 420, whatever the model was; a cap of about 1.5 million cells (and a floor of
0.3 mm) was folded into the same formula; the third attempt and the stop after a miss of more than twice the budget came from one body (the boat), and nothing said which.

**Now.**
- The cell edge is **0.6 of the error budget** (`kRepairLatticeShareOfBudget`), or half the thinnest wall where that is finer, never under 0.3 mm (`chooseRepairLattice`), and the cells it makes are
  **counted before any work** (`latticeCells`: the grid is two cells wider on every side). Where the cap of 1.5 million cells binds, the finest edge the cap allows is used, and the log says that the budget
  is not what set it. The budget is a process-profile policy now (`repairBudgetShareOfLongestSide` 0.005, `repairBudgetFloorMm` 0.2: the same values as before), carried in the wire.
- **What the data say.** On a box with a patch of its top pushed through its bottom, at 20, 60 and 180 mm, with a budget of 3 % of the longest side: the same 145,119 cells at every size (edges
  0.36, 1.08 and 3.24 mm), and a sampled deviation of **0.79 of a cell** at every size (0.284, 0.851, 2.554 mm). A lattice rounds a sharp convex edge by about one cell on its own, whatever the crossing is
  (0.78 to 0.93 of a cell at the default budget, on the lattices the cap and the floor gave). So with sharp edges **a budget under a cell cannot be met by a rebuild**, which is what the default budget
  (0.5 %, 0.2 mm) is wherever the cap or the floor fixes the cell (every model over about 35 mm); the shallow crossing, 0.07 mm deep at 20 mm, is refused at the default budget at all three sizes for that reason alone,
  and the refusal now says so.
- **The stop is no longer one model's rule.** A second, finer lattice (0.7 of the first edge, or the finest the cap allows) is tried when the first misses the budget by less than twice (still a **budget
  heuristic**, labelled in the refusal: it saved attempts of 25 to 45 s on the boat); a third only on an **estimate**: a straight line through the two (edge, deviation) samples, extended to the finest
  lattice the cap allows, must reach the budget, and a refusal that stops there says "an estimate from two samples". If no finer lattice is affordable it says so and how many cells that is.
- The deviation is **sampled** in every message and log ("sampled, budget ..."); no message calls it a maximum or certified (tested).

**Tests** (`tst_master_repair`): the lattice rule at several sizes (small model gets the floor and meets the budget; 60 to 1620 mm all get the cap's cells, in proportion to the model; the thinnest feature sets
the edge when finer; a tight cap; the cell count); the shallow crossing refused at the default budget at three sizes with the reason; rebuilt at a 3 % budget at three sizes with the lattice and deviation
logged, the plan's note saying "sampled", the deviation 0.5 to 1.1 of a cell and 145,119 cells at each; a deep crossing refused at three sizes with the figures. 60/60 CTest; both 39-shape sets and the 208
fixtures unchanged (178 successes, none failing).

**Not done.** *Adapting only where necessary*: the lattice is uniform (a refinement near sharp edges and thin walls would reach a budget under a cell without 3.7e7 cells); the real boat (MBK-161) was not
re-measured, its file is not in the repository; one geometry family (a box with a patch pushed through) for the synthetic cases; and the rebuilt surface of a 3 % budget is then refused by the planner for
a different reason (no flat seam on a surface of marching tetrahedra), which is not a defect of the rebuild.

## The preparation campaign: controls, false accepts and rejects, repairs (step 032)

**What was run** (`tst_master_preparation`). Every control is labelled from how it was made, never from what the preflight says. 11 valid solids and near-touches (box, sphere, torus, cylinder, an L, a box with a closed cavity,
a thin-walled open box with walls of 2 % of its size, a box with a bump 1 % across, two boxes apart, two boxes 0.5 % apart, two boxes 0.05 % apart) and 9 invalid ones (a sphere with a missing triangle, one wound the wrong way, all
wound the wrong way, one doubled, a fin on an edge, a vertex pushed through, a NaN, two boxes overlapping, a post through a box), each at three sizes (0.5, 20 and 400 mm), unturned and turned, at the origin and 1.5 m from it: 240
meshes. The preflight must accept the valid ones and refuse the invalid ones; a near touch (or a touching assembly) in a model too small for the resolution of its coordinates must not be accepted as verified. Then the planner's side,
on one defect each, unturned and turned: what it repairs and says so, what it refuses and why.

**What it found.**
- **Two false accepts, four meshes, one cause.** A model 0.5 mm across, 1.5 m from the origin (coordinates rounded at 0.5 per cent of a triangle), with a vertex pushed through its surface, or two overlapping boxes, was accepted as valid with
  the warning "triangles rest on others without passing through them". The self-intersection pass forgives a touch by the coordinates' resolution times the triangle's lever, and at that size the resolution covers every crossing, so
  nothing was ever "crossing"; and two sheets lying on each other count only when they share a square of a thousand resolutions, which a model under four thousand across has none of. Both are now an **unfinished check**
  (`self_intersection_check_limited`, an error, the part not verified) whenever there are touches and the resolution is more than 0.5 % of a typical triangle or the model is under four thousand resolutions across.
- **One repair that did not hold.** The union of two overlapping bodies, turned, left slivers thinner than the weld distance (degenerate triangles, an edge used four times), and the planner then went on to a lattice rebuild and refused: turned overlapping
  boxes were refused where unturned ones were repaired. The union's own output (ours to clean) now has vertices within the weld distance joined and the triangles that collapse dropped; both are then repaired and planned.

**Counts after:** 130 valid controls accepted, 108 invalid refused, 2 too coarse to decide and not accepted: **0 false rejects, 0 false accepts**; the planner repairs 7 of its meshes (a triangle wound the wrong way, a triangle twice, two boxes
overlapping, unturned and turned, and a post resting on a box unturned) saying what it did, and refuses 7 (every triangle wound the wrong way, a missing triangle, a fin, unturned and turned, and the post resting on a box *turned*) with the subcode
`unrepairable` or `repair_refused`, never as a success; a NaN is refused at the door (`std::invalid_argument`).
**Performance:** the 240 meshes take 0.56 s in all, the slowest 7 ms; a 250,000-triangle sphere's preflight is covered by `preflight_aDenseMeshIsCheckedInBoundedTime` (steps 025 and 027).
61/61 CTest; both 39-shape sets and the 208 fixtures unchanged (178 successes, none failing).

**Not done.** *Remove duplicate helpers only after shared consumers pass*: not done, nothing was removed (the preflight's helpers are still used by the direct Mold's preparation too, whose own controls are outside this campaign);
a post resting on a box, **turned**, is refused (the union of faces that lie on each other, rounded to float32, leaves a crossing the preflight finds): a repair gap, refused and not accepted; tiny models far from the origin that only touch are now
refused as unverified (a model 0.5 mm across at 1.5 m cannot be judged, and says so); the controls are boxes, spheres and tori at three sizes, not a corpus of real models (the 208 fixtures and the generated sets stand for those).

## Phase 4 begun: where flat planning spends its time, and the axis scan (035)

**Baseline** (`tst_master_planning_bench`, the stage events a plan emits; one run each on the machine of this report, before this step). Share of a plan by stage:

| Shape (triangles) | Plan | Source check | Axis scan | Seam choice | Halves + masters | Release verification |
|---|---:|---:|---:|---:|---:|---:|
| sphere (2,208) | 0.34 s | 4 % | 7 % | 1 % | 14 % | about 40 % |
| sphere (39,600) | 4.5 s | 6 % | 6 % | 1 % | 12 % | about 45 % |
| sphere (229,440) | 26.2 s | 7 % | 5 % | 1 % | 12 % | about 45 % |
| wavy plate, curved seam (2,496) | 3.4 s | 0.4 % | 1 % | **40 %** | 6 % | 45 % |
| wavy plate, curved seam (14,880) | 6.8 s | 1 % | 3 % | **23 %** | 6 % | 55 % |

So the discovery of a flat seam (axis scan, offsets, ranking) is 5 to 7 % of a flat plan, and release verification is about half of every plan (Phase 7's subject, not this phase's). Where a flat seam does not exist the
curved-seam search is a quarter to two fifths (steps 039 to 042 and 044 are for that case). The axis scan itself ran at **32 to 35 ns per axis and triangle** (173 axes), at every size from 2,000 to 920,000 triangles.

**Step 035.** That cost was not memory (reading the triangles once per block of axes instead of once per axis changed nothing) but **branches**: the test of which way a face looks is unpredictable on a curved surface and
cost most of the time. The scan is now written without them (both comparisons are made for every triangle and the figures selected) and runs in blocks of eight axes over chunks of triangles. **4.5 ns per axis and triangle:
7 times faster** (229,440 triangles: scan 1,374 ms to 271 ms in a plan; 39,600: 256 to 42 ms; 9,216-triangle torus 95 to 14 ms). Held to the old scan: 4,554 axis scans (nine shapes, smooth, flat-faced, walls and turned, three input
resolutions) give the **same four figures bit for bit** (the reference copy of the old scan is kept in the test). 62/62 CTest, both 39-shape sets and the 208 fixtures unchanged (178 successes).
Not done in this step: SIMD by hand (the compiler's own is enough at this speed), a coarser proxy (034), the scan of the refined axes (they use the same function).

**What is next, by what the baseline says.** The cost that is left in flat planning is the verification and the construction (Phases 6 and 7). In Phase 4 proper the cost is in the curved-seam search and the census when flat planning fails: 039 to 042 and 044 are
where the time is; 033, 034, 036 to 038 and 045 are a smaller share and are for correctness and ranking. Step rows below are split to say so.

## Phase 4, the census that ranks axes when no flat seam exists (part of 042)

Where flat planning fails, the first thing the curved-seam search does is a census: the product is voxelised (128 along the longest side), 102 directions are swept over the voxels for the mold each leaves trapped, and the 5,400 pairs of directions
are compared as bit masks. It was **1.2 to 1.3 s of every such plan**, on one thread. Measured on a 128-cube grid, one thread: voxelising 2 ms, a direction's sweep 12 ms (102 of them: 1,229 ms), the pairs 0.4 s of memory traffic.

Three changes, none of which alters an answer:
1. **The direction sweep** keeps the same rule but works with fixed strides and tests the grid's bounds only on the edges of a layer: 12.0 ms to 6.1 ms. Held to the old sweep voxel for voxel: **14,364,396 voxel marks over five shapes, grid sizes that are not cubes and 36 directions each, all identical**
   (the old sweep is kept as the reference in `tst_master_planning_bench`).
2. **The directions are swept on up to four threads** (the job's thread cap applying; none for a grid under 300,000 voxels), each into its own mask: the result cannot depend on the number of threads.
3. **The pairs are counted tile by tile** (16 kB of each mask at a time, so that the tile stays in the cache) and the tiles are shared out between threads, each adding whole numbers into its own table.

Result (wavy plate, sphere, mushroom, torus; census alone): **1,671 / 2,468 / 2,487 / 1,122 ms to 318 / 535 / 576 / 250 ms** (2.7 to 3.0 times with threads, 1.7 times on one thread), and **the same census to the last figure** (every pair count, the best pairs and their order, the number of pockets: `QCOMPARE`d against the
one-thread run). 62 CTest programs: 60 pass first time, `app_smoke_focus` (a window timing test, passes alone, unrelated to geometry) failed once and `tst_master_split::aSpentTimeBudgetIsAResourceLimitNotAGeometryFailure` failed because it
assumed a plan that "takes several seconds" and gave it 1.5 s, which the faster plan now finishes inside: the test now measures the plan and stops it at 40 % of its own time (and says if the plan is too short to stop). Both 39-shape sets (35 verified successes, 4 refusals, 0 false successes) and the 208 fixtures
(178 successes, no outcome changed) are as before.

Not done: the voxelisation is already 2 ms; the seam search itself (the 23 to 40 % that remains in the curved-seam plans is the per-axis height-field solve and the construction that follows), and the progressive scheduling (044).

## Phase 7 begun: the read-back of the exported meshes (070, 078 in part)

The fourth round ended with the owner's decision that the release **sweep** (the film rule) stays as it is, and this step does not touch it or any verdict. What it takes up is the other half of release verification on a curved seam: the plan's own
exported meshes are read back and five overlaps are measured (each half with the product, each cast half with its master, the two halves with each other). After the census change this was **45 to 50 % of every curved-seam plan** (1.2 s of 2.4 s;
2.4 s of 5.4 s).

**Profile (070, for this stage; `tst_master_planning_bench::theReadBackOfAnExportedPlanOperationByOperation`, the same operations in the same frames as the stage, so that the sum is the stage's own time: 2,365 ms against 2,376 ms).** Plan of 14,880
triangles: building a solid from an exported mesh is 18 to 20 ms (about 5 % in all); the five Booleans are the rest, all of them between surfaces that touch, with overlaps of 1e-8 mm^3 and less: master and cast half 645 and 634 ms,
half and product 363 and 376 ms, the two halves 217 ms. Plan of 2,496 triangles: 354 and 333 ms, 69 and 68 ms, 205 ms. (Peak memory per Boolean not measured.)

**Change.** The five overlaps are independent, so each is now built from the meshes alone by whichever thread takes it, on that thread's own copy of the engine (no solid is shared between threads: the rule the sweeps follow), up to three at once (six at once crashed the kernel,
unexplained), fewer where the job caps its threads or memory is short, one on the caller's engine where the adapter cannot make a copy. Kernel faults are caught per pair. The answer is **read in the order the checks have always been made**, so the first refusal and its words
are what they were; a pair that refuses or fails stops the pairs after it that have not started (early exit, part of 078). Verdicts are decided by the same volumes against the same limits.

**Result.** Whole plans, one thread against default threads: 2,496 triangles 2,952 to 1,775 ms; 14,880 triangles 5,864 to 3,976 ms (32 to 40 % less); the pieces are identical to the last coordinate and index
(`theReadBackOnThreadsGivesTheSamePlanAsOnOneThread`). 62/62 CTest (the suite took 2,852 s against 3,158 s), both 39-shape sets (35 verified, 4 refusals, 0 false successes) and the 208 fixtures unchanged (178 successes).

**Not done, and said plainly.** The Booleans themselves are as slow as they were (a third of a second each on touching surfaces); the speed comes from running them side by side, which is limited to three threads and is no help on one core. Not tested: that a refusal
from each of the five overlaps is reported as before (they are decided by the same code in the same order, but there is no fixture that makes each fail). No change to the sweeps (the other 20 % of a plan) and no new verification method: 068, 071 to 077 and 079 and 080 stand as they were scored.

## Phase 7: the read-back of the exported meshes, each refusal tested (076, 077 in part)

The previous step left one thing untested: that each of the five exported-mesh overlaps refuses the plan at its own stage with its own words. The read-back now lives in its own unit (`MasterReadBack.h/.cpp`: the five pairs, the threaded
volumes, and `judgeReadBack`, the decision read in order), so that it can be tested without planning a part. `tst_master_readback` (six cases, the real kernel, cubes 1,000 mm^3 each):

- pieces that are apart: no refusal, every volume 0;
- **each of the five overlaps, made to fail alone**: half A and half B with the product and the two halves are refused at the working-mold assembly stage, each cast half with its master at the master-to-working-mold stage, each with its
  own words and the overlap volume (1,000 mm^3);
- a cast overlap is refused only above what it is allowed: 500 mm^3 passes at 600 and is refused at 400, with "(at most 400)" in the words;
- two refusals at once: the one first in the order of the checks is reported;
- a mesh that is not a solid is an error that is rethrown, ahead of a later refusal (the order the checks have always had);
- the volumes and the refusal are identical on one thread and on the default threads, with a different overlap in every pair so that a swapped or lost pair would show.

The words of the three refusals are those of the inline code that was moved (compared by eye against the old text and pinned now by the test). 64 CTest programs, both 39-shape sets (35 verified, 4 refusals, 0 false successes) and the 208 fixtures
(178 successes, no outcome changed) as before. One run of the suite was spoiled by the machine going to sleep for nine hours in the middle of it (a bench line reads 33,734,390 ms; the system log shows the sleep); the four tests it disturbed (the bench and
three window smoke tests) were run again and pass.

**What this is not.** Rows 076 and 077 ask for continuous release evidence on the exported meshes (the motion of each master and half, the assembly and the inverse registration). The read-back measures overlap **at rest** on the exported meshes; the release **motion**
is still judged on the kernel's solids, as before. So both rows stay FAIL: the part of them that was untested is now tested, the rest is not done.

## Phase 4, step 036: the flat-seam search does not depend on how the shape is turned

The candidate axes are the three world axes, the principal axes, the normals of the eight largest flat faces and 170 points of a hemisphere (the other hemisphere is the same seam with the halves exchanged: the scan along -u is the scan along u
mirrored). Whether that finds a flat seam wherever the shape is turned was not tested. `tst_master_directions` runs the planner's own axis search (candidate axes, one scan of every triangle, the four best refined) on seven shapes
whose flat seams are known, **as made, turned by 20 seeded random rotations (5 to 175 degrees about random axes), by a half turn about each of the three axes, and moved 800 mm from the origin** (24 turns each):

| Shape | As made | Worst change of relative seam width over the 24 turns |
|---|---|---:|
| box | feasible, width 1.0 of its extent, 3 feasible axes | 0.0000 |
| cylinder | feasible, width 1.0, 10 feasible axes | 0.0000 |
| frustum | feasible (zero-width seam), 3 axes | 0.0000 |
| mushroom | feasible, width 0.286, 10 axes | 0.0000 |
| ring (torus) | feasible (zero-width seam), 3 axes | 0.0000 |
| sphere | feasible (zero-width seam), 3 axes | 0.0000 |
| hexagonal prism | feasible, width 1.0, 5 axes | 0.0000 |

All 168 turned searches give the verdict of the shape as made and its seam width to 1e-3 of the extent (the measured change is 0). Also held: for every one of 1,179 candidate axes of these shapes the scan along the opposite sense is the mirror of the scan along the axis
(same verdict, same width, projections negated): the planner's use of half the sphere loses nothing. The symmetric cases (sphere, ring, cylinder, whose principal axes are degenerate) are among the shapes.

**Not done.** No oriented bounding box among the candidates (the principal axes serve), and the candidates are not ordered cheap-first (all of them are scanned, which after the scan change costs 5 to 7 % of a plan); the test is of the axis search, not of the planner's
whole outcome (which `tst_master_metamorphic` checks for three motions). The count of feasible axes is not rotation-invariant for the shapes with a free direction and is not asserted.

## Phase 4, step 037: the feasible seam interval, on analytic solids and on full geometry

The claim behind every flat seam: along a release axis u, a seam at height c releases both halves of the mold exactly when `lowerMm <= c <= upperMm` (the highest face looking down u, the lowest looking up u). `tst_master_offsets`, five solids built from
boxes so that the interval can be worked out by hand:

| Solid | Interval worked out by hand | Planner's interval | Seams inside (3 each) | Seams 1.5 mm clear of it | Seam exactly at each end |
|---|---|---|---|---|---|
| block 30 x 20 x 40 | [0, 40] | the same to 1e-6 | released | (the ends are the product's ends) | released |
| stem and cap | [20, 28] (the cap's underside, the cap's top) | the same | released | 18.5 blocked | released |
| two tiers | [0, 10] (off-centre in an extent of 20) | the same | released | 11.5 blocked | released |
| L bracket | [0, 10] | the same | released | 11.5 blocked | released |
| post with an arm | [30, 38] | the same | released | 28.5 blocked | released |

**Full geometry**: nothing in the second half of the test is taken from the interval. The mold block around the product is hollowed by it, cut at the seam, and the real production sweep is run on each half (the upper half up against the product and the lower half;
the lower half down against the product and the upper half): 15 seams inside intervals were verified with no overlap, 4 seams clear of an interval were blocked, and the 10 seams exactly at an end of an interval (faces touching along the cut) were verified with no overlap: the interval is closed, as the planner treats it.

**Limits.** Boxes and a few unions only (analytic, along z); the rotated and curved cases are covered by step 036 (the same width however the shape is turned) and by the fixtures. The interval is a necessary and sufficient condition for the halves' release in this model; whether the pieces built
around a seam are valid (keys, inlet, walls) is decided by building them. Not tested: seams only just clear of an interval (the 1.5 mm margin is deliberate: a closer test is a test of the film rule, which is the owner's).

## Phase 4, step 038: ranking offsets and seams, and three defects the ranking tests found in the search

`tst_master_ranking` (eight shapes: box, cube, stem and cap, two tiers, post with an arm, mushroom, cylinder, hexagonal prism) checks the ranking of the flat seams that are feasible:

- every offset of every ranked axis lies inside its axis's feasible interval (305 offsets), also for the post with an arm, whose interval [30, 38] is far from the middle (balance would prefer 19) of a part that runs 0 to 38: **hard feasibility is not traded for score**;
- the score of an offset is its three terms with their weights (0.45 clearance + 0.35 seam + 0.20 balance, to 1e-12), offsets of an axis are in descending score and distinct, axes are in descending best score with ties in the order the candidates were given, and two runs give the same lists;
- an off-centre interval (two tiers: [0, 10] of an extent of 20) gets its best offset by clearance inside it (5);
- turned (8 seeded turns each), the flat-faced shapes give the same best seam to 1e-4 in clearance and balance, 1e-3 in the length of its parting line and in its place in its interval, and the same score to 1e-3 (the measured changes are 1e-8 and smaller). The round and threaded shapes (mushroom, cylinder, prism) give the same interval; their score moves by up to 0.1 and the prism's best offset by 0.025 of its interval,
  because the seam term is normalised to the longest seam of all the axes kept, and which axes are kept depends on how a faceted round body is turned. That drift is measured and reported, not asserted (every offset is feasible either way).

**Three defects found, and fixed, by those turns:**

1. **The centroid offset was clamped onto an end of the interval.** For the stem and cap the centroid lies below the interval, so the offset sat at z = 20, in the plane of the cap's underside, where the "parting line" is the whole outline of that face (160 mm against 120 elsewhere). That number set the longest seam that every score is measured
   against, so scores read 0.275 as made and 0.033 turned. The offset is now kept inside the band the other offsets are drawn from (`MasterAxisSearch.cpp`, the coarse offsets).
2. **The exact face normals were dropped as duplicates of inexact principal axes.** An axis within 1.5 degrees of one already in the list is not added, and the principal axes came first. Where a shape is square or round in plan its principal axes in the plane are arbitrary: for the two tiers turned by 20.7 degrees they were 0.37 degrees off the sides,
   so the sides' own normals were dropped and **two of the three feasible flat seams were not found** (one feasible axis of three, a best score of 0.52 against 0.65). The face normals now come before the principal axes.
3. **A face's direction was the mean of everything in its 2-degree cell.** That reorder, on its own, lost the fixture `knife-edge lens, flat underside #1` (success to `unresolved_verification/exported_overlap`, the plan falling back to a curved seam with a 0.65 mm^3 overlap): the lens's dome leaves its flat underside tangentially, so the dome's triangles near the rim fall in the cell
   of the underside and pull its mean a fraction of a degree off its normal, and a zero-draft seam needs 1e-5. (Before the reorder the exact principal axis came first and hid it.) `faceDirections` is rewritten: within a cell the largest triangles seed the directions, a triangle joins the first direction it agrees with to 1e-4 radian, a flat face gives exactly its own normal and
   its own area, and directions that one face's triangles were split into by cell edges (or by the fold of a normal with a z within the noise of zero) are merged again. Pinned by `tst_master_directions::theNormalOfAFlatFaceIsExact...`: on the code before this step the flat face's direction is **off by 1.2e-4 rad** at a 113-degree turn, and now under 1e-6 rad at every turn. The lens fixtures pass again at 1.4 s.

Results: 67 CTest programs, both 39-shape sets (35 verified, 4 refusals, 0 false successes), 208 fixtures (178 successes, no outcome changed). The regression above was caught by the fixtures after the second change and was not in a committed state.

**Not done.** The score has three terms (clearance, seam length, balance); the step also names mating area, registration, inlet, print dimensions and material volume, which are not scored (the build decides them). The seam term's dependence on the kept axes is not removed. Defects 2 and 3 are measured on small solids and one fixture family; the other 207 fixtures did not change.

## Phase 4, step 039: what the voxel census can be trusted for

The census voxelises the product (a voxel is solid when its centre is inside), sweeps each of 102 directions layer by layer with the ray allowed to pass through either of the two voxels it lies between, and counts the mold voxels that cannot get out. It ranks the axes tried for a curved seam and
decides the words of a failure ("witnessed obstruction", or a search that ran out). `tst_master_voxel_agreement` asks every sampled mold voxel (about 100,000 per case) the same question the exact way, a ray from its centre to the product's surface in the triangle tree, and counts the disagreement. Five thick shapes at 64 voxels along the longest side:

| Direction | Leaked: census free, ray blocked (share of the voxels the ray finds blocked) | False: census blocked, ray clear (share of what the census calls blocked) |
|---|---|---|
| the six axes | 0 to 0.5 % (0 on flat-faced shapes; 0.51 % on a sphere, where a ray grazes a curve) | 0 |
| the eight cube diagonals | 0.3 to 2.7 % | 0, and 0.04 % on a ring (10 voxels of 25,903) |
| six other directions | **38 to 78 %** (pocket 50, sphere 68, ring 78, mushroom 69, slot 59; by direction 38 to 69 on the pocket) | 0 |

- **It leans toward free, and the lean is large off the axes.** The leak comes from the sweep's rule (a voxel is free if *any* of the voxels its ray may pass through next is free): a slanted ray slips through. The opposite rule (all of them free) measured on the pocket: leaks 0 to 0.6 %, but 15 to 35 % of what it calls blocked is clear. Neither is the truth; the truth lies between them.
- **A wall thinner than a voxel is not seen.** A cup with 0.05 mm walls in a grid of 0.8 mm voxels: 100 % of the voxels whose ray meets a wall leaked (sideways, and under the floor). (With 0.3 mm walls one voxel centre happened to fall in each wall and they were seen: what is seen depends on where the grid lies.)
- **A gap narrower than a voxel** between two slabs changed nothing: the slabs block what is behind them (0 leaked, 0 false along the axes).

**What follows for the planner (policy, not a new method).**
1. A **witnessed obstruction** ("mold is trapped for every pair of directions sampled") rests on what the census calls blocked, which the ray confirms in all but 0.04 % of the voxels at most: it stands, with the words it has ("evidence at the census resolution, which leans toward 'free'; not a proof").
2. The other side did not stand: "nothing is trapped ... so a two-part split probably exists" was said where the census leaks up to four fifths along an oblique direction and does not see a thin wall. The message now says that the census found nothing, that this is not evidence that a split exists, and the two figures above (`MasterTwoPart.cpp`).
3. The census stays what it was used for, **ordering** the axes tried; it was not removed (it costs 0.25 to 0.6 s after step 042 and its ordering is what the fixtures were measured with) and the ordering was not changed (it would change plans: the campaigns and fixtures are the check).

**Not done.** The ranking by the census was not replaced by ray queries (2 million rays for the census's directions is several seconds against 0.3 s), and no bound that adds the leak back to a trapped volume was made (the figures are per shape and direction: 38 to 78 %, not a constant). Tested at one resolution (64); finer voxels were not measured.

## Phase 4, step 040: the surface-column analysis, audited

`rankAxesByTrappedMold` casts one ray per cell of a grid over the product's footprint along an axis; the solid intervals of a column are the sorted crossings in pairs, and the mold trapped along the axis is the sum of the gaps between consecutive intervals. A point with product above and below it in its own column cannot leave along that axis in either sense, so every gap is blocked mold: the quantity is right in kind, and `tst_master_columns` checks it on analytic solids.

**Accuracy (measured, columns along the longest side).** A 40 x 40 x 30 block with a square tunnel through it (12,000 mm^3 blocked along z and along y, none along x): 12,000.0 and 0.00 at 20, 40, 80 and 160 columns. A round tunnel (polygon of 96, 4,520.7 mm^3 along z): error +2.10 % at 20 columns, +0.74 % at 40, +0.27 % at 80, +0.10 % at 160, +0.04 % at 320: it halves about 2.7 times for each doubling, the way a staircase around a circle does. The same tunnel turned 37 degrees and measured along the turned axis: 0.01 % apart. Production uses 80 columns.

**What the figure is, and is not.** It is an estimate, wrong by whatever the rays miss. A hollow narrower than a column and between two rays is not seen at any refinement: a tunnel 0.3 mm wide between the rays of a 1 mm grid gave 0.0 mm^3 at 40 columns, 0.0 with its edges refined four times, and 150 at 320 columns (true 120), because no region was seen to refine around. The audit therefore **separates two things** in the result (`AxisTrap`): the volume (`trappedMm3`, an estimate, never an exact figure) and a **witness** (`witnessGapMm`, `witnessAt`, `witnessedColumns`): a column whose line meets the surface an even number of times and leaves a gap of at least 0.001 mm between two solid intervals, so that the point at the middle of the gap is outside the product with product on both sides of it along that axis. A witness is a fact about one ray: it says that much mold is blocked there; its absence says nothing about places no ray went. Gaps under 0.001 mm are float rounding, not hollows: they are counted as `hairlineMm3` (still inside `trappedMm3`, as before) and are not witnesses (two blocks 0.4 micrometre apart: 0.36 mm^3 hairline, 0 witnessed columns; 0.5 mm apart: 450.0 mm^3, 3,600 witnessed columns, tallest gap 0.5000 mm). A column with an odd number of crossings (a grazing hit) loses its last crossing, as before; it is now counted (`oddColumns`; 0 of 5,024 on the dense sphere) so that a figure can say how many columns it could not use whole.

**Speed.** On a sphere of 159,200 triangles, 103 axes: 1.40 s at 80 columns and 1.73 s at 160 on one thread (14 to 17 ms an axis); the work was serial over axes. Each axis is its own grid over the same read-only mesh and is written to its own slot, so the axes are now shared among up to four threads (the job's thread cap applying): **0.41 s and 0.53 s**, with every figure equal to the one-thread run (`theSameFiguresComeFromOneThreadAndFromSeveral`, equality, not tolerance) and a deadline stopping it with the deadline code. A rebuilt column store was not needed: the rasteriser is not the cost.

**Adaptive sampling (opt-in, not used by the planner yet).** `ColumnOptions::refineFactor` measures again, with that many rays along each side, only the columns on the edge of a trapped region (a column whose trapped height differs from a neighbour's, the grid's outside counting as none). On the round tunnel at refine factor 4: 20 columns, +2.10 % to +0.27 % with 2,800 rays instead of the 6,400 a plain 80 columns needs for the same figure; 40 columns, +0.74 % to +0.095 % with 10,000 rays against 25,600; 80 columns, +0.27 % to +0.038 % with 37,600 against 102,400: **the figure of the finer grid for 37 to 44 % of its rays**, to the digit. It is not in the planner's calls: the figures it changes are inputs to the ring check and to a diagnostic, and a change of them is a change of plans, so adopting it belongs with step 041's ablation.

**Not done.** No certified total, and none claimed; no accounting of rays that run along an edge (the grid is jittered off the cell centres so that none is expected to); the split proposal (`proposeSplit`) still builds its own grids serially; one tunnel shape family and one dense mesh (a sphere, which has no trapped mold at all: the timing is of the rays, the accuracy of the tunnels).

## Phase 4, step 041: using the surface-column evidence in the axis order, measured

The question: should the exact trapped-mold evidence (step 040) order the release axes tried for a curved seam, or reject some of them, in place of the census's order alone? The directive's cautions are that a third expensive pass must not simply be appended and that a thin-column success must not be starved: the earlier attempt (a pass between pass 0 and pass 1 that tried the axes the exact ranking liked best) never produced a plan, and its time pushed a thin-column fixture past the limit after which no refinement starts.

**Where a plan's time goes (trace of the 208-fixture run, `CRAFT_MASTER_TRACE`, 188 plans, 64 of them reaching the curved search).** 54 succeed there: 27 in pass 0 (25 on the fifth axis tried, 2 on the seventh) and 27 in pass 1 (refinement of the first deferred axis, once on the fourth). 10 end with no plan, in 0.7 to 1.6 s each (11.6 s in all). For the 27 pass-1 successes the medians are: census 366 ms, pass 0 (all axes, one height-field attempt each, about 5 ms) 124 ms, axis refinement before the build 695 ms, **build to the end 30.9 s**. The choice and trial of axes is under 4 % of such a plan; the cost is the construction and its verification, which no axis order changes unless it changes which axis is built.

**Candidate design (variant 1).** Measure the exact trapped fraction (80 columns, threaded) of the axes about to be tried, and try first those along which none is trapped on the real surface (at most `provablyFreeFraction` of the product); no axis is dropped and the others keep their order. A conservative **rejection** was not built: the infeasible plans take 0.7 to 1.6 s in all, so there is nothing for it to save, and rejecting an axis on a gap is what the thin-column successes would be lost to. Variant 2 also handed the measured fraction on to refinement, which then treats such an axis as provably free and, as the code stands, skips its kernel stall check.

**Ablation over all 208 fixtures** (the three runs on one machine, one after another; plan times from the fixture report):

| | current order | variant 1 | variant 2 |
|---|---|---|---|
| successes | 178 | 178, no fixture changed | **kernel fault** (`curved-thin / thin-rim lens (1 mm rim), wavy underside #3`: `construction_failure/kernel_fault`, process access violation) |
| pass-0 winners, axes tried before the win (mean) | 5.15 | 3.44 (6 win on the first, 2 second, 5 third, 3 fourth, 10 fifth, 1 sixth) | |
| pass-0 axes tried in all | 454 | 408 (-10 %) | |
| census start to first build, pass-0 winners (mean) | 476 ms | 419 ms (the cost of the evidence included) | |
| all plan time | 1,197 s | 1,111 s (-7.2 %) | |

**What the table does and does not say.** The ordering does what it was built to do (fewer axes tried before the one that works) and changes no outcome. The saving is 57 ms on a plan of tens of seconds (0.3 %), and the 7 % in the total is **not a gain**: two runs of the unchanged order (the first two attempts at this ablation, in which the option never reached the planner because the fixtures pass their own profile, found when the search log had no line saying the evidence was used) differed from the baseline by +3.7 % and -7.3 %, so the noise between runs on this machine is of that size. Variant 2 shows the risk of the second use: the stall check it removes is what stands between a thin-rim lens and a kernel crash.

**Decision.** The default is unchanged (`axisEvidence = 0`): the evidence is not used to order or reject axes, because it saves nothing measurable and the one use that saved more was unsafe. Variant 1 stays as an opt-in profile level (`MasterProcessProfile::axisEvidence = 1`, tested in `tst_master_axis_evidence`; the fixture suite reads `CRAFT_AXIS_EVIDENCE` to repeat the ablation). Variant 2 was removed.

**Not done.** No rejection design was tried (see above). One cost model: the threaded exact test is a few milliseconds for a handful of axes on a small mesh and about 0.1 s for eight axes on a mesh of 160,000 triangles; the fixtures' meshes are small, so a dense mesh would take the evidence's cost up to the size of the saving. The campaigns were not run with the option on.

## Phase 4, step 043: refusing a candidate that cannot be built before it is cut

**What was checked, where.** A candidate's construction fails for a few reasons that depend on nothing it is about to build: the working-mold margin against the registration keys, the printer's build volume against the envelope, the keys against their draft angle, and a final-cast inlet whose base disc lies wholly inside the product. The first two were already made before any Boolean. The other two were not: the key-draft check and the inlet search were made after the two working halves had been cut from the product (two subtractions of the whole surface from a box), so a candidate with no inlet paid for the cut and was then refused. `findInlet` needs only the product, the axis and the profile, so it and the key-draft check now come first, before the stage "building the two working-mold halves" begins. They are the checks they were (exact, not estimates): the same candidates are refused for the same reasons (the three-piece build already did its inlet first). One order changed that a message can show: a candidate that has both no inlet and a seam field too small for the envelope now reports the inlet.

**What the traces say about the need.** In the 208-fixture run, 188 plans, the refusal that costs a candidate its build is almost always the inlet: 34 `no_inlet` lines (21 flat candidates, 13 curved), against 8 failures after construction that are release failures (`assembly_overlap` 5, `swept_overlap` 2, `sweep_interval` 1: found by verification after the masters exist, so not refusable early). Three plans refused a candidate for want of an inlet and still succeeded on another (the case the gate asks for), five ended without a plan.

**Measured on a frustum with two of its three candidates inletless** (`tst_master_early_rejection`, the same surface subdivided 0, 1 and 2 times): candidates that reached the working halves 3 before, **1 after**; the cut a refused candidate used to pay for was 1, 2 and 9 ms at 192, 768 and 3,072 triangles (about 3 ms per 1,000 triangles), so 2, 4 and 18 ms of plans of 112, 259 and 815 ms. Plan times before and after: 112 and 113 ms, 259 and 281 ms, 815 and 808 ms: **no difference that the noise of this machine (about 7 % between identical runs, step 041) lets one see**. The saving is real in the work done (the stage count) and below what a clock resolves here; it grows with the triangles, and a model of 100,000 triangles would save about 0.3 s per refused candidate by that rate, which was not measured.

**Controls.** A key too tall for its draft angle and a master too big for the printer are each refused with zero candidates reaching the cut; the viable candidate is still reached and passes the independent check. Fixtures: 208, 178 successes, none changed, none failing; the two campaigns (seeds `ebbfbfbc45e1bc34`, `07449162326dbdbd`; 39 and 39 rows) have no row that differs in outcome or verdict from the previous run. (The first run of the second campaign was left standing overnight by a machine that slept; its 20 rows agreed, and a rerun to the end agreed on all 39.)

**Not done.** No estimate-based rejection (an approximate printer fit, a minimum flange or feature size, a connectivity forecast): nothing in the traces fails for one of those before the Booleans, and a check that rejects on an estimate is what a thin-column success could be lost to. The failures that cost most (overlaps found in verification) cannot be known before the masters exist.

## Phase 4, step 044: scheduling the candidates

**What the planner already did.** Candidates are built flat first (at most `maxConstructedCandidates`, 6), then a curved seam is searched along the census's axes (pass 0), then the axes whose column gaps came closest are refined (pass 1, at most 4, none started after `refinementStartLimitMs`, 70 s), then the symmetry ring, a straightened last resort, the exact evidence and the side-core test. Over the 188 plans of the fixture run the search counts stayed inside those bounds: at most 6 flat candidates built, at most 11 curved axes searched, at most 4 refinements. Every phase wrote its reason for a refusal to the search log; the whole log was never summarised.

**What changed (each exact or counted, none a guess).**
1. **A refusal that depends on the profile alone ends the plan at once.** Registration keys too tall for their draft angle are the same for every axis, offset and curved seam, so nothing is searched: the plan returns that failure (`construction_failure/registration_keys`) before the axes are judged, instead of after a flat search, a census and a curved search that could not change it. (Tested: no "orientations" line in the diagnostics.) Default profiles are unaffected.
2. **An offset on an axis already refused for want of an inlet is skipped, not built.** The inlet depends on the product and the oriented axis, not on the offset, so the second and third offsets of an axis refused for it were certain to fail the same way and each took a place in the cap on built candidates. They are now logged as skipped ("the same axis, the same way up, was refused for want of an inlet, which does not depend on the offset") and do not count toward the cap, so the cap reaches further axes. On a box given an inlet no radius can satisfy: 6 built (each a different oriented axis, none repeated) and 3 skipped (`tst_master_early_rejection`).
3. **Time is reserved for building and verifying what a search finds.** When the job has its own deadline (the application gives one), no refinement, ring sweep, straightened retry, exact-evidence pass or side-core test starts in the last `validationReserveMs` of it (20 s by default); until now only the planner's own 70 s limit applied, whatever the budget. With no deadline nothing changes. Tested: with an hour of budget the clipped wavy plate is found by a refinement; with a reserve larger than the budget the refinement is not started, the log says why ("... in the last 7200 s of the budget (3599 s left), which a refinement needs to build and verify what it finds") and no plan is claimed.
4. **The schedule is recorded.** Every plan's log ends with a line of counts: flat candidates built (against the cap) and skipped as equivalent, curved axes tried, refined and built, and, with a deadline, the reserve. Counts only: the log is compared run to run and between processes (a first version carried seconds and broke the determinism test and the worker-equality test, which caught it), so times stay in the trace.

**Not done.** No dynamic division of the budget between flat, curved and direction-pair planning: the measured cost of every plan that succeeds is its construction and verification (median 31 s of 32 s, step 041), and a share of the time given to one candidate would cut short the thin-column successes (one fixture builds for 177 s); the caps and the reserve bound the search, the build is not interrupted. Equivalent curved axes were already removed (axes within 2 degrees are not tried twice).

**Checks.** Fixtures: 208, with 178 successes and none changed in the confirming run; both campaigns (39 + 39 rows) have no row that differs. One run of the full suite had a holdout fixture (`knife-edge lens, wavy underside #1`) end `unresolved_verification/kernel_stalled` (a release sweep that did not finish in 60 s, 19 of 20 chunks done); alone it passes both as a development and a holdout fixture (116 s and 255 s: the same fixture took 82 s and 177 s in other runs). Kernel stalls under load are known and not explained (steps 011, 014); this one was not reproduced and is not attributed to the scheduling.

## Phase 4, step 045: flat planning verified

**Controls** (`tst_master_flat_controls`): seven shapes whose parting plane is known to exist (a box, a tapered frustum, a chamfered cylinder, a washer, a ring (torus), a 12-toothed gear, a flanged body whose seam is off the middle), each as made, turned 47 degrees, moved 1.2 m, at half and double size, and turned and 100 mm away; the box also cut into 4, 16 and 64 times the triangles (48, 192 and 768). Every one is planned and passes the independent check: 0 refusals in 42 changes. The plane (a planar seam) is kept in 41 of 42; the figures are the axes judged (163 to 173), the axes with a feasible flat interval (1 to 10), the candidates built (1, except the frustum as made and moved, 3 with two refused for no inlet, and a turned washer, 2), the time at which the seam is chosen (0 to 18 ms) and the plan is done (48 to 390 ms: the ring, 305 to 390 ms, is the slowest). Counts and times do not change with the turn, the move or the size beyond the noise of this machine (the same shape turned or moved costs the same ± 30 ms); the box's seam is chosen at 1, 2 and 9 ms and the plan done at 49, 65 and 115 ms from 48 to 768 triangles.

**One control loses its plane, and it is written into the test as a known limit.** The flanged body at half size (a flange 2 mm thick) is planned as a curved seam: its flat seam along its own axis (12 to 14 mm) is built at all three offsets and each is refused by the release sweep (a swept overlap of 0.069 mm^3 near the axis, from 16 operations), so the flat plan is not produced. The film rule is the owner's and is unchanged; I did not look for the cause further. Any other loss of a plane fails the test.

**A defect found and fixed on the way.** At half size the same body also showed that the cap on built candidates (6) was used up by candidates refused for want of an inlet, which cost nothing (the sides of the flange, six of them in the best-scored axes), so the axis whose seam works was never tried. A candidate refused before anything is cut (no inlet, the keys, the printer volume) now does not count against the cap; the number of candidates tried stays bounded by the offsets kept (at most 3 of each of 12 axes, 36). With a cap of two a frustum, whose first two candidates have no inlet, is now a plane (a test: before, the search ended after the two refusals). In the half-size flange the z axis is now reached (candidates 16, 18 and 19 of 19) and refused by the sweep, which is how the limit above was found. The schedule line says how many were refused before the cut.

**Against the baseline** (the fixture run of step 009, 208 fixtures, 178 successes, the same 178 now; 72 test programs pass; the 208 fixtures and both campaigns, 39 + 39 rows, are unchanged against the previous run): plan time of the flat classes in the fixture runs, in seconds, baseline to now: development 34.1 to 12.7, holdout 20.7 to 10.4, curved fill 50.3 to 23.8; holdout-2 8.4 to 8.5 (11.6 in the run before), holdout-3 9.5 to 9.9 (11.1), seam-face 2.1 to 2.5 (2.7). The small classes vary by a third between runs of identical code on this machine, so a difference of that size is not read. One fixture is not noise: `feasible-holdout-3 / spool #1` was planned in 0.4 s at the baseline and takes 2.0 s since 1 December (`02d644b`, drafted outer sides on flat seams): its two flat candidates are refused for an assembly overlap of 0.00017 mm^3 (in the rounding of a model placed away from the origin), and the plan is found as a curved seam. It is a success, by a longer route; it was not investigated further here. The thin-column classes are slower than the baseline (curved-thin 292 s to 519 s, holdout 430 s to 594 s): they carry the verification and read-back added since, and were not part of this step; the cause was not measured.

**Old routines.** None was replaced in this step, so none was removed: the block scan of step 035 replaced the inner loop of the axis scan (kept as the reference in `tst_master_planning_bench`), and `scanAxis` is still what the refinement and the curved search use for one axis.

**Not done.** The controls are generated shapes, not real models; no control with a planar seam off the middle other than the flange; the half-size flange's refusal and the spool's route are not explained.

## Phase 4, step 033: the planning representation

**What was repeated.** The planner built the triangle set (the vertices and unit normals of every triangle, in double) more than once per job from the same mesh (the axis search, the two-part planner, the side-core analysis each call `buildTriSet`), summed the vertex centroid in its own loop, and called the thin-feature search at more than one place; nothing said which mesh a result belonged to once a repair had replaced the received one.

**The context** (`PlanningContext`, `core/master/MasterContext.h`): one object per job, made after the repair step, immutable (no setter; neither copied nor moved; handed out as `shared_ptr<const>`).
- **Two meshes kept apart.** The *received* mesh: the context records its counts, bounds and a fingerprint (FNV-1a over its vertices, triangles and counts) and does not hold it; the caller's seed stays the caller's. The *prepared* mesh, the one planned (after a repair that moves no point, a merge of overlapping bodies, or a rebuilt skin): owned, copied in. `repaired()` says whether they differ.
- **Known without work:** the prepared mesh, its bounds, its centroid (identical to the loop it replaces: same order, same sums).
- **Built on first use, once, whichever threads ask first** (`std::call_once`): the triangles with their unit normals (`triangles()`), the tree for ray and distance queries (`tree()`), the thin features (`thinFeatures()`) and the feature scale from them (`featureScaleMm()`: the smallest thin wall or gap under 1.2 mm, or 1.2 mm when none).
- **Invalidation is `describes(positions, indices)`:** true only for the same vertices and triangles in the same order (checked by fingerprint and then by content); a different mesh is a different context. A result keyed by a context is therefore never reused for another mesh.
- **Lifetime:** the context owns what it hands out; a reference stays good as long as a pointer to the context is held, whatever became of the seed.

**Used by the planner now:** the two-part planner takes its triangle set and its centroid from the context (the same values as before: the fixtures and the suite below are the check). The tree, the thin features and the feature scale are provided and tested, not yet taken up by the other consumers (the axis search, the side-core analysis, the read-back and the repair step still build their own).

**Tests** (`tst_master_context`, 6): not copyable, assignable or movable; the received and the prepared mesh apart (a face turned inward is a repair; the received fingerprint stays the received mesh's); the context owns its mesh (the caller changes and empties its seed afterwards, and the context, and a triangle set built after that, are unchanged); a mesh that differs by one unit in the last place of one coordinate, by two triangles exchanged, or by a missing triangle is not described; eight threads asking at once for the triangles, the tree and the thin features build each once (counted) and all see the same object; the box's centroid, triangle count and feature scale (1.2), and a slab 0.6 mm thick (a feature scale between 0.3 and 1.2).

**Not done.** The other consumers are not moved onto the context (each would be a change of its own, with its own check); the time saved was not measured (it is repeated work removed, and nothing says it is large); the received mesh is not kept (only its fingerprint), so a repair cannot be undone from the context.

## Phase 4, step 034: a coarse proxy for the axis search, measured

**The proxy.** The scan of a subset of the triangles (the largest by area), over the same candidate axes. A scan reads two numbers per axis: the highest projection of any face opposing one half's pull (`lower`) and the lowest of any face opposing the other's (`upper`); a flat seam exists where `lower` is not above `upper`. A subset can only miss faces, so its `lower` is never higher and its `upper` never lower than the whole's: **its interval contains the whole's**. That makes it a certified filter in one direction and a guess in the other: an axis the subset already shows infeasible (an opposing pair among the faces it did read) is infeasible; an axis it shows feasible may still be refused by a face it did not read. The proxy therefore **cannot reject a feasible axis**, which is the directive's rule, and what it costs is the infeasible axes it fails to reject. The part's extent is taken from all vertices, not from the subset (a subset's own extent could cut a seam at the end of the interval).

**Differential test** (`tst_master_proxy`): nine shapes (box, sphere, cylinder, mushroom, frustum, wavy plate, torus, a sphere of 35,328 triangles, a wavy plate of 91,200), every candidate axis (163 to 171 each), subsets of 1, 5 and 20 % of the triangles: **0 violations** over about 4,600 axis comparisons, of either kind (the subset's `lower` above the whole's or its `upper` below it; a feasible axis the proxy refuses).

**What the proxy leaves unrejected** (axes it calls feasible that the whole refuses, of about 170): at 1 % of the triangles from 0 to 160 (the mushroom: 160, because its large faces are all parallel to the axes tried), at 5 % from 0 to 160 (the same shape), at 20 % from 0 to 9 (frustum 9, the others 0 to 7). So the uncertainty of the proxy is not a constant: a shape with few large faces needs a larger subset (the mushroom is rejected at 20 % and not at 5 %), and a rule for the share would be a rule for these nine shapes.

**What it would save.** The scan of the whole is 0.2 to 2.1 ms for the shapes of a few thousand triangles, 27 ms at 35,328 and 69 ms at 91,200 (about 0.75 ms per 1,000 triangles for 170 axes); a 5 % subset costs 1.4 and 4.0 ms there and rejects 98 to 99 % of the axes for certain, a net saving of **25 ms at 35k and 65 ms at 91k triangles**, of plans that take seconds to minutes (the scan is about 1 % of a 229,440-triangle plan, step 035).

**Decision: not introduced into the planner.** Two reasons, both measured here or in earlier steps. The saving is of the order of a hundredth of a plan at the largest sizes tried. And the axes the proxy would reject are not discarded by the planner: their exact gap is what orders the curved-seam search (`candidates` sorted by the width of the gap, the four best refined, the closest named in the diagnostics), so a certified rejection still needs the whole scan for the ordering, or the ordering changes and with it the plans. What was built is the test that any proxy has to pass, and the measurement that says it is not worth passing here.

**Not done.** Only subsets by area were tried (no feature-aware hierarchy, no coarse voxel proxy for the census); the shapes are generated; nothing was timed inside a plan, only the scans.

## Phase 4, step 042 (second part): what the all-pairs census costs, and whether its answer moves

The first part (above) made the census 2.7 to 3 times faster with the same answers. This part measures what is left and decides what to keep (`tst_master_census_scaling`).

**What it holds and computes.** For each of D directions (102 at the default of 96, with the six axes) one bit mask of the grid marks the mold voxels that cannot leave along it; for every pair of directions the voxels blocked along both are counted: D(D+1)/2 pairs, V/64 words each, so O(D^2 V / 64) word operations and D V / 8 bytes of masks held at once.

**Measured** (four shapes with nothing trapped and a hollow ball, whose cavity is trapped for every pair; time is the whole census, peak is the process's private memory sampled every 2 ms during it, masks is D V / 8 bytes):

| grid, directions | pairs | time (ms) | peak (MiB) | masks (MiB) |
|---|---|---|---|---|
| 64, 96 | 5,253 | 87 to 194 | 2 to 4 | 3.2 |
| 96, 96 | 5,253 | 89 to 191 | 5 to 16 | 10.8 |
| **128, 96 (default)** | 5,253 | 173 to 566 | 13 to 38 | 25.5 |
| 160, 96 | 5,253 | 302 to 1,301 | 25 to 75 | 49.8 |
| 128, 48 | 1,485 | 99 to 297 | 8 to 26 | 13.5 |
| 128, 192 | 19,701 | 433 to 1,276 | 21 to 63 | 49.5 |

The memory is the masks and the maps and each sweep thread's working copy besides (the peak is sampled, and a short one can be missed: the torus and the wavy plate show less than their masks); the time grows with the grid's cube and, past 100 directions, with the square of D. At the default it is 13 to 38 MiB and 0.17 to 0.57 s.

**Whether the answer moves.** For the five shapes and all six settings the verdict is the same: nothing trapped (0.0000 % for the best pair and for the best opposite pair) for the four free shapes, and for the hollow ball trapped for every pair, 6.7096 % at grid 64, 6.7148 % at 96, 6.7183 % at 128 (and at 48 and 192 directions), 6.7256 % at 160, one pocket throughout. So on these shapes the census at 64 voxels, 0.09 to 0.19 s and 2 to 4 MiB, says what the one at 160 says.

**What was changed.** One thing, and only where it matters: the grid is **budgeted by memory**. When the job has a memory limit, the census estimates what it will hold (masks and maps), and if that is over four fifths of what the limit leaves after what the process already holds it is made on a coarser grid (each step three quarters of the last, not below 48) instead of failing the plan with a memory limit; the log says which grid was used and why. Tested: a limit with room for 15 MiB turns the 128-grid census of the hollow ball (36 MiB) into one on 72 voxels (0.833 mm voxels against 0.469), with the same verdict and the best pair at 6.7552 % against 6.7183 %. With no memory limit nothing changes.

**What was not changed, and why.** No top-K selection, no dropping of unrelated pairs, no conservative refinement: (1) the all-pairs minimum is what makes "mold is trapped for every pair of directions" a witnessed obstruction (it is a claim about every pair, so every pair has to be counted); the pairs the planner builds from (opposite ones) are a subset of the pairs counted, at no extra cost; (2) after the first part the pair counting is a fraction of a census that is 1 to 3 % of a plan, so a bound that skipped pairs could save little and would give up the exactness of the table; (3) the census's order is what the fixtures were measured with (step 039).

**Not done.** The shapes are five generated ones with one trapped case; the finer grids were not tried on thin-walled shapes, where the census is least reliable (step 039); the memory is sampled, not counted by allocation.

## Phase 5, step 046: the partition, as a contract

**The statement** (`core/master/MasterPartition.h`). A plan is **two complementary domains** and **two ordered release paths**. The domains are the working halves: with the product they fill the mold envelope, none of one in the other or in the product. Each half leaves the product along its own path, one after the other: the first clears the product and the second, then the second clears the product. The motion class of the planner is translation, A along +u and B along -u; for opposing directions the order does not matter (`orderIndependent`), and the contract does not assume that: a pair of directions that are not opposite is representable, and then the order is part of the plan (the releases carry a rank). That is the shape step 051 will need.

**Four layers kept apart**, each with its own frame and its own change: the *source* (the product, identified by its geometry version, never altered by a plan); the *seam* (kind, pull axis, offset: how the envelope is divided); the *halves* (the two domains in the model frame, each with the direction it leaves along); the *pour frames* (each master's model-to-print transform, its pour direction, and the half's release direction as it is in that frame). `partitionOf(plan)` reads all four from a plan.

**What is checked.**
- **Structurally, without a geometry operation** (`checkPartition`, now part of `validateMasterPlan`, so a plan that breaks it is not published): exactly two domains, releases and pour frames for a two-part plan (the two halves and one to three cores for a three-piece one), corresponding one to one with the masters and in id order; release directions unit and ranked in order; for planar and height-field seams, A along +pullAxis and B along -pullAxis; every pour frame a rigid transform (orthonormal columns, determinant +1, so a mirror is refused); and the cast half lifts out of its master along the pour direction (the rotation of the release direction by the frame equals the pour direction).
- **With the kernel** (`checkPartitionGeometry`, a test and diagnostic, not a planner step): the halves are disjoint from one another and from the product (each overlap within the film a kernel leaves on a shared face, the bound of the independent check), they and the product form one connected whole, and the union holds the sum of their volumes. Connection is decided by contact, not by counting bodies: the kernel keeps two solids that touch within its own rounding as separate bodies (the box's two halves, which share their seam face, union into 4 components), so two solids are in contact when one, swollen by 0.05 mm, overlaps the other by more than the film, and the contact graph over the halves and the product must be connected.

**Tests** (`tst_master_partition`, 4): a box, a tapered frustum (flat seams), a wavy plate (a height-field seam) and a block with blind holes in two faces (a three-piece mold) all satisfy both checks (the box's halves, 44,985.3 and 45,102.2 mm^3, and the product, 24,000 mm^3, add to 114,087.5 mm^3 in the union exactly); the two masters have different pour frames and both lift their half out along their own +Z; and each rule fires on a plan made to break it: a half missing, a third added, the halves exchanged, a release direction not a unit vector, both halves leaving the same way, a skewed pour frame, a mirrored one, a pour direction the cast half does not lift along, a half slid 3 mm into the other (overlap) and a half moved 300 mm away (not connected). The geometry check takes about 50 s for the four plans (the swelling of a mold-sized solid is the cost), so it is a test and not a planner step.

**What it found on the way.** The hand-made plans of `tst_master_contract` and `tst_master_store` (boxes with no frame at all: a zero matrix) were not plans the contract allows; they now carry rigid frames in which each half lifts out along +Z. Every plan the planner makes (the 208 fixtures, both campaigns' families, the three-piece molds) satisfies the contract: fixtures 178 successes, none changed.

**Not done.** The contract is stated for translation along one line and for three-piece molds only structurally; ordered non-opposing releases are representable but no planner produces one and no test builds one (that is 050 to 053); "the halves fill the envelope" is checked as disjoint, connected and additive, not against an independent envelope (drafted sides, keys, inlet and vents make the envelope not a box, and none of them is described apart from the halves).

## Phase 5, step 047: where the seam solvers spend their work

**Instrumentation** (`SeamFieldTrace`, `SeamFieldTraceScope` in `MasterSeamField.h`): the solvers count what they do and time their phases into a trace the caller installs for its thread; with none installed nothing is recorded, and installing one changes no result (the same solve with and without gives the same seam, tested). Counted: triangle projections, the uniform solver's cell clips and the share that miss, its relaxation sweeps, the adaptive solver's rounds, the vertices bounded in each round, the triangles reached and clipped, the leaves; timed: projection, bounds, structure and relaxation. (`tst_master_seamfield_profile`.)

**Direct solves at the planner's grids** (a pull along z; 64 and 160 cells, then the adaptive solver from 64 with 6 levels):

| case | triangles | uniform, 2 solves | adaptive, 1 solve |
|---|---|---|---|
| planar (box) | 12 | 42,988 cell clips (47 % empty), 2 relax sweeps; bounds 6.9 ms, relax 0.3 ms | 1 round, 6,386 vertex bounds, 12,352 clips, 3,136 leaves; 10.2 ms |
| curved (wavy plate) | 2,496 | 156,752 clips (25 % empty), **800 relax sweeps**; bounds 22.6 ms, **relax 140.6 ms** (164 ms) | 1 round, 8,321 vertex bounds, 76,832 clips, 4,096 leaves, **400 relax sweeps**; bounds 15.8, structure 3.6, **relax 36.4** (58.9 ms) |
| exhausted (hollow ball) | 576 | both fail at once: 132,536 clips (41 % empty), no relaxation; 21.6 ms | 2 rounds, 21,746 vertex bounds (the second round bounds every vertex again), 149,136 clips, 6,616 leaves; 59.9 ms |

**Whole plans, with the trace installed** (the solvers' share of the plan):

| case | plan | solvers | made of |
|---|---|---|---|
| planar (box) | 0.05 s | 0 | no solve (a flat seam works) |
| curved (wavy plate) | 1.75 s | 0.095 s (5.4 %) | 6 projections (1 ms), 9 uniform solves (94 ms) |
| thin column (clipped plate, turned) | 34.1 s | 1.17 s (3.4 %) | 35 projections (6 ms), 44 uniform solves (248 ms), 1 adaptive (913 ms) |
| exhausted (hollow ball, refused) | 0.85 s | 0.33 s (38.8 %) | 46 projections (2 ms), 58 uniform solves (326 ms), no adaptive |

**What it says.**
1. **Projection is nothing** (1 to 6 ms over 6 to 46 projections): re-projecting the product for each trial axis, which looked like duplicated work, is not where the time goes.
2. **In a solve that succeeds, the time is the relaxation, not the bounds.** The curved uniform solves spend 140.6 ms of 164 ms in the smoothing that makes the seam as flat as the bounds allow, and the adaptive solve 36.4 of 58.9 ms; both hit the cap of 400 sweeps at every grid (800 sweeps in two solves), so the stopping rule (a change under 1e-7) is not reached and the last sweeps change nothing a mold maker could see. The bounds, the clipping the solver is named for, are 22.6 ms for 156,752 clips (about 144 ns each).
3. **In a solve that fails, the time is the bounds, and the solves are many.** The exhausted case is 38.8 % of its plan: 58 uniform solves (the axes tried, then the pattern search around the best), each a full clipping of every triangle against its cells before the gap is found; the thin-column plan makes 44 of them (0.25 s) and one adaptive solve (0.91 s, 78 % of the solver time of a plan of 34 s).
4. **The adaptive solver bounds every vertex again in every round**, including those far from the failing column that cannot have changed (the exhausted case's two rounds bound 21,746 vertices between them), and 34 % of the triangle visits do not reach a clip (117,128 visits, 76,832 clips in the curved case: the box test or the sliver test rejects them).
5. **The 64 and 160 grids do not duplicate work in the planner**: the 160 grid is only tried when the 64 grid has no seam (here both were solved to measure).
6. **The solvers are 3 to 5 % of a plan that succeeds**, as the baseline found (about 4 %); the rest is construction and verification. Only a plan that is refused is mostly solver (39 %), and such a plan takes under a second.

**Not done.** No optimization (step 048 is closed; these figures say where a further one would go: the relaxation cap and the adaptive solver's rounds); the trace is of one pull axis per case, not of the refined axis a plan ends on; the thin-column plan is one fixture-like shape; the memory of the grids was not measured.

## Phase 5, step 049: residuals judged by where they are and how thick, not by how much there is

**The defect in a global share.** The planner decided "no mold is trapped along this axis" by the share of the product's volume that was trapped (`provablyFreeFraction`, 1e-4). A share cannot tell a film 0.05 mm thick over a whole face (much volume, no obstruction: it is contact) from a tunnel half a millimetre across through a large block (almost no volume, an obstruction no seam can pass). `classifyTrappedMold` (`MasterSplit.h`) judges each trapped region instead. The trapped columns are grouped into connected regions (columns that share a side and each hold a gap of at least 0.001 mm; rounding is not a region). A region is judged by its own thickness: the tallest gap in it is the local distance a half would have to pass through; its area, mean thickness, volume and the place of its widest gap say what kind of thing it is. It is **thin** when that tallest gap is at most the thin-column tolerance (0.1 mm, the contact rule's) and **real** otherwise; an axis is free within the tolerance when no region is real. The gaps and where they are are measured on the surface; the volumes are the column sampling's estimates, as before.

**Analytic tests** (`tst_master_traps`; true values worked out by hand, the share compared with the old test):

| case | true | measured | old test | new test |
|---|---|---|---|---|
| film: two 40 x 40 x 5 blocks 0.05 mm apart | 80.00 mm^3, gap 0.05 | 80.00 mm^3, gap 0.0500, 1 thin region | 5.0e-3 of the product: trapped | free within tolerance |
| knife-edge wedge, gap closing from 0 to 0.08 mm over 40 mm | 64.00 mm^3 | 64.00 mm^3, thickest 0.080, 1 thin region | | free within tolerance |
| the same wedge opening to 0.5 mm | 400.00 mm^3 | 400.05 mm^3, thickest 0.499, 1 real region, widest at the open end | | trapped |
| tunnel 0.5 x 0.5 x 100 mm through a 100 x 100 x 30 block | 25.00 mm^3 | 25.00 mm^3, thickest 0.500 at z 15, 1 real region | 8.3e-5 of the product: **free** | trapped |
| slot 6 mm thick through a 40 x 40 x 30 block | 7,200 mm^3, gap 6 | within 5 %, gap 6.000, 1 real region; none along its open axis | | trapped |

The same tunnel turned 37 degrees and measured along the turned axis gives the same region (one real region, 0.5 mm). So the old rule was wrong in both directions: it called the film an obstruction and the tunnel free.

**In the planner.** The two places that used the share now use the regions: the test that lets the symmetry-ring sweep run (`ringIsFree`: along each of six directions of the ring no region thicker than the thin-column tolerance) and the exact-evidence message (it now says how many regions are thicker than the tolerance and how thick the thickest is, or that every region is thinner: contact, not an obstruction). `provablyFreeFraction` remains only in the opt-in axis-evidence experiment (step 041) and the pass-1 refinement flag that experiment feeds; neither is on in the planner. The census's "trapped for every pair of directions" (a share of the mold, from voxels that leak up to four fifths, step 039) is not changed: it is evidence of a different kind and says so.

**Checks.** 78 test programs pass; the 208 fixtures are unchanged (178 successes, none failing); both campaigns (39 + 39 rows) have no row that differs. So on the fixtures and campaigns no decision rested on the difference (the ring sweep, which depended on it, is reached by few of them): the change is a correction in the cases the analytic tests build, not a measured gain on the sets.

**Not done.** Only regions along one axis are judged, not the topology of a pocket in three dimensions (whether a thin region is the rim of a thick one is seen only as one connected region of columns); a one-column region with a tall gap is called real, whether or not it is a sampling artifact (none was seen); the thin-column tolerance is the contact rule's 0.1 mm, not derived; the residuals of the adaptive seam (`residualGapMm`, accepted up to twice the tolerance) and of the sweep overlap (the film rule) are the owner's and unchanged.

## Phase 5, step 050: halves that leave in two different directions, inspected

**The condition, and what coverage can and cannot say.** For an ordered pair of directions (a, b), a mold point can go in the half that leaves first (A) only if its ray along a meets no product; otherwise it must be in the half that leaves second (B), which needs its ray along b to meet no product (A is gone by then). A point blocked along both is trapped, and no partition exists. So **nothing trapped is necessary, and it is symmetric in a and b**: the coverage cannot tell the two orders apart; the order is a property of the construction. It is not sufficient. The proof obligations of a plan of this kind (`tst_master_independent_directions`):

| | obligation | measured here |
|---|---|---|
| P1 | nothing trapped | exact rays from voxel centres (never the leaky sweep; a ray must also be blocked from two points a hundredth of a voxel aside, or a centre on a wall that runs along the ray counts as blocked: 12 such voxels at the rim of a hole were found and removed) |
| P2, P3 | A is one connected body, B is one connected body | components of the labelled voxels |
| P4 | A clears the product along a, and meets no B in front of it | rays, and a march along a over every A voxel |
| P5 | B clears the product along b | rays |
| P6 | the reverse assembly | not measured: nothing builds the halves |
| P7 | the interface between A and B can be a surface a mold can have (manufacturable, no slivers) | not measured |

**Examples labelled by construction, not by the planner** (a block 30 mm each way; each blind hole 8 mm across and 14 deep, opening on one face):

| example | label | census, best opposite / any pair | exact trapped (voxels of 72,824) | naive halves (A free along a, B the rest) | the planner |
|---|---|---|---|---|---|
| holes opening +x and +y | feasible: A leaves +x first, then B leaves +y | 0.72 % / 0.0000 % | 0, both orders | A 1 piece, **B 2 pieces** | a three-piece mold; with side cores off `no_feasible_plan / needs_side_core` |
| holes opening +x and +z | feasible: A +x, then B +z | 0.72 % / 0.0000 % | 0, both orders | A 1, **B 2** | the same |
| a box | one axis is enough | 0 / 0 | 0 | 1 and 1 | a planar seam, two pieces |
| holes on +x, +y, +z | infeasible for every pair | 1.42 % / 0.57 % | 792 (inside the +z hole, the tested pair being +x, +y), and trapped for all 15 pairs of the six axis directions | | witnessed obstruction (census) |
| a hollow ball | infeasible: a cavity | 5.92 % / 5.92 % | 7,272 (the cavity) | | witnessed obstruction |

**Why the earlier route failed, from these examples.** (1) A partition made only from visibility (A = what is free along a, B = the rest) is not two connected bodies: in both feasible examples B falls into two pieces, the mold behind the block along a and the mold of the other hole, which touch only through mold that A can reach. A plan with two connected halves cannot be that partition; the planner's route to a product of this kind is therefore a *third* piece, the side core, which the directive's step 053 does not allow as the answer. (2) The route built its pieces from the shadow of the product (a prism for each face, differenced and joined); the shadows are not the problem in the abstract (the shadow of a block along an axis is a box) but the Boolean of many prisms whose faces are nearly the same plane left slivers, needles and nanometre steps whatever frame or rounding was tried (report addenda 9 to 19, which kept the three-piece mold working for products with faces square to the directions and never general).

**What does exist, measured.** A partition into two connected bodies that satisfies P1 to P5 exists for both feasible examples. B may take more than the mold the first direction cannot reach: because A leaves along a, B can be given any mold *behind* a point it already holds on the same line along a (nothing of A is then in front of B along a... equivalently no B point is in front of an A point). Giving B the slab of mold above the block's +y face and behind its +x face joins its two pieces, and then, with exact rays on the voxel model: A one piece (50,188 voxels), B one piece (22,636), A voxels blocked along +x 0, A voxels with a B voxel ahead of them along +x 0, B voxels blocked along +y 0 (and the same for +x and +z: A 50,188, B 22,660, all three counts 0). A partition that breaks the rule (the slab given only where it is in front) is seen to by the same measures. In the frame of a, the interface between A and B along each line is one height: B is the forced mold (behind the product) plus a tail behind a cut that varies with the line, A is in front of it: a **height field along a**, which the seam machinery (`HeightField`, `heightFieldBody`) already builds, with the difference that the seam may not dip into the product's top (A would be blocked) and that the half under it leaves along b and not along -a.

**What it means for 051 to 053.** The coverage requirement is *achievable* for these examples with two connected bodies, so the research is not a dead end, and the design has a shape: choose the cut surface as a height field along a that lies at or above everything the first direction must clear, make B the mold under it, and require B to clear the product along b; P6 (reverse assembly) and P7 (the surface a mold can have, at the product's faces and at the cut) are the obligations still open. What is not shown: that the construction generalises (two axis-aligned examples with axis-aligned holes), that a Boolean build of B and A avoids the slivers of the shadow route (it has the same kind of near-coincident faces at the block's faces and the cut), or that connectivity can always be won by adding mold behind (that is the question the search of 051 has to answer, with a bound on the mold added).

**Not done.** No halves were built from this partition (051 to 053); the examples are axis-aligned blocks with cylindrical holes, so an oblique pair of directions has no example; the voxel model has the resolution of its grid (48), so thin features are outside it; the planner was run on each example for what it does today, not changed.

## Phase 5, step 051: the ordered two-domain search, designed and prototyped

**Where it is** (`core/master/MasterOrderedPartition.h`, `.cpp`; `tst_master_ordered_partition`). A voxel model of the mold for an ordered pair of directions: the first half A leaves along a (a grid axis: the planner's pull frame, where it is +Z), the second half B along b (any direction), each mold voxel labelled A or B. A voxel is *blocked* along a direction when its exact ray meets the product (`exactBlockedMask`: a ray from the centre and from two points a hundredth of a voxel aside all hit, so that a centre on a wall running along the ray is not blocked by grazing). The checker holds a labelling to P1 to P6 of step 050; the search makes one. Nothing builds halves from it (053).

**Why pairwise visibility is not enough** (the directive's warning, shown on a line). On a line along a, the voxels that are not blocked along a are the last stretch of it; everything behind a product face is blocked and can only be B. In that last stretch A must be a *suffix* (no B in front of an A voxel: P4) and B a *prefix*; B cannot hold a voxel blocked along b, so the prefix ends before the first such voxel and everything from it on is A. So B lies between **B_min** (the voxels blocked along a) and **B_max** (those and, on every line, the prefix up to the first voxel blocked along b), and is closed behind on every line. This gives the search its two certificates and its construction:
- **Trapped** (P1): a voxel blocked along both directions: a *witness* (a real mold point whose two exact rays meet the product), so a certificate that the ordered pair has no partition.
- **B cannot be joined** (P3): B_min has voxels in two components of B_max; no prefix-closed B inside B_max joins them. This is a statement about the voxel model (a connection thinner than a voxel is outside it), evidence and not a proof.
- **A partition**: B = B_min closed behind, joined into one piece by shortest paths inside B_max (each path voxel given to B with the voxels behind it, which B_max holds), as small as that so that A is cut as little as possible; A = the rest; a piece of A that B_max allows, that touches B and whose lines behind it are B or itself, is given to B. A partition the search returns has passed the checker; one that does not is `Unresolved` (the search is greedy at that step), never "infeasible".

**Gate: partitions proved and rejected** (all by the checker, on exact rays):
- found and accepted: the block with holes opening +x and +y, +x first (B_min 8,860 voxels in 2 pieces, B_max 61,850 in 1 piece; A 63,938 in 1 piece, B 8,886 in 1 piece: 26 voxels were added to join B); the same with +y first (A 63,949, B 8,875); holes +x and +z (B_min 8,884 in 2 pieces; A 63,949, B 8,899); a box, +z then -z (B_min 2,916; A 35,748; B 2,916).
- proved impossible: a hollow ball and a block with three holes, for the pair (+x, +y): trapped voxels (a witness each).
- proposals rejected, each for the obligation it breaks: the naive partition (A = free along a, B the rest) is rejected for **P3** (B in 2 pieces) and not for P1; a voxel of A with a B voxel in front of it, for **P4** and **P6** (assembling A along the reverse of its direction runs into B); a voxel blocked along b given to B, for **P5**; a voxel blocked along a given to A, for **P4**; a voxel in neither half, reported.
- **nothing trapped and still no two-body partition**: a 6 x 5 voxel slab built from masks, to test the search's logic alone (the first direction +x, the second +y; two product voxels put mold behind them in B; the voxels between them cannot be B; B_max falls into two pieces, each holding a piece of B_min): `trapped 0`, verdict *B cannot be joined*. So covering the mold with two directions, which the census measures, is necessary and not sufficient. No such example was found among real shapes: it exists only as a mask.

**P7, the thickness of the bridge.** The 26 voxels that join B in the first example are a path a voxel wide: a sliver, not a body a mold can have. The search takes a thickness `r` (a cube of 2r + 1 voxels must fit inside the mold B may hold all along the bridge, and each bridge voxel is given to B with its neighbours to r voxels). Measured on the +x/+y example (voxels 0.875 mm): a bridge of 1, 3 and 5 voxels (0.9, 2.6, 4.4 mm) is feasible and takes 8,886, 9,112 and 9,635 voxels for B; 7 and 9 voxels (6.1, 7.9 mm) are not: the search says that no bridge of that thickness exists. That is what the construction method of 052 has to meet: not only that a partition exists but how thick its joint can be.

**Not done.** Directions off a grid axis for the first direction (the planner's frame makes it +Z; the second may be any, tested only along axes); the model is voxels at 48 across, so a certificate of "cannot be joined" is evidence and a thin connection is outside it; the examples are axis-aligned blocks with holes; the partition is voxels and not yet a surface (the boundary between A and B, and the faces where each meets the product, are what 052 and 053 construct); no conservative bounds on the grid (a dilated and an eroded mask would turn the model's verdicts into bounds on the continuum).

## Phase 5, step 052: making the halves of an ordered partition as solids: a documented negative result, and the method to try next

**What a construction has to be.** A partition of the voxel model (step 051) is, on every line along the first direction, a *cut*: B under it, A over it. So the two regions are R_B = {z < c(x, y)} and the rest of the envelope, and the halves are exactly B = R_B - P and A = E - R_B - P (E the envelope, P the product): where the cut meets the product the halves are the product's own surface, and only the cut itself is free. A construction is a way to make the cut c, and the halves are then two Booleans. Each method was built with the Boolean kernel and held to what a plan needs (`tst_master_ordered_build`): each half one closed solid; the two and the product exactly filling the envelope (all cases: 1.000); A out along +Z against B and the product and B out along the second direction against the product, by the kernel's own release sweep (`verifySweep`); time; triangles; the smoothness of the cut.

**Methods.**
- **M1, the voxel staircase**: c is the voxel partition's cut (columns of boxes, joined).
- **M2, a smooth cut**: c a continuous height field (bilinear on the grid's vertices) kept inside the bounds each column allows (above the product's last point on the line, below the first point blocked along the second direction), relaxed, and used only if the voxel partition it makes passes the checker again.
- **M3, the shadow prisms** (the earlier route): a prism for every face of the product, differenced and joined: not rebuilt here; its failures are in the report's addenda 9 to 19 (slivers, needles and nanometre steps from near-coincident faces, in every frame and rounding tried).
- **M4, a height field with exact bounds**: the existing seam solver's machinery (bounds from the faces of the product clipped to the cells, conservative at every vertex, refined where a cell is too coarse), with the roles turned: the cut must lie at or above the product's front faces and below the first point the second direction cannot clear. Not built.

**Measured** (a 30 mm block; voxels 1.08 mm; the first direction +Z):

| example | method | A | B | sweep overlap, A / B | notes |
|---|---|---|---|---|---|
| holes opening +z and +y | M1 | 1 body | **2 bodies** (5,869 mm^3 and a ring of 47.9 mm^3 on the +z hole's wall) | **95.1 / 47.9 mm^3** | 4 distinct heights; 25 ms |
| holes opening +z and +x | M1 | 1 | **2** (the same ring) | **95.1 / 47.9** | |
| holes +z and +y | M2 | 1 | **2** (29,436 mm^3 and a ring of 87.5 mm^3) | 0 / **253.7** | 71 of 2,401 vertices have bounds that do not meet; the voxel check on the smooth cut still breaks 2 obligations; 52 ms |
| holes +z and +y, bridges of 3 and 5 voxels | M1, M2 | 1 | **2** | as above | the thicker bridge changes nothing: the second body is not the bridge |
| a box, +z then -z | M1 | 1 | 1 | **177.8** / 0 | |
| a box | M2 | 1 | 1 | 0 / 0 | 0 conflicts; 29 ms; 1,746 triangles a half |
| a cylinder | M1 | 1 | 1 | **83.6** / 0 | |
| a cylinder | M2 | 1 | 1 | 0 / 0 | 0 conflicts; 44 ms |

**Why they fail** (the numbers above locate it). The voxel model is exact only at the centres of its voxels, so every boundary it draws is within half a voxel (0.54 mm here) of the product's true surface, and the two Booleans then see that mismatch. (1) A staircase cut lies up to half a voxel above or below the product's front faces, so A's pocket does not match the product and A cannot lift off it: the overlaps of 84 to 178 mm^3 are a layer a few tenths of a millimetre thick over the footprint, on every shape, the box included. (2) Where the cut passes beside a *wall of the product that runs along the first direction* (the +z hole's side), the columns straddling the wall give B a ring of mold on the inside of the wall that is joined to nothing: **B is two bodies**, in both methods, whatever the thickness of the bridge. (3) A height field has one value at a vertex; where the product's silhouette passes between two columns whose bounds do not overlap (a column that holds the product's front face next to one that must stay under a point the second direction cannot clear), no continuous cut exists: 71 vertices of the holes example. M2 works where the product is convex along the first direction (the box, the cylinder) and fails where the examples of step 050 live, which are the cases the method is for.

**Result.** **No method built here makes two connected halves from the partition of the examples that need one.** A cut made on the voxel model, however smooth, is the wrong object: the cut has to be made from the product's exact faces (M4), and has to be allowed to *step* where the product's silhouette separates columns whose bounds do not meet, which a conservative height field does by letting B take the mold beside the product up to the height of its front faces (the solver's cell-wise bound at a silhouette vertex), if that mold can be cleared along the second direction. That is the existing machinery with its roles turned, not a new engine, it keeps the exactness at the product that the Booleans need, and its adaptive refinement is the answer to the thin features. It is the method selected for 053, **unproved**: what was shown is that the two alternatives that reuse the voxel partition fail, and why.

**Not done.** M4 was not built or measured; a sphere was not built (its voxel model marks 10 voxels trapped where the exact rays and the voxel solid disagree at the surface, so the search itself answers "trapped"); only axis-aligned blocks with cylindrical holes, a box and a cylinder were tried; the sweeps are the kernel's, on single-precision meshes.

## Phase 5, step 053: ordered-direction support: the research did not reach a verified method; the requirement is marked unmet

**Superseded by "Phase 5, step 053 built: two halves that leave in two directions, made exactly" below; this section is the history of the attempt that failed.**

**What was tried.** Step 052 left one method to build: a cut made from the product's exact faces (M4). A first form of it was built and measured on the same examples (`tst_master_ordered_build`, "M4a exact"): the staircase of M1 with every column lifted to the product's front surface over that column (rays down from above at 7 x 7 points of the column and at the product's vertices in it, with a thousandth of a millimetre to spare) and held under the first point the second direction cannot clear.

| example | A | B | sweep overlap, A / B | built |
|---|---|---|---|---|
| holes +z and +y | **3 bodies**, not closed | 1 body, not closed | 0.050 / **132.7 mm^3** | 477 ms |
| holes +z and +x | 1 body, not closed | 1 body, not closed | 0.042 / **802.0** | 461 ms |
| a box | 1, closed | 1, closed | 0 / 0 | 190 ms |
| a cylinder | 1, not closed | **2 bodies** (6,111 mm^3 and a 0.001 mm^3 layer at the top) | 0.084 / 0 | 308 ms |

**What it shows.** Lifting the cut to the exact front surface repairs what the voxel cuts got wrong at the product: A's collisions fall from 84 to 178 mm^3 (M1) to under 0.1 mm^3, a film (the box and the cylinder now meet the product exactly), and the ring of mold on the wall of the hole is gone from B. It does not make halves: the thousandth-of-a-millimetre margin leaves layers a thousandth thick and a few surfaces that are not closed (the same kind of sliver as the shadow route's, from near-coincident faces), and where the lifted cut rises above the first point the second direction cannot clear, B holds mold it cannot take out along its direction (overlaps of 133 and 802 mm^3). The columns that conflict are the ones at the product's silhouette; a staircase cannot give B the mold beside the product up to the front surface and keep it out of the blocked mold at once. What would is the adaptive solver's finer cells at the silhouette, with the specks it leaves dropped as the planner drops them now, and a thickness for the bridge measured in the continuum, none of which is built.

**The directive's fallback applied.** No method has been verified, so none was integrated: **the existing motion class stays** (both halves along one axis, in opposite senses), and **the independent-direction coverage requirement is marked unmet**:
- in the plan's failure: where the census finds a pair of directions that covers the mold and no single axis does, the diagnostic now says that the requirement is unmet, and why (a pair covers the mold; a partition of a voxel model can be made for it; no construction of two connected halves from it has been verified; the only route this planner has to such a product is a mold with a third piece);
- here: no non-opposing control is independently verified, so none is claimed. The coverage figures of the census, and the ordered search's voxel partition (step 051), are *not* verification of a mold.

**What stays, for whoever continues.** The contract (046) represents a pair of release paths that are not opposite, with a rank; the search (051) proves infeasibility by a witness or by connectivity and finds a voxel partition with a bridge of a chosen thickness, and an independent checker holds any partition to P1 to P6; the construction experiments (052, 053) say that a cut from voxels is the wrong object, that a cut lifted to the exact front surface is the right one and fails at the silhouette and in slivers, and name what is missing (adaptive cells at the silhouette, speck removal, a continuum bridge). Three-piece molds (a third piece, the owner's rule 1) remain the planner's route for these products.

**Not done.** No planner path for two halves in different directions; M4 in its adaptive form; a sphere; non-axis-aligned examples.

## Phase 5, step 054: each master's orientation, analysed on the half's own shape

**What it is.** A master holds the impression of one working half W: it is printed standing on its floor with its pour face open toward +d, filled with mold-making material, and the cast half is lifted out along +d. The product's release axis is one candidate for d, not the only one. W can be lifted out of the container that took its impression along d exactly when it has **no undercut along d**: no line along d meets W in two separate pieces, because the master's material between the two would sit above the lower piece and hold it. That is the trapped-mold test of step 049 applied to the half (a gap thinner than the contact tolerance is contact). The sign of d does not change it (a line meets W in one piece along d if it does along -d); it decides which face of W is the open top and with it the height and the base of the print. `analyzePourOptions` (`core/master/MasterPourOrientation.h`) reports, for the half's own release direction, its reverse and the six axes of its frame (distinct within 1.5 degrees): releasable or blocked, the thickest undercut, the height the master stands (the half's extent along d) and the footprint across it.

**Hand-made halves with a known answer** (`tst_master_pour_orientation`):
- a staircase of three steps (4, 8 and 12 mm high, 10 mm wide each, 20 across): releasable along every axis; standing 12 mm tall poured along z (footprint 600 mm^2) and 30 mm tall poured along x (footprint 240 mm^2);
- a C on its side (a base, a post and a roof over a gap 15 mm tall): blocked along z with an undercut of 15.0 mm, releasable along y (one extruded profile) and along x (the base, post and roof are at different heights, so a line along x meets one of them);
- a block with a pocket open toward +x: releasable out along x, blocked along z and y, where the pocket lies between a floor and a roof.

**The halves of the planner's own plans.** For a box, a tapered frustum, a cylinder and a curved-seam wavy plate (8 halves): the half's own release direction is releasable in every one (the planner verified it by sweeping the built solids, so this is a check of the analysis against that), and so is its reverse (the same height); **all four lateral directions are blocked** in every half, by undercuts of 5.5 to 49.5 mm. These halves are blocks with a pocket for the product, enclosed on every side, so they can be poured one way up or the other and no other way. For this motion class, then, the product's release axis is not merely the default for the masters: it is the only axis (up to sign) along which they can be poured, and nothing was left to gain from choosing the orientation on its own. The analysis is for a product whose halves are open on a side (a seam that comes out at the product's edge, a half cut for a part that fills its mold block), and for the three-piece cores, which are not covered here.

**In the plan.** Each plan's log now carries a line per master with its orientations (releasable or blocked, the height, the thickest undercut), so that a plan says how it could be poured and why not otherwise. The masters are still poured along each half's own release direction. The contract (046) already lets each master have its own manufacturing frame, so the frame of a master poured another way is representable.

**Checks.** 82 test programs pass; the two campaigns (39 + 39 rows) have no row that differs; the encoding check reports 341 files, 0 problems. In the 208 fixtures one holdout fixture (`knife-edge lens, wavy underside #1`, the curved-holdout-thin set, which does not gate) ended `unresolved_verification/kernel_stalled` (a release sweep past its 60 s with 19 of 20 chunks done), as it did once before (step 044); alone it passes (73 s and 171 s). Over the 22 full runs on record it has stalled in 2, both times in a run where the machine was slower than usual (the curved-thin set took 87 s for it in one); the stall is the kernel's sweep timeout meeting a slow machine and is not explained further. The analysis adds a few milliseconds a plan (about 14 classifications of halves of a few thousand triangles).

**Not done.** No master is built in an alternative orientation (the planner has no such construction), so a "releasable" alternative is the analysis's claim, certified by columns on a grid of 120 (a thinner undercut than a cell can be missed; a blocked verdict carries the witness), not by sweeping a built master; the choice by printer fit or print quality is not made (nothing would change it for these halves); the three-piece cores are not analysed.

## Phase 5, step 055: where the search's effort goes, by class, and what an allocation could change

**The directive's two tests.** (1) *Do not exhaust all planar candidates before a cheap alternative that has stronger evidence*: how much does the flat search cost before a plan that is then found by a curved seam? (2) *Avoid an extra full fallback pass that repeats earlier work*: how much of a plan is repeated work? Both were measured on the planner trace of the 208-fixture run (188 plans; `scripts/native/master/plan_phases.py <trace> <fixtures.json>` reproduces the table), by fixture class and route; shares are medians of each plan's own share.

| class (route) | plans | plan | discovery | flat builds that failed | census | curved search | build and verify |
|---|---|---|---|---|---|---|---|
| feasible-dev, -holdout, -holdout-2, -holdout-3, -seam-face (flat) | 117 | 0.12 to 0.15 s | 3.9 to 4.6 % | | | | 95.4 to 96.1 % |
| dense (flat) | 3 | 2.11 s | 8.7 % | | | | 91.3 % |
| feasible-dev (curved) | 6 | 1.66 s | 1.0 % | 0.3 % | **39.5 %** | 6.1 % | 40.4 % |
| feasible-holdout (curved) | 4 | 2.10 s | 0.8 % | 0.6 % | 24.5 % | 3.6 % | 70.6 % |
| feasible-curved-fill, curved-tangent, -holdout-2, -holdout-3 (curved) | 19 | 2.4 to 2.8 s | 0.7 to 0.9 % | 0.0 % | 11.1 to 13.2 % | 2.7 to 3.6 % | 82.7 to 85.0 % |
| curved-thin (curved) | 12 | 36.4 s | 0.1 % | 0.0 % | 1.1 % | 2.9 % | 95.9 % |
| curved-holdout-thin (curved) | 18 | 15.6 s | 0.1 % | 0.0 % | 2.6 % | 3.8 % | 92.9 % |
| infeasible (refused after the curved search) | 5 | 1.19 s | 2.1 % | 0.0 % | **50.2 %** | **46.6 %** | 0 |

**What it says.**
1. **The flat search does not hold the curved one up.** Over the 54 plans that reach a curved success, everything before the census (the discovery of the flat seams and every flat construction that failed) is **23 ms at the median, 169 ms at the most, 0.55 % of the plan at the median and 9.4 % at the most**; the maximum is a plan of 1.8 s. A cheap alternative tried first could save at most that. The flat candidates are already few (6 built at the most, and since step 044 a candidate refused before anything is cut does not count against that cap).
2. **A plan that succeeds is its construction and its verification**: 71 to 96 % in every class, 92 to 96 % of the thin-column plans. Nothing that allocates the search can change that share; a different seam can, which is what the curved plans' winning axis decides.
3. **The census is the one fixed cost that matters in the short plans**: 0.34 to 0.66 s before any curved search, 11 to 40 % of a curved plan of two seconds, and half of a refused one. It orders the axes (step 039); it does not decide whether a plan exists, and on a curved success the axis that wins is mostly one of the cheap ones (the fifth tried, a flat candidate's or a structural axis, step 041), so a census made *after* the cheap axes had failed would save it on those plans. That is a change of the axis order, which the fixtures were measured with and on which the thin-column successes depend (pass 1 refines the axes in the order of their gaps among the census's axes): the saving is 0.3 to 0.7 s on plans of 2 to 3 s, and it was **not made**, for the risk it takes with the 27 plans that need the refinement.
4. **Repeated work is small.** Pass 0 tries every axis once (about 5 ms each); pass 1 revisits the deferred axes: the solvers in a thin-column plan make 44 uniform solves, 0.25 s of 34 s (step 047). The reuse of earlier work that a restructuring would remove is under 1 % of a plan.

**The rules that allocate effort now**, in place and tested (steps 044 and 045): the flat constructions are capped (6) and a candidate refused before the cut does not count; an offset on an axis already refused for want of an inlet is skipped; the curved axes and refinements are capped (4 refinements, 11 axes at the most seen); no new refinement or side-core search starts in the last 20 s of the job's own deadline (nor after 70 s of the planner's); a refinement is abandoned when its gap no longer closes (uncertainty); a pass-1 axis that is provably far from thin is not refined; each plan's log ends with the count of what was done.

**Result.** The measurements do not justify a reallocation: the effort the directive would move is under 1 % of every plan except in the short curved plans, where the only movable cost is the census and moving it changes plans. Success results and latency on the mixed classes are those of the previous steps: 178 of 208 fixtures, both campaigns, unchanged (no planner code changed in this step).

**Not done.** The census after the cheap axes; a budget that moves effort between the census and the refinement with the measured shares; the table is from one run (one machine, about 7 % between runs).

## Phase 5, step 057: a set the planner was not tuned on, and the motion classes it does not build

**The set** (`tst_master_generalization`): 19 products made for this step from a seed of its own (`0x57A11CE5D00DF00D`), labelled by construction before the run, planned with the default process profile (no threshold is set from a fixture; none is read from a plan), the asymmetric ones turned by a random rotation and moved up to 120 mm in each axis. Five groups:
- **asymmetric, off the axes** (5): an L bracket, a plate with an eccentric hole and an eccentric boss, three steps, an offset cone on a cylinder, a tall thin bar;
- **curved seam** (3): wavy plates of different periods, amplitudes and sizes;
- **direction pairs** (4): the block with a hole opening on each of two faces (+x and +y, +x and +z), each turned and in axis;
- **thin features** (4): a plate with a 1 mm rib, a block with a 1.2 mm pin, a cup with a 7 mm wall, and a cup with a 1.5 mm wall;
- **trapped on purpose** (3): a hollow ball, a block with holes on three faces, a block with a closed cavity.
The test checks each against its label: the **exact output count** (two masters and two halves; three to five pieces for the pair cases), the **fidelity** the plan reports against the tolerance it declares, and the **independent re-verification** of the finished solids (`independentCheck`, which shares no code with the planner's sweeps); a trapped product must be refused as a witnessed obstruction and never succeed.

**Result: 19 of 19 as labelled.** All 5 asymmetric products, all 3 curved-seam products, and 3 of the 4 thin ones (the rib, the pin and the thick-walled cup) give two masters with a planar or height-field seam, verified; the 4 direction-pair products give a **three-piece** mold (their two directions are each square to the block's faces), verified, turned and in axis; the 3 trapped products are refused as witnessed obstructions, none succeeds. (The one run, about 67 s.)

**One label was wrong, and the planner was right.** The cup with a 1.5 mm wall was first labelled as supported (a seam exists along its axis). The planner refused it, `construction_failure/no_inlet`: the final-cast inlet is a channel of radius 3 mm at the least whose base disc must lie wholly inside the product, and no part of a product 1.5 mm thick can hold it. That is a limit by construction, whatever the seam, and the label is now that: it is listed with the unsupported classes below, and the case stays in the set as a case of a *named* refusal. The cup with a 7 mm wall succeeds.

**Motion classes, supported and not** (the test prints them with their evidence):

| class | built | evidence |
|---|---|---|
| two halves, opposite translations along one axis, a flat seam | yes | fixtures, campaigns, this set |
| the same with a curved (height-field) seam | yes | fixtures, this set |
| two halves and one to three side cores, translations along their own directions (a pair of square directions) | yes, for directions square to the product's faces | `tst_master_twopart`, this set |
| two halves leaving in two different, non-opposite directions, one after the other | **no** | steps 050 to 053: a partition of a voxel model is found, no construction of two connected halves is verified; the failure says the requirement is unmet |
| a half that turns, slides along a curve or moves by a combined motion | **no, not attempted** | the contract has a unit translation direction for each half and nothing else (`validateMasterPlan` refuses a release that is not a unit vector: tested) |
| a cavity closed on every side | none exists | witnessed obstruction (3 cases) |
| a product with no part thick enough for the final-cast inlet | **no** | `construction_failure/no_inlet` |

**What this does not show.** 19 products in five groups is a check that nothing supported broke, not a measure of coverage: the families are few, small and generated; the three-piece cases are one family; the thin cases are the ones a flat seam serves; the curved cases are wavy plates. The planner's holdout runs (steps 031 to 045) and the generalization campaign of step 095 (not yet run) are the measures of coverage, and the arbitrary rotations, compound motions and two independent directions of the directive's phase gate remain open as stated above.

## Phase 6, step 058: what the construction asks of the kernel

**The instrument** (`engines/mesh/CountingMeshEngine.h`): a geometry engine that wraps another and counts every call by kind (import, export, union, intersection, difference, split, transform, simplify, decompose and the primitives), in the stage the planner reports, with its wall time and the triangles it was given and returned; calls with at least as many triangles as the product are counted apart. Engines made by `makeThreadCopy` and `makePreciseTwin` count into the same table, so work on the sweep threads and on the precise twin is counted. It is a tool, not part of a plan: nothing in the planner knows of it.

**Measured** (`tst_master_construction_profile`; the default profile; the kernel's own time can exceed the plan's when the sweeps run on several threads):

| case | plan | kernel calls | Booleans | imports | exports | where |
|---|---|---|---|---|---|---|
| a box (flat) | 83 ms | 61 (37 ms) | 24 | 9 | 11 | halves 20 calls, masters 22, finalize 10, verify 3 |
| a frustum, 2 of 3 candidates refused for an inlet | 146 ms | 116 (84 ms) | 25 | **59** | 13 | halves **69 calls, 56 of them imports** (38 ms) |
| a wavy plate (curved) | 1,794 ms | 165 (2,069 ms) | 70 | 34 | 11 | halves 87 calls: **33 cylinders and 33 intersections of 2,496 triangles** (123 ms; the vent sites, step 062); verification 40 calls, **1,757 ms** |
| a block with two blind holes (three-piece) | 3,833 ms | **4,250** (2,816 ms) | 253 | **3,873** | 29 | the choice of the seam: **3,739 calls, 3,446 imports, 2,473 ms** |

**What it shows.**
1. **Imports are the most numerous call and, in two cases, the avoidable one.** The frustum's 56 imports in the halves are the prisms that extend the product's faces lying on the seam through it (one solid per triangle of the end faces, then joined): 56 for a product of 192 triangles. The three-piece mold imports 3,446 solids in the choice of the seam (its shadow prisms: 13 for every triangle of a product of 268), which is 65 % of that plan's time.
2. **A curved product's construction makes many intersections**: 33 slab-by-product intersections (123 ms) in the construction of the wavy plate's halves. (This was first written down as the inlet search's; step 062 found them to be the search for air-vent sites, and corrected it: the inlet's own search is one intersection.)
3. **Release verification is the kernel's time on a curved seam**: 1,757 of 2,069 ms (85 %) of the wavy plate's, in 40 calls (12 large intersections, 26 imports).
4. **Repeated work across candidates**: each candidate, refused or built, imports the product again in its own frame and exports it again for the inlet search (the frustum: 3 imports and 3 exports for 3 candidates, 1 of them built). Candidates on one axis (different offsets) share that frame and could share the solid (059); candidates on different axes cannot.
5. **A plan of a flat product is 61 to 116 kernel calls**; a curved one 165; a three-piece one thousands.

**What the counting engine is, and is not.** Plans made through it have the same masters in number, volume and triangle count, the same halves' volumes, the same fingerprint and the same log (tested). The order of the triangles in a mesh is not the same through the counting engine as through the plain one (two plain engines agree with each other), and the cause was not found, so the claim is that content and not that bytes are unchanged.

**Not done.** No operation was removed (059 to 062 and 067 are where that is done, with this as the baseline); the timing of the planner's threads is wall time summed over calls; the inlet and the registration geometry are counted as the Booleans they make, not as search steps of their own; one product of each kind.

## Phase 6, step 060: the seam extension made of patches, not of triangles

**What was wasteful** (step 058): the faces of the product that lie on the seam (the end face of a tapered body, the flat bottom or rim of a cup) are extended through the seam by one wall, so that the kernel meets them transversally and leaves no zero-thickness membrane over the footprint. This was done one triangle at a time: a prism, a solid, an import and a place in the union for each, fifty for the end face of a tapered body. The frustum's plan made **59 imports, 56 of them these**, and the union had to dissolve the walls between the prisms.

**What it is now** (`patchPrismMeshes`, `PlannerCommon.cpp`): the faces that share an edge are joined into patches, and a patch is extruded as ONE closed solid: its faces below, the same faces shifted above (turned over), a wall along its boundary edges. For faces that project one to one along the shift (the faces of a seam plane; the faces on a height field, which has one height at each point) this is exactly the union of their separate prisms, without the walls between them. A patch the single solid cannot represent safely is returned as its separate prisms: a vertex where two loops of its boundary touch (the walls would share an edge), an edge used by more than two faces, an edge used twice the same way. Nothing else changed: the same faces are chosen, with the same tests, and the extension is added to the product in the same union.

**Held to** (`tst_master_seam_extension`):
- **the patch solid is the union of the separate prisms** (kernel union volumes): a disc of 48 faces (1 solid instead of 48; 1014.971692 mm^3 both ways), a ring of 96 faces (a washer's end: 1 instead of 96; 2017.412865 against 2017.412865, 1e-16 apart), two discs (2 solids), a graph over a grid of 72 faces (1 instead of 72; 108.000000 both ways) and two triangles meeting at one corner (the fallback: 2 separate prisms, 2.000000 both ways);
- **flat-ended, tapered, ringed and turned products plan as before**: a tapered frustum, a cylinder, a washer, a box, a turned frustum and a turned, moved washer: each planned with two masters, each half one closed solid (no second body, none sealed: the planner's own check) and the independent re-verification clean. The plan of the frustum makes **12 imports instead of 59, 69 kernel calls instead of 116, the construction of the halves 22 calls and 22.9 ms instead of 69 calls and 37.8 ms, the plan 127 ms instead of 146** (the same count through the counting engine of step 058); the other flat products have no face on their seam and are unchanged (9 imports).

**Checks.** 85 test programs pass; 208 fixtures, 178 successes (the stall of step 054's run did not recur), none failing; both campaigns (39 + 39 rows) have no row that differs; the encoding check reports 346 files, 0 problems. The flat classes of the fixture run took 3.3 to 13.9 s each in total, against 5.9 to 19.8 s in the run before (a slow one) and 2.5 to 12.7 s in the best earlier run: inside the machine's noise, so a fixture run does not show the saving; what is shown is the count of the kernel's calls.

**Not done.** The other prisms of the construction (the headspace columns of a three-piece mold, the shadow prisms of its side-core split, the sweeps' prisms) were not merged: their faces are not coplanar and a connected patch of faces that face the same way need not project one to one (a spiral ramp does not), so the merge is not safe there without a test of the projection, which was not made. No operation was removed other than these imports; the inlet search's Booleans (62) and the repeated import of the product (59) are the next.

## Phase 6, step 062: the inlet search, audited

**What was audited.** `findInlet` looks for a point near the top of the product where a disc (the base of the final-cast channel) lies wholly inside it. For each radius (the default and 0.6 and 0.35 of it, never under 1.2 mm), each depth below the apex and each of up to 60 sites it first asks rays whether a point of the disc is surely outside the product (a vertical ray over a tree of the triangles' footprints; a ray that grazes proves nothing), and only a site the rays cannot refuse goes to the Boolean (a thin slab of the disc intersected with the product, accepted when 99.9 % of it is inside). The Boolean is the rigorous final check and is unchanged.

**Result of the audit: nothing to remove.** Counted through the counting engine (`tst_master_inlet`): the inlet search makes **one intersection for a plan, whatever the product**: a thin plate 3.2 mm thick, a cube of 8 mm, a tapered frustum, the same turned, an organic blob and a wavy plate (a top that dips by 4 mm between the points of a disc) each made one, and the candidates that were refused (the frustum's two without an inlet) made none, the rays having refused every site. The ray test is already doing what the directive asks of a ranking by clearance and wall thickness: it refuses a site by what is above and beside it before any Boolean is spent. A stronger ray test (three heights, thirty-one points) was written and then taken out: with the inlet at one Boolean there was nothing for it to save, and it would have refused sites the Boolean accepts (a hole under 0.1 % of the slab).

**A correction to step 058.** The 33 intersections in the construction of the wavy plate's halves, which step 058 recorded as the inlet search's, are **the search for sites for air vents**: one slab check for each high point of the cavity until the vents are full. With the vents off the same plan makes 1 intersection in that stage instead of 33 (`theBooleansOfAWavyPlateAreItsVentsAndNotItsInlet`: 33 with, 1 without; the inlet's stage is 1 in both). The vent search is 123 ms of a plan of 1.8 s (7 %); it is the next candidate for a ray test of the same kind (065, the vents).

**The inlet's size, as manufacturing constraints** (`MasterTolerances.h`, named and with their reasons, the same values as before; they were numbers in the code): the radius is 4 % of the product's largest extent, never under 3 mm (a thinner channel does not fill) nor over 8 mm (a wider one costs mold and a bigger plug on the master); where that does not fit it is tried at 0.6 and then 0.35 of it, never under 1.2 mm (about three nozzle widths across). A process profile that sets the radius (`sprueRadiusMm`) overrides all of it.

**Controls** (all planned with two masters, independent check clean): thin (a plate 3.2 mm thick), small (a cube of 8 mm), tapered, tapered and turned, organic (a blob with dimples), a curved top. **No valid inlet** is identified and named: a needle 2 mm across (no disc of 1.2 mm radius fits) and a cup with a wall 1.5 mm thick are refused as `construction_failure/no_inlet`.

**Not done.** The ray ranking of sites by clearance was not built (the audit found it unnecessary); the vent search was not touched (065); the 99.9 % acceptance of the slab is unchanged.

## Phase 6, step 059: reusing the source solids: measured, and not worth a cache

**Question.** Step 058 saw each candidate import the product again and export it again. Would a cache of the source solid within a job (keyed by the pull frame and the snapping of the seam) spare real work, when the kernel's ownership allows it? Before building one, the counting engine (step 058) was given a fingerprint of every import (coordinates, triangles, tolerance) and counts the imports that repeat an earlier one of the same plan, with the time they took and the stage they were in (`tst_master_source_reuse`).

**Measured** (ten products: a box, a frustum, the same turned, a cylinder, a washer, a mushroom, a dimpled blob, a wavy plate, a flanged body at half size whose flat candidates fail on one axis, a block with two holes planned as a three-piece mold):

| product | imports | repeats of an earlier import | where |
|---|---|---|---|
| box, frustum (turned or not), cylinder, washer, mushroom, blob | 9 to 12 | **0** | |
| wavy plate (curved) | 34 (152 ms) | 5, all of the product's size: 49 ms, **2.6 % of the plan** | verifying_release |
| half-size flange (3 candidates on one axis) | 112 (106 ms) | 5, all of the product's size: 19 ms, 1.1 % | verifying_release |
| block with two holes (three-piece) | 3,873 (69 ms) | 1,862 (33 ms) of which 8 of the product's size (3.9 ms) | choosing_seam (7), finalizing (1) |
| **all ten** | 4,086 (343 ms) | 1,872 (**101 ms, 1.16 % of 8.7 s of plans**) | |

**Why it is not worth a cache.**
1. The flat and tapered plans repeat nothing: each candidate that is built is on its own axis and its own frame, so no solid can be shared; candidates on one axis (the flange's three, whose pull meshes are identical) repeat no import at all in the construction either.
2. Every product-sized repeat that exists is in **the release verification** (five in each curved plan) and in the three-piece's shadow construction. The verification imports the product in each of its overlap tasks *on that task's own copy of the engine*, which is the design of steps 011 and 070 (a solid belongs to the engine that made it; six simultaneous sweeps once crashed the kernel). A solid cannot be handed from one copy to another, so these repeats are the price of the thread safety and are not removable by a cache.
3. What remains in the main engine is zero in these plans. The ceiling on what a cache could spare is the 101 ms above (1.16 % of the plans; 2.6 % of a curved one), and most of it is on engines it could not be shared with.
4. A cache has a cost the counting does not show: it would hold a solid and a mesh of the product for each frame tried (a dense product is 100,000 triangles and more), where today each is freed when its candidate is.

**Decision.** No cache was built. The step's gate (measured memory and CPU, geometry equivalence) is met by the measurement: the CPU a cache could spare is bounded at 1.2 % of the plans and the memory it would take is measured against it only in principle; nothing was changed, so equivalence is the identity.

**Transformation data.** The rotated copy of the product for each candidate (`rotatedMesh`) is a pass over its vertices, not a kernel call; at 100,000 triangles it is a few milliseconds and was not counted as repeated materialization.

**What was added.** The counting engine fingerprints imports and reports repeats, large repeats and the stages they fall in (`EngineCountTable::noteImport`), for the next measurement of this kind.

**Not done.** The product's re-export for the inlet search (the exports of step 058) was not measured as repeats; a sweep in which the thread copies are given the product as mesh and not as solid (they already import it) was not tried; ten products.

## Phase 6, step 066: the finished masters held to documented print criteria

**What existed.** The planner already refused a master that cannot be built as one closed solid, checked the build volume (with a quarter turn about the vertical), declared the thinnest wall it had measured (`minimumWallMm`, from the construction's own numbers) and warned of overhangs. What it did not do was look at the output: the claims were made from the numbers the master was built from.

**The criteria** (`checkPrintability`, `core/master/MasterPrintability.h`), measured on each master's mesh as delivered, in its own manufacturing frame:
1. **one closed body**: one component, watertight, manifold, with volume;
2. **stands on the bed**: its lowest point is z = 0 (within 1e-6 mm) and it has a flat underside of at least 1 mm^2 to stand on;
3. **fits the printer**: its box (width, depth, height) lies within the build volume, as it is or turned a quarter turn about the vertical; "no build volume given" is said and is not a failure;
4. **walls**: a ray from the centre of every face on the outside of its box (a vertical face at the box's edge) and of the underside, inward along the face's own normal to the first face it meets: the shortest is the **measured wall**. It must be at least what the plan declares (98 % of `minimumWallMm`) and at least the thin-feature limit of the planner (1.2 mm);
5. **overhang**: the area facing down steeper than 45 degrees above the bed, with the assumption it carries (print support), reported and never a failure.
Nothing here says anything about the strength of a print, the adhesion of its layers or how the mold-making material will behave: those need data this planner does not have, and the plan's residual-uncertainty list says so.

**Held to** (`tst_master_printability`):
- **real plans meet them**: a box, a tapered frustum, the same turned and moved 150 mm, a cylinder, a curved-seam wavy plate and a three-piece block, 13 masters in all, with and without a build volume (250 x 210 x 210): every criterion met on every master. The measured walls are 4.0 to 4.4 mm against declared walls of 3.25 to 4 mm (the declaration is the safe side), and the tallest master stands 59 mm; no overhang needs support in any;
- **each criterion is seen to fail** on a master made to break it: lifted 5 mm off the bed; a printer of 20 mm; a second body; a declared wall three times the measured one; a shell with a 0.5 mm wall (under the thin-feature limit, though as declared); and a ledge facing down, whose 1,000 mm^2 and more of overhang is reported as an assumption and is not a failure.

**In the plan.** Every plan's log now has a line for each master with each criterion, met or not, and the figure ("printability, Master A: one closed body met; stands on the bed met; ...; wall as declared met (4.317 against 3.25); ..."). A criterion that is not met is a warning on the plan, with its figures (none was, in any plan here).

**Draft.** The intentional draft of the mold block's outer sides (2 degrees, flat seams, report addendum 6) is on faces outside the product's impression, so the reproduced surface is not changed by it; the fidelity measure (`fidelity`, the reproduction deviation of the assembled halves from the product) is independent of it and unchanged. Curved seams and three-piece molds are not drafted and say so.

**Not done.** The thickness of the *impression* (a thin rib of the product becomes a thin slot in the master and a thin wall in the half) is not a criterion here: the plan warns of the product's thin features when it has them (`findThinFeatures`) and the contact tolerance decides what a thin film is; the orientations in which a master could be printed other than the one it is built in (054 lists the pour orientations; print orientation for a given printer is not chosen again); support volume is not estimated, only the area that needs it.

## Phase 6, step 061: complementary halves: the halves were already complementary; the check that can be afforded is a volume bound

**What exists.** The halves are already built as W_i = D_i - (the product extended along the release) from two domains that together are the envelope: on a flat seam the two boxes (or drafted blocks) above and under the seam plane; on a curved seam the body under the height field and the envelope without it. So the construction asked for is the one in the code. What was missing was a check on it before the halves are given keys and vents, inverted and swept.

**What was tried.** The test the step describes is pairwise: the two domains share no volume, neither half holds any of the product, and the cavity left between the halves holds the product. Each is a Boolean on the whole of a half. Built that way (three intersections of whole halves with each other and with the product, volumes of both domains and halves), the check cost 3 kernel calls on a box and a few ms, and every fixture passed except one: `knife-edge lens, wavy underside #1` (curved-holdout-thin, non-gating, a plan of 250 s with its sweeps close to the kernel's 60 s guard) stalled in its release sweep (`kernel_stalled`, 66 to 82 s) in five runs of five, alone and in the suite, and it succeeded in 251 s in the run of the same function on the committed code. Variants that were tried to find the cost: releasing the domain solids after the check; disabling the check and keeping the domain solids alive (stalled too); a check with no new Boolean on curved seams, only volumes (stalled too). A plausible cause, not established: the kernel evaluates a tree of Booleans lazily and in one batch; a volume asked for early forces the halves' trees before the keys are added, and the later operations then cost more. The patch is kept at `logs/mm-v3/061-construction.patch` and not applied.

**What was built.** A check from volumes that the construction forces anyway (the halves are tested for emptiness and validity at that point): the envelope's cavity (the volume of the two domains less the two halves) must be at least the product, less the volume of the three keys added to the halves (a bound taken from the key radius, height, clearance and the seam's range under each key), less the larger of 0.05 mm^3 and 0.01 % of the product. Under it, the plan is refused as `ConstructionFailure` ("the halves are not complementary: ...", cause `partition`) before the masters are made. A half that holds a piece of the product larger than the keys' volume, or two halves that overlap by more, trips it.

**Measured.** With it, `knife-edge lens, wavy underside #1` succeeds alone (253.6 s, as at the committed code) and the other 207 fixtures are unchanged; in the whole suite (88 programs pass) it stalled in that fixture once more (it did in the previous full run too, and did not in the one before that), which is the intermittent stall already on the ledger (about 2 of 22 runs before this step); with 061 in place it has stalled in 2 of 2 full runs. That is not enough runs to say the rate changed, and not few enough to say it did not.

**What it does not do.** It does not test that the two halves are disjoint, nor that no half holds product: a half with a product intrusion smaller than the keys' volume (hundreds of mm^3 on a plan with 3 mm keys) passes it. Those tests are the pairwise Booleans that were tried and left out. The fidelity measure and the release sweeps (steps already in the planner) still catch what the bound lets through, but after the inversion, not before it.

**Status.** FAIL, kept: the construction is as the step describes, a check exists, and the pairwise check the gate names was not afforded on dense curved plans. The decision on whether to accept the bound as the gate, or to accept the pairwise check and move the borderline fixture (it is non-gating), is left to the owner.

## Phase 6, step 067: benchmark of the construction, old against new

**Matched cases.** The old construction is commit `2b7b419` (step 058: the counting engine exists, the construction is as before steps 060, 061, 062 and 066); the new is the head. Both were built from separate worktrees and run on the same machine with the same test (`tst_master_construction_profile`, five runs each, medians; peak working set polled every 50 ms). Scripts and raw output: `logs/mm-v3/bench067/`.

| case | plan ms old -> new | kernel ms | kernel calls | Booleans | imports | exports |
|---|---|---|---|---|---|---|
| box (flat) | 88 -> 93 | 40 -> 41 | 61 -> 61 | 24 -> 24 | 9 -> 9 | 11 -> 11 |
| frustum (2 candidates refused for the inlet) | 144 -> 131 | 91 -> 71 | **116 -> 69** | 25 -> 25 | **59 -> 12** | 13 -> 13 |
| wavy plate (curved seam) | 2,142 -> 2,110 | 2,596 -> 2,421 | 165 -> 165 | 70 -> 70 | 34 -> 34 | 11 -> 11 |
| block with two holes (three-piece) | 4,909 -> 4,348 | 3,698 -> 3,132 | 4,250 -> 4,250 | 253 -> 253 | 3,873 -> 3,873 | 29 -> 29 |

Peak scratch (peak working set of the whole test program, five runs): old 92, 96, 94, 94, 99 MiB; new 91, 94, 87, 86, 99 MiB: no increase. The counts are exact (the same in every run); the times are medians of five and the spread of one case is about 10 %, so the box (+5 ms) and the plate (-1.5 %) are unchanged and the frustum (-9 %) and the three-piece block (-11 %) are not larger than their spread. What changed is what steps 060 and 062 intended: the frustum's seam extension makes 47 fewer kernel calls and 47 fewer imports; step 061's bound and step 066's printability checks ask the kernel for nothing the construction had not already evaluated (box: 61 calls before and after).

**Independently checked geometry.** The 146 fixtures of the suite, each independently checked, give the same verdicts at the head as in the last run before step 058 (`fixF3`): 145 of 146 succeed in both; the one that differs (`knife-edge lens, wavy underside #1`) is the stall described below and is not a change in geometry. All 88 programs pass.

**Regression.** Times in two full-suite reports differ by up to 1.5x on the same fixtures (`knife-edge lens, wavy underside #2`: 11.8, 12.1, 20.2, 17.4 s in four reports), and so a comparison of two reports is not a comparison of two codes. Compared back to back in one session (the thin-column fixtures, head against `05c9cb6`, the commit before step 061): the same times to within 1 to 4 % (13.4 and 13.4 s; 13.2 and 12.6; 28.2 and 24.0; 57.2 and 55.9; 71.3 and 70.6). No regression that this method can see.

**Correction to step 061.** In that same back-to-back run, `knife-edge lens, wavy underside #1` *stalled* at `05c9cb6`, which has none of step 061's code (kernel_stalled, 67 s), and *succeeded* at the head (185 s). So the stall of that fixture is intermittent in either code, and the five stalls I took in step 061 as caused by the pairwise check, against one success without it, were not enough to say so; the variant with the check disabled stalled as well, which said as much. Step 061 therefore stays FAIL for its own reason (the pairwise tests were not built into the planner) and the cost attributed to them is not established. The 061 text above is left as written, with this correction.

**Superseded code.** The construction's per-triangle seam extension was replaced in place by step 060 (`extendedPart` now builds one solid for each patch). Every caller of `prismMesh`, the function it used, was checked: it is still the building block of the headspace in the three-piece construction, the shadow prisms of the side cores, the release sweeps' prisms and of the patch prisms themselves, so it is not superseded and nothing was removed. No other construction function was replaced.

**Not done.** Peak scratch is the whole program's, not the construction's alone; a dense product (100,000 triangles) was not benchmarked old against new (the fixtures' densest are a few thousand triangles); the old build is one commit, not the original planner of step 001.

## Phase 1, step 008: one real trace with its counters and units

**What was missing.** The ledger had the stage trace (`CRAFT_MASTER_TRACE`) and an external measuring script, and lacked the sweep/prism/Boolean/candidate counters, the export size and the figures of the process. Step 058 added the counters (the counting kernel engine); this step puts them in one trace with the process figures and units, as a test that produces the report (`tst_master_trace_report`, `CRAFT_TRACE_REPORT=<file>`), and keeps one real run as `MASTER_MOLD_V3_TRACE_008.txt`.

**What a trace holds**, per plan: triangles in; outcome (or the failure code and **subcode**); wall in ms from a monotonic clock; process CPU in s; threads (a snapshot of the process); working set and private bytes in MiB with their peaks; per stage the kernel calls by kind with their milliseconds; totals of kernel calls, Booleans, imports, exports and triangles through the kernel; candidates built, refused and skipped (the plan's own schedule line); the size of what was delivered, in bytes (masters and halves: double positions and 32-bit indices); the clock at which each stage began. No per-triangle line is written.

**The real trace** (four plans: a flat-seam frustum, a curved-seam wavy plate, a three-piece block, and a cup refused as `no_inlet`):
- frustum: 126 ms, 0.16 s CPU, 69 kernel calls (25 Booleans, 12 imports, 13 exports), 54,768 bytes delivered, 1 candidate built and 2 refused before cutting;
- wavy plate: 1,933 ms, 3.66 s CPU, 165 kernel calls (70 Booleans), 613,344 bytes delivered; 1,852 ms of 1,933 ms in the kernel are in `verifying_release`;
- three-piece block: 4,291 ms, 6.08 s CPU, 4,250 kernel calls (3,873 imports), 40,560 bytes; 2,796 ms of the kernel's time in `choosing_seam`;
- cup, wall 1.5 mm: refused in 769 ms, subcode `no_inlet`, 2.23 s CPU; peak working set of the process 97 MiB in all.

**Not covered** (the gate asks for one trace, which this is; these are what it is not): **the process tree** (the application plans in a worker process; this program is one process, so the worker's own figures and the sum over the tree were not taken); **GPU/VRAM** (none is used by the planner and none was measured); **allocation counts** (estimated scratch is the working-set and private figures, not an allocator's count); thread count is a snapshot at the end of the plan and not a peak; "private bytes" is the current value and the peak shown is the process's peak commit.

## Phase 1, step 021: validity in layers: a contract common to both tools, and what the audit found

**The layers** (`core/geometry/ValidityLayers.h`): **input representation** (not a triangle mesh: nothing to read, an index outside the vertex list, a coordinate that is not finite, a transform that cannot be applied); **closed solid** (a mesh that is not a closed, consistently wound, manifold solid with volume: open boundary, edge shared by more than two faces, flipped face, a surface that crosses itself, a component without volume); **manufacturing feasibility** (a closed solid the tool's rules cannot make something of: printer too small, no place for an inlet, keys that do not fit); **planner failure** (valid as far as is known and the tool got no answer: the search found nothing within its bounds, a limit stopped it, the kernel failed, a self-check was violated: not a statement about the model).

**What is common and what is not.** The vocabulary of the layers and the placement of each tool's own codes in them are common: `layerOfMoldPartSolidCode` (18 codes of direct Mold's part-solid validation), `layerOfMasterPreflightCode` (10 codes of Master Mold's preflight) and `layerOfMasterFailure` (Master's outcome code and subcode). The codes themselves, and every rule (what is repaired, what is refused, what only warns), are each tool's own and were not changed. A check that cannot finish (`part_solid_audit_budget_exceeded`, `self_intersection_check_limited`, `invalid_input/preflight_incomplete`) is placed in planner failure in both tools: a limit of the tool, not a property of the model.

**The audit** (`tst_validity_layers`: the same ten meshes, made from one cylinder, through `validateAndPreparePartSolid` and `runMeshPreflight` with the planner's own repair step before it):

| defect | direct Mold | Master Mold |
|---|---|---|
| closed cylinder | usable | usable |
| a NaN coordinate | refused `non_finite_vertex` | refused `non_finite_geometry` |
| an index past the vertex list | refused `triangle_reference_invalid` | refused as `non_finite_geometry` (the code is imprecise: both are input representation) |
| eight faces missing | refused `open_mesh` | refused `open_boundary_edge` |
| one face missing (a triangular hole) | **repaired**, warning `triangular_holes_repaired` | **refused** `open_boundary_edge` |
| one face flipped | **accepted, nothing said** | repaired without moving a point, and says so |
| a face twice | face dropped, warning | repaired without moving a point, and says so |
| inside out (every face) | **accepted, nothing said** (winding normalised) | refused `invalid_volume` |
| two separate solids | usable, warning `multiple_components` | usable, warning `disconnected_component` |
| two solids that cross | refused `overlapping_components` | refused `self_intersection` |

Every blocker of both tools is in the same layer (input representation or closed solid) for the same defect. The differences in what each does are the tools' rules and are pinned by the test so that a change is seen.

**Findings.**
1. **Direct Mold does not test the orientation of neighbouring faces**: one flipped face passes with no blocker, no warning and no repair, where Master Mold finds it, repairs it and says so. A mold made from such a mesh is built on a surface whose normals disagree. The direct tool's validator is a port of the reference implementation (`partSolid.validator.ts`) and was not changed here: this is a decision for the owner (add a check, as Master has, or keep parity with the reference).
2. **Direct Mold accepts an inside-out solid silently** (it normalises the winding, as its header says), where Master refuses a solid of negative volume. Different rules, both defensible; only the silence is a finding.
3. **Master Mold reports an index outside the vertex list as `non_finite_geometry`.** The layer is right and the code is not precise.
4. The two tools disagree on a missing face (Mold repairs, Master refuses): the tools' rules, kept separate as the gate asks.

**Not done.** The tools do not emit their layer: the table is a lookup, used by the test and available to a panel; no panel or log shows the layer yet. The product's output validity (the closed-solid check of a finished master) is Master's `analyzeSolidBody` and was not placed under this contract beyond `not_single_closed_solid`. Manufacturing feasibility has no tool-independent rule yet: both tools' rules for it are their own.

## Phase 1, step 018: copies of the mesh: counted by the allocator, one removed

**How it was counted.** `tst_master_copy_account` replaces `operator new` in its own program and counts, during `planTwoPartMasters` on a seed made beforehand, the allocations of at least 64 KiB (the vectors of a mesh, of a tree, of an exported body, of a voxel grid) and their bytes, against the size of the mesh received. The same test was built and run at the committed head and after the change.

**Before and after** (a subdivided frustum, flat seam, planned to success):

| mesh | received | large allocations before | after | bytes before | after |
|---|---|---|---|---|---|
| 12,288 triangles | 221,208 bytes | 250 | 248 | 36,476,638 | **36,255,352** (-221,286) |
| 3,072 triangles | 55,320 bytes | 92 | 92 | 13,672,424 | 13,672,424 (the mesh is under 64 KiB: not counted) |
| 193 triangles, a face listed twice | 3,492 bytes | 66 | 66 | 11,200,242 | 11,200,242 |

The 12,288-triangle plan allocates 36 MB in large blocks: **164 meshes' worth**. The change is one mesh (-221,286 bytes, -2 allocations, the received mesh's size to 78 bytes). So the copies of the mesh the planner makes are not where its allocations are: the large blocks are the kernel's solids, the voxel census and the trees.

**What was removed.** (1) The planner copied the whole received seed at its start (`MasterSeedSnapshot seed = inputSeed`) so that a repair could replace it; it now plans the seed it was given and makes the copy only if a repair needs one (the 193-triangle case still copies, as it must). (2) At the end of every plan the mesh was converted again, float to double, for the thin-feature warnings; where the mesh was planned as received, the planning context's thin features are used (found once, for good) and no second conversion is made.

**Unchanged result.** All 91 programs pass (two of them timed out in the first full run while the machine slept: 54,779 s and 6,562 s of wall clock; run again alone they pass, the fixtures in 34 minutes). The 208 fixtures give 178 successes and none failing, the same verdicts as the run before this step; `knife-edge lens, wavy underside #1`, which stalled in the two runs before, succeeded.

**Hops outside the planner, read from the code and not measured.** The application builds the seed from the model's soup (`g.positions.assign`, an index list, then `buildMasterMoldSeedSnapshot`), `*start.request` copies the request with its seed, and the request is sent to the worker process and decoded there; each is a whole-mesh copy (a soup of N triangles is 36 N bytes in floats). Those hops need the application and its worker running and were not counted here; process isolation and the versioned wire are kept, as the step requires. `payloadOf` (float to double) is still called where a repair or the repair report needs both meshes, and `PlanningContext` keeps one copy of the prepared mesh by design (step 033).

**Not done.** No measurement across the worker boundary; the 164-meshes figure is not broken down by allocator (what the largest blocks are was not attributed); a dense mesh (100,000 triangles) was not counted.

## Phase 1, step 020: resources before and after the scheduling changes

**What is compared.** The same program (`tst_master_resources`) built at `399c75b` (the commit before step 011, so before sweep threads owning their engine, the one job budget, the early refusal of candidates, the bounded candidate schedule and the reserve) and at the head, run on the same machine, three runs of each case; a thread polls the process every 10 ms for its thread count and working set (the polling is the same in both builds and adds to the CPU of both). Raw lines: `logs/mm-v3/res020-old.txt`, `res020-new.txt`.

| case (median of 3) | wall s | process CPU s | threads peak | working set MiB |
|---|---|---|---|---|
| box | 0.07 -> 0.10 | 0.11 -> 0.16 | 6 -> 6 | 17.2 -> 16.7 |
| frustum, turned | 0.16 -> 0.16 | 0.27 -> 0.25 | 6 -> 6 | 18.2 -> 17.3 |
| frustum, 12,288 triangles | 2.21 -> 1.90 | 3.73 -> 3.09 | 6 -> 6 | 47.0 -> 44.6 |
| wavy plate (curved seam) | **4.23 -> 2.08** | **7.22 -> 5.19** | 7 -> 9 | 59.3 -> **96.0** |
| block with two holes (three-piece) | **7.26 -> 4.68** | **12.36 -> 9.53** | 6 -> 9 | 49.1 -> 61.2 |
| cup, wall 1.5 mm, refused `no_inlet` | **3.03 -> 0.99** | **5.09 -> 3.52** | 4 -> 9 | 45.9 -> 54.6 |

**Gains.** A plan that finds its way sooner spends less: the curved plate takes half the time and 28 % less CPU; the three-piece block 36 % less time and 23 % less CPU; the refused cup one third of the time (candidates without an inlet are refused before anything is cut: step 043). The 12,288-triangle plan is 14 % faster. Outcomes are the same in every case (success, or the same refusal `no_inlet`).

**Regressions, and what they are.** (1) Small plans are slower by tens of milliseconds (the box +30 ms and +0.05 s CPU): the plan now measures each master against the print criteria (step 066), analyses how each could be poured (054) and keeps a log of both. A 3 % cost on the 12k plan, 50 ms on a box. (2) The working set of the curved plate is 62 % higher (59 -> 96 MiB) and the three-piece 25 %: more sweeps run at once (thread peak 7 -> 9) and each owns its engine copy (step 011), which is the price of the crash it removes. All of it is within the 80 % of free memory the job is held to. (3) Thread peak is higher in the plans that sweep (9 against 6 or 7). Nothing is leaked: the process is back at the same thread count after the plan.

**Cancellation and the deadline** (the three-piece block, a plan of about 4.7 s, three runs):
- cancelled after 1 s: it stopped **1 to 13 ms after** the cancel, in both builds (0.018 s before, 0.001 s now), by the exception the contract specifies (`CodedError("cancelled")`); CPU at the stop is 1.7 s before and 3.7 s now, because more threads were running when it came;
- given a deadline 1.5 s ahead: the old planner ran to the deadline and stopped 18 ms after it with `resource_limit/deadline`; the new one **ended 0.5 s before it with `no_feasible_plan/search_exhausted`**: no phase starts in the last 20 s of a budget (step 044's reserve), a 1.5 s budget is all reserve, and the failure did not say so. **A defect, found by this comparison and fixed:** a search that was held back by the reserve and found nothing now ends as `resource_limit/deadline`, with a message that says what the reserve kept back, and carries its search log (the test of 044 that reads that log passes); the new harness test asserts the code. Budgets above the reserve are unchanged.

**Safety tests and the baseline subset.** Full suite 92 programs (the new one included): all pass after the fix, the 044 reserve test (`tst_master_early_rejection`) failing once on the intermediate version and passing on the final one; the 208 fixtures give 178 successes, none failing, none changed; cancel, reset, input change, timeout and teardown tests of steps 012 to 019 pass. The suite was not run a second time end to end after the one-line change to the failure's diagnostics; the programs that read failures (early rejection, wire, campaign, worker) were run again and pass.

**Superseded paths and obsolete controls.** The detached sweep thread holding the caller's engine was removed in step 011; the profile's controls (`MasterProfile.h`) were each checked for a use outside it: none is unused, so nothing was removed.

**Limits.** One machine, three runs, the sampler's own CPU in every figure; the application and its worker process were not measured (in the application a cancel kills the worker, which this in-process harness does not model); the old build is one commit, not the original planner; CPU is the process's, and not split by thread.

## Phase 8, step 084: bounded geometry caching: the cache that exists, the repetition measured, none added

**The cache that exists.** `PlanningContext` (step 033) is the job's cache of what is derived from its mesh: the triangles with their normals, the tree for ray and distance queries, the thin features, each built on first use, once, whichever thread asks first. Its identity is the content: a fingerprint of the vertices and triangles in order (`fingerprintOf`), and `describes()` says whether a mesh is the one it was made from, which is the whole of invalidation: a different mesh is a different context, and nothing in it can be set. It owns its copy of the mesh and the derived data, and it is released with the job. Tests of hit and miss, invalidation and lifetime: `tst_master_context` (build counts of 1 whatever the number of asks and threads; a mesh that differs in any way is not described; the context outlives the seed it was made from; it cannot be copied or assigned).

**Per-job repetition, measured** (`tst_master_repetition`, using an optional count of the trees a plan builds, `TriangleTreeLedger`, off unless a program turns it on; a tree is identified for the count by its triangle count and a hash of its first triangles): a box, a 12,288-triangle frustum, the curved plate and the three-piece block build 6, 6, 6 and 7 trees, **over 6, 6, 6 and 7 different meshes: no mesh's tree is built twice**. What the plan builds trees of are the product, its candidate halves and the finished masters, each a different mesh. All the trees of a plan, at the cost per triangle of the product's own, are 0.7 % (box), 4.6 % (12k frustum), 1.5 % (plate) and under 0.1 % (three-piece) of its time; a 12,288-triangle tree takes 17 ms of a 1.9 s plan.

**Decision: no cache across jobs.** A cache that outlives a job (to spare a second plan of the same model with another profile) could save the tree and triangle set of the product: at most the 4.6 % above. Its cost is what the step lists: an identity over content, transform, profile, tolerance and algorithm version, a budget in bytes, eviction and a clear on every import, and a rule that no result computed with other tolerances is reused. The saving is below the spread of a plan's time (10 %), so none was built. The identity such a cache would need is already the context's (`fingerprint`), and the staleness identity of the application's store (`masterSeedStalenessIdentity`) already ends a result when the model, printer or profile changes; process isolation is unchanged.

**Not done.** A cross-job cache; the unmeasured part of the repetition (the triangle sets of `buildTriSet`, built in four places, are not counted; the trees are the costly structure); the hash that identifies a tree for the count is not an identity (two meshes that agree in their first 64 triangles would be taken as one).

## Phase 8, step 089: removal ledger

**How it was searched.** Every function declared in the headers of `core/master` and `core/geometry` was counted in production code (`core`, `app`, `engines`, `io`, `viewport`, `tools`) outside its own header, and in the tests; the ones whose only production occurrence is their definition were each checked by hand. The environment flags, the Qt properties of the application's Master Mold state, the entries of the profile (`MasterProfile.h`, checked in step 020), and the sources and tests listed in the CMake files were checked separately.

| item | callers outside tests | decision |
|---|---|---|
| `masterOutcomeCodeFromName` | none (the wire carries the code as a number) | **removed** (header and definition); its three round-trip assertions in `tst_master_contract`, `tst_master_wire` and `tst_master_twopart` replaced by checks that the names are distinct and not empty |
| `encodeMasterMoldOutcome`, `decodeMasterMoldOutcome` and the wire kind 3 | none: the application sends a request and a result (an outcome inside it) | **removed**; the six outcome round-trip and refusal tests of `tst_master_contract` now put the outcome in a result, so the same checks (a decoded success is re-validated; a failure must be consistent; truncated bytes are refused) run through the path the application uses |
| `evaluatePlanarAxis` | none (a 3-line wrapper, documented "for tests and diagnostics") | **kept**: the tests of the flat axis use it as the readable form of the scan |
| `MasterPieces` (`planWithPieces`), `proposeSplit`, `trapProfileAlong` | none | **kept**: the owner decided to keep the piece planner (about 500 lines with its tests); it stays, as the ledger already says |
| `searchOrderedPartition`, `exactBlockedMask` and the ordered-partition files | none | **kept**: the prototype of steps 051 and 052 and its tests, which the unmet requirement of step 053 refers to |
| `checkPartitionGeometry` | none | **kept**: a test and diagnostic by design (stated in its header) |
| `validityLayerName` and the three `layerOf...` tables (step 021) | none yet | **kept**: the contract this step's neighbour added; no panel reads it yet |
| `mul`, `closestPoint`, `rayTriangle`, `rayHitsBox` (`TriangleTree.h`) | members and helpers of the tree, called from inside it | kept: not dead |
| environment flags | `CRAFT_MASTER_TRACE` and `CRAFT_TRACE_LEVELSET` (production); the tests' own switches are in tests | kept: both are documented and are traces |
| Qt properties, QML state, wire fields, CMake entries | each Master Mold property is read by the QML; every source in `core/master` is in the build; every test source exists | nothing to remove |

**Earlier removals** (from the ledger's first entry for this step): dead helpers and a switch.

**Build and tests.** A clean build with no warning of an unreferenced function; the programs that read what was removed (`tst_master_contract`, `tst_master_wire`, `tst_master_twopart`, `tst_master_store`, `tst_master_export`, `tst_geometry_worker`) pass. The full suite was not run a second time for these two removals (they are definitions with no production caller).

**Not done.** The prototype of the ordered partition and the piece planner remain without a production caller: the first is kept for the step it belongs to, the second by the owner's decision; neither is called from the planner. Direct Mold and product-splitting code was not touched. A search by symbol does not see a function reached only through a pointer or a macro; none was found.

## Phase 8, step 085: data layout: the column builder's temporaries

**Where the allocations are.** `tst_master_copy_account` now also attributes the large allocations of a plan to the stage in which they were made. A 12,288-triangle plan allocates 36 MB in blocks of 64 KiB and more, none above 1 MiB (the blocks are many and small, 160 of them between 64 and 128 KiB); by stage, `finalizing` (the fidelity measure, the print criteria, the pour analysis) is 46 % of the bytes in that plan and 64 to 72 % in the small plans, `verifying_release` 13 to 28 %. The pour analysis of each half (step 054: 120 axes through the column builder) and the ranking of axes before it are the loops that cast columns, one grid for each axis.

**What was wrong with the layout.** The column builder (`buildColumns`, `MasterSplit.cpp`) kept the crossings of each column in a vector of its own (`std::vector<std::vector<float>>`, one vector for each of up to tens of thousands of columns), then copied them all into the compact arrays it returns. Ranking 105 axes of a 12,288-triangle mesh at 80 columns made **916,597 heap allocations** for it.

**The change.** The crossings are collected in one array of (column, height) and laid out by a counting sort into the same compact arrays (offsets and heights), each column sorted, an odd column dropping its last height as before. Nothing the builder returns changes.

**Measured** (same machine, `tst_master_columns_layout`, three runs each):

| | before | after |
|---|---|---|
| heap allocations, ranking of 105 axes, 12,288 triangles | 916,597 | **757** (-99.9 %) |
| bytes allocated | 51.0 MiB | 42.8 MiB (-16 %) |
| time (up to four threads) | 93 ms | **56 ms** (-40 %) |
| digest of everything the ranking reports, 4 meshes x 2 refinements, every double to the last bit | `0f407499c28a9a7b` | `0f407499c28a9a7b` (identical, pinned in the test) |

**Whole plans** (`tst_master_resources`, medians of 3, before the change against after): box 0.16 to 0.12 s CPU, turned frustum 0.25 to 0.20 s; the 12k frustum, the curved plate, the three-piece block and the refused cup are within the noise (wall within 8 %, CPU +0 to +9 %, peak working set -7 % to +8 %). The columns are a small share of a large plan; the saving is the allocator's and shows in the small plans. 94 programs pass and the 208 fixtures give the same 178 successes with none changed or failing (total plan time 1,174 s to 1,142 s, within the run-to-run spread).

**Not done.** The time targets of this step's first measurement (49k to 998k triangles, 5 to 136 s against 5 to 60 s) are missed as before: the time of a large plan is the kernel's Booleans, not the layout. The planner's own conversions (float to double at four places) and the `MeshPayload` duplicate of the mesh held by the context were not compacted. Whether the viewer uploads the invisible intermediate bodies (the virtual working halves) to the GPU was not measured here; no GPU figure was taken. A peak figure for the large plans in the worker was not taken again.

## Phase 8, step 087: end to end, and the memory limit that was not enforced

**What was open.** The ledger had met the part of the gate about false successes (no false success in the 208 fixtures or either 39-shape set; the three-piece plans are read back in single precision before delivery) and left three things: the memory limit is not enforced (a soft limit is checked between the planner's steps, and a single kernel call can run past it); GPU use not measured; the UI preview and export of a three-piece plan not seen in a manual session.

**The memory limit is now enforced by the operating system.** The geometry worker puts itself in a job object with a per-process memory limit before it plans (`applyHardMemoryLimit`, `GeometryWorker.cpp`): by default the soft limit and half as much again and 256 MiB of room, or the value a job asks for (`hardMemoryLimitMb`). An allocation past it fails, the planner reports it as `resource_limit/memory` (step 017's mapping of `bad_alloc`) and the worker returns a structured failure. Test (`aHardMemoryCeilingBoundsAJobTheSoftLimitDoesNotSee`, a real worker process, a 7,200-triangle sphere): with a ceiling of 40 MiB and no soft limit at all the job **returned `resource_limit/memory`, its private bytes at 39.9 MiB**; the same job with a ceiling of 16 GiB made its plan (peak private 53.7 MiB) untouched. The worker's other tests (soft limit, deadline, cancel, kill, no orphan) pass unchanged.

**GPU.** The geometry worker is the application's executable started as `--geometry-worker`; it creates a `QCoreApplication` and nothing else (no window, no QML, no graphics context: `main.cpp`), so a plan needs no GPU and uses none, by construction and by the tests that run it with no window. **Not measured:** the viewer's use of the GPU for the preview (whether the virtual working halves, which are not drawn, are uploaded) was not looked at; no GPU or VRAM counter was read.

**The re-run.** Preparation, planning, construction, validation, worker transport, UI state and export are the programs of the suite: 94 programs pass (the worker, the wire, the store with its staleness identity, the export, the application smoke tests with a Master Mold, a Master Mold flag, a standalone Master Mold), and the 208 fixtures give the same 178 successes, none failing, none changed. No stale geometry: the store ends a result when the model, the printer or the profile changes (step 084's note; the store's own tests).

**Not done.** A manual session of the application's preview and export of a three-piece plan was not run (the smoke tests and the export tests cover them, as before). The viewer's GPU use is unmeasured. The hard ceiling is Windows only (a job object); on another platform nothing is set and the soft limit alone applies, and it says so on stderr. A process killed by the ceiling instead of failing an allocation is reported by the application as a worker that died, which the application already handles.

## Phase 9, step 096: controlled performance campaign

**Design.** The same program, `master_campaign_case` (`native/tests/master_campaign_case.cpp`, one case planned once per process), was built at the baseline `7593b5c` (the last commit before the first V3 commit) and at the head (`c5ea060`), both Release, from the same source file, so the input and the measurements are the same. `scripts/native/master/run_campaign.ps1` starts a fresh process per run, **alternating the two builds within each round** so that drift in the machine hits both, ten rounds per case; it adds what only a parent can read (total processor time of the process, its child processes, the GPU counters of that process polled every 100 ms). `summarize_campaign.py` separates the outcomes (success, refusal, timeout, unverified, other) and reports sample count, P50 and P95 (nearest rank: with n = 10 the P95 is the largest sample), the range and the coefficient of variation. Raw data (170 runs, one JSON line each) and the summary: `docs/native-migration/campaign-096/raw.jsonl`, `summary.md`. Machine: Intel Core i7-8550U, 4 cores / 8 logical, 16 GiB; the budget is the planner's own (no deadline) except the timeout case (1.5 s).

**Reproduce:** build `master_campaign_case` at each commit (`cmake --preset windows-release`, `cmake --build --preset windows-release --target master_campaign_case`, the source file copied into `native/tests` and its `craft_add_test` line into `tests/CMakeLists.txt` at the baseline), then `powershell -File scripts\native\master\run_campaign.ps1 -BaselineExe <exe> -FinalExe <exe> -Runs 10 -Raw raw.jsonl` and `python scripts\native\master\summarize_campaign.py raw.jsonl`. The input hashes in the table are the same in both builds for every case.

**Results** (P50 of ten runs, baseline to final; all input hashes identical):

| case | outcome (baseline / final) | wall ms | process CPU s | peak working set MiB | threads peak |
|---|---|---|---|---|---|
| box | success / success | 60 -> 85 (+41 %) | 0.14 -> 0.19 | 8.7 -> 9.6 | 5 -> 5 |
| frustum turned | success / success | 137 -> 151 (+11 %) | 0.28 -> 0.30 | 9.5 -> 10.2 | 5 -> 5 |
| frustum, 12,288 triangles | success / success | 2,958 -> 2,237 (**-24 %**) | 5.01 -> 3.78 | 42.0 -> 42.7 | 5 -> 5 |
| spool | success / success | 408 -> 210 (**-49 %**) | 0.74 -> 0.40 | 10.4 -> 11.2 | 5 -> 5 |
| wavy plate (curved) | success / success | 3,609 -> 2,468 (**-32 %**) | 6.14 -> 6.53 | 36.3 -> 87.2 | 6 -> 8 |
| **knife-edge lens (curved, thin)** | success / success | **50,466 -> 67,419 (+34 %)** | 143.5 -> 187.9 (+31 %) | **348 -> 866** | 13 -> 13 |
| block with two holes | **refusal `no_feasible_plan/search_exhausted` / success** | 6,451 -> 5,818 | 11.2 -> 12.3 | 39 -> 44 | 5 -> 8 |
| cup, wall 1.5 mm | refusal `no_inlet` / refusal `no_inlet` | 8,033 -> 1,106 (**-86 %**) | 13.7 -> 3.95 | 36 -> 40 | 5 -> 8 |
| block, 1.5 s budget | (baseline has no deadline) / timeout `resource_limit/deadline` | 1,009 | 3.91 | 44 | 8 |

Variation: the coefficient of variation of the wall time is 1.4 to 17 % (box baseline 17 %, the others under 10 %); P95 over P50 is within 1.25 for all cases but the box. Kernel counts exist for the final build only (the baseline has no counting engine): 61 calls and 24 Booleans for the box, 165 and 70 for the plate, 4,250 and 253 for the three-piece block, 19,296 and 242 for the lens. Stage times (the clock at which each stage began) are in `summary.md`; the box's `inverting_masters` and `finalizing` start about 4 and 10 ms later in the final build, the 12k frustum's `inverting_masters` 1,281 against 389 ms.

**What the campaign found, stated plainly.**
1. **The gains the steps claimed are there**: the 12k plan -24 %, the spool -49 % (step 044's route), the curved plate -32 %, the refused cup -86 % (step 043), and the three-piece block that the baseline refuses is planned.
2. **A regression the earlier comparisons did not show: the knife-edge lens takes 34 % longer (50 s to 67 s) and 2.5 times the memory (348 to 866 MiB peak working set; 347 to 883 MiB private), 31 % more CPU.** The final build constructs four curved candidates and the baseline three (stage clock: four rounds of `building_working_halves` against three); the final's trace (`knife-edge-lens-final-trace.txt`) shows three of its four fail the single-closed-solid check before the fourth is accepted. **Not explained**: why the baseline needs one construction fewer, and where the extra 520 MiB is held (the thread peak is 13 in both). This is the "thin-column fixtures slower than the step-009 baseline" item of the open list, now measured under control, and it stays open.
3. **Small plans are slower**: the box +25 ms, the turned frustum +14 ms (the print criteria, the pour analysis and the schedule line, step 020's explanation).
4. **Memory is higher where sweeps run** (the plate 36 to 87 MiB, the three-piece 39 to 44), the price of an engine copy per sweep thread (step 011).

**Process tree, GPU.** Each case is one process: the only child processes seen were console hosts (up to 3), not planners; the CPU figure is the process's own (`TotalProcessorTime`), so the process-tree CPU equals it. **GPU/VRAM was measured with the operating system's counters** (`\GPU Process Memory(pid_*)\Dedicated Usage` and `\GPU Engine(pid_*)\Utilization Percentage`, 8,743 reads over 170 runs): **0 bytes of dedicated GPU memory and 0 % engine use in every run**, as expected of a process that creates no graphics context. Short runs get few reads (the polling is slower than a 60 ms plan).

**Not done.** The campaign runs the planner in one process, not the application with its worker (so the application's own memory, the transport and the viewer are outside it); ten runs per case, so a P95 is the largest sample; the exit code column of the raw data is empty (a PowerShell quirk with redirected output; success is read from the JSON line each run prints); the baseline's stage clock and counters are the program's own and the baseline has no kernel counts; no case with an unverified outcome occurs (none of the nine ends `unresolved_verification`; the earlier `kernel_stalled` of one fixture did not occur here); the duck and the large spheres of step 085 were not included.

## Phase 9, step 096 follow-up: the knife-edge lens regression, explained

**Method.** The lens case was traced on the baseline (`7593b5c`) and the final build (`CRAFT_MASTER_TRACE`, stage clock) with the process's private bytes and thread count sampled every 500 ms (`campaign-096/lens-*-trace.txt`, `lens-*-memory.txt`), and the final build was run again with the job's thread cap at 1, 2 and 4.

**Where the time goes** (one traced run each, seconds from the start of the plan):

| stage | baseline | final |
|---|---|---|
| axis scan and seam search up to the first construction | 4.2 | 1.4 |
| constructing the candidates (3 in the baseline, 4 in the final) | 12.0 | 12.5 |
| inverting the halves | 0.5 | 0.7 |
| release sweeps | 18.7 | 19.5 |
| **moving the halves and the product apart along the thin seam** | **not run** | **10.9** |
| fidelity measure | 4.3 | 4.1 |
| **reading the exported halves and masters back** | **not run** | **8.9** |
| publishing | 0.5 | 1.0 |
| total | 40.2 | 59.0 |

**The difference is two stages that the baseline does not have: 10.9 + 8.9 = 19.8 s of the 18.8 s.** Both were added on 1 December, after the baseline, to stop false successes on curved seams: *"a thin seam that still overlaps when moved is not certified"* (`497fa15`, six moves of 0.05 to 40 mm with three overlap Booleans each, on the main engine) and *"read the exported halves and masters back on curved seams"* (`e3fb953`, five overlap Booleans on the meshes as they will be exported, up to three at once). Everything else is equal or faster: the seam search is 2.8 s faster (the census and the axis scan of steps 035 and 042), and constructing the candidates takes 12.5 s against 12.0 although it builds a fourth.

**The fourth candidate** is real but cheap here: the final's axis list holds `(-0.0725, 0, -0.997)`, which the baseline's does not (and the baseline's `(-0.127, -0.165, -0.978)` is not in the final's); it fails the single-closed-solid check after about 4 s and the next candidate (`(-0.183, 0.168, 0.969)`) is accepted. The baseline's three candidates and the final's four are the product of different local refinements of the best four axes. The two builds do not search the same axes, and this was not looked into further.

**Where the memory goes.** The peak is in the read-back, at 56 s: 718 to 865 MiB of private bytes against 240 MiB when it starts; the sweeps (the baseline's peak, 295 MiB) are no higher than before (246 MiB). The read-back imports each pair of exported meshes (the lens's halves have tens of thousands of triangles because of the adaptive seam) and intersects them, three pairs at a time with an allowance of 150 MiB each, and each holds more than that. With the job's thread cap at 1, 2, 4 the final build's peak private bytes are **442, 615, 898 MiB** and its time 96.6, 71.9, 64.7 s: the memory is the number of read-back and sweep threads, about 150 to 230 MiB each, on a base of about 440.

**Conclusion.** The regression is the price of two verification stages added after the baseline, not a slowdown of the planner, and its memory is the read-back's parallelism. It is not a defect of the search or the construction. **Not changed**: the two stages decide whether a curved plan is delivered and are the film rule's and the read-back's tests; shortening them (running the six moves of the thin-seam check on the sweep threads, as the sweeps are, would take it from 10.9 s to about 4 s at the cost of memory; scaling the read-back's allowance by the pair's triangles, which would cut its peak and lengthen it) is a decision about time against memory that is left to the owner.

## Phase 7, step 070: the release sweeps, profiled

**What was added.** Each sweep now keeps an account of its own work (`SweepOutcome`): the prisms it built, the chunks of 256 they went in, the time of every chunk (minimum, median, maximum), the Booleans (a union for each chunk of more than one prism, one cut for each chunk, one union of the pieces), the solids imported (a prism each, and one private copy of the moving body for each thread), the threads, and the most private memory the process held when a chunk finished. It changes no verdict and is not written into the plan: it goes on the `verifying_release` line of the trace (`CRAFT_MASTER_TRACE`), and `scripts/native/master/sweep_profile.py` and `sweep_profile_summary.py` read it back. `tst_master_verification_semantics` checks that the account is consistent (512 prisms make 2 chunks and 2 cuts and 2 to 3 unions, imports equal prisms plus threads, a clear release does no work).

**The baseline, over the whole fixture run** (208 fixtures, one run, `sweep-profile-070/fixtures.trace` and `summary.txt`; 178 successes, none changed, so the measurement did not change the planner):

| | |
|---|---|
| sweeps | **1,093**; 333 of them build at least one prism; 760 have nothing to sweep and take 0.3 s in all |
| prisms / chunks / unions / cuts / imports | 329,036 / 1,530 / 1,675 / 1,530 / 330,249 |
| time of all sweeps | **320 s**, all of it in the 333 sweeps with prisms |
| prisms per sweep | P50 60, P95 3,520, max 5,480 |
| sweep time | P50 65 ms, P95 2.5 s, max 83.6 s |
| chunk time (median of a sweep) | P50 62 ms, P95 838 ms, max 1.7 s; the slowest chunk of one sweep took 53 s |
| process private memory when a chunk finished | P50 139 MiB, P95 383, max 530 |
| by size | 1 to 256 prisms: 177 sweeps, 4 s; 257 to 1,024: 29 sweeps, 9 s; 1,025 to 4,096: 117 sweeps, 161 s; over 4,096: **10 sweeps, 146 s** |
| ended | clear 892, film written off 198, refused for a swept overlap 3 |
| left out as below the kernel's resolution | 241 sweeps, 44,607 faces; the most they could hide 0.185 mm^3 |
| failure causes | no kernel stall in this run (the intermittent one of `knife-edge lens, wavy underside #1` did not occur); no sweep over the prism budget |

**Where the time is.** Ten sweeps of more than 4,096 prisms take 146 s of the 320 s, and the 117 of 1,025 to 4,096 prisms take 161 s: **96 % of the release checking is in 127 sweeps** (the curved plans of thin lenses and the like). The knife-edge lens, traced alone, shows the shape: six sweeps of 2,258 to 4,148 prisms (9 to 17 chunks, 8 threads) take 1.3 to 3.9 s each and 12.6 s in all; every chunk is one union of up to 256 prisms and one cut, 0.1 to 1.7 s. A chunk costs about 4 ms per prism at the median.

**The thin-rim disagreement** (the fixture `thin-rim / knife-edge lens #5`, where the sweep and the independent check disagreed) was reproduced and explained under step 075 and is not repeated here.

**Limits.** Memory is the process's private bytes sampled when a chunk finishes, not a peak taken inside the kernel: the largest figure seen (530 MiB) is a lower bound on the true peak. One run of the suite, so no variance. The unions and cuts are counted by the sweep's own bookkeeping, not by the kernel; they agree with the counting engine's table in the plans traced (lens: 10 + 16 + 18 + 12 + 16 + 10 = 82 unions here).

## Phase 7, step 072: the continuous narrow phase, with the start of the motion

**What was missing.** The translation predicate (`TranslationClearance`, test code, steps 069 and 071) decides whether obstacle material lies ahead of moving material on any line along the motion, and assumes the bodies do not overlap at the start. The step asks that initial overlap, touching, coplanar faces, grazing trajectories, containment and edge and vertex events be handled, and that a surface-only crossing test is not enough.

**What was added** (`tests/InitialOverlap.*`, test code, sharing nothing with the planner): `bodiesOverlapAtStart(a, b)` says Clear, Overlap or Unresolved from three findings, any one of which is an overlap: (1) a **proper crossing**: a triangle of each with corners strictly on both sides of the plane of the other and a shared segment longer than the tolerance (touching along an edge, a face or a corner has none); (2) a **corner of one strictly inside the other** (containment with nothing crossing, found by ray parity along fixed directions that must agree; three disagreements give Unresolved, which a caller treats as an overlap); (3) a **probe point** a little inside a face of one (1e-4 mm, and itself inside its own body) lying strictly inside the other: bodies that coincide or share a wall, where nothing crosses and no corner is strictly inside. "Strictly" is more than the tolerance (1e-6 mm) from the surface.

**Held to** (`tst_master_initial_overlap`, 9 tests):
- **Touching is not overlap**: apart; a shared face; a face against part of a face; edge against edge; corner against corner; a body standing on a face; an edge against a face.
- **Interpenetration is**: a corner by 0.1 mm; half way; a slab 0.01 mm thick; a small cube inside a large one (nothing crosses); identical bodies; nested bodies sharing three walls, one wall, and a half; a pin in a hole with 0.01 mm of interference, and **not** with 0.01 mm of clearance or with none.
- **A sheet 1e-5 mm thick lying on a face is touching** (the probe is not allowed to escape its own body: an earlier version called it an overlap).
- **Against the exact answer**: 1,500 random axis-aligned box pairs on a half-millimetre grid (198 overlapping, 254 touching, 1,048 apart): every one agrees with the exact overlap, in both argument orders.
- **Against an independent oracle**: 120 random rotated boxes, cylinders and frustums against the geometry kernel's intersection volume: all 67 with more than 1e-3 mm^3 are found and all 51 with none are clear (2 in between, not judged).
- **The two predicates together as the release of one translation** (12 cases): a pin in a through hole leaves along its axis; the same with interference is blocked at the start; a peg out of an open blind hole is released and into the floor is blocked; a body sealed in a cavity is blocked (contained, nothing crosses, the wall is ahead); a wall, an edge and a shared face alongside the body are grazing contact and are released; a body standing on another is released upward; a body on top of it, face to face, is blocked by the face ahead (touching, not overlapping); a body above and to one side is blocked where it is over part of it.

**What it cannot do (the blind spot).** An overlap thinner than the probe that has no proper crossing and no corner strictly inside (a skin laid over a face of a coincident body) can only be seen if a probe point lies inside both, so a skin thinner than 1e-4 mm on a shared face may be called touching. That is below the kernel's resolution and below the film rule's limit (0.2 mm for adaptive seams, twice the tolerance elsewhere), but this predicate has no film rule: it says whether interiors share a point, not how thick the shared part is. It is, like the translation predicate, **not promoted**: it cannot say how thick an overlap is, so it cannot apply the owner's film rule, and the production release check is unchanged.

## Phase 7, step 074: feature-complete release checks

**What is checked, and on what.** The planner's six release sweeps are run on the *final solids*: the working halves after the sprue, the vents and the keys have been cut and set (`wa`, `wb`), the masters after their inlet posts, and the product. The six are: half A out of Master A, half B out of Master B, half A off half B and the product, half B off half A and the product, the product up out of half B and down out of half A. So the keys, the sprue, the vents, the mating wall and the source geometry are all inside the solids that move or that obstruct; nothing is checked on a stand-in.

**Feature-induced-lock fixtures** (`tst_master_feature_locks`): the six checks are rebuilt from a real plan's output (a flat plan of a body) with the production sweep in the planner's own arguments, and found clear; then each feature is altered on the final solids in both bodies it joins, so that the halves still fit at rest, and the check that carries it must say Blocked, while a control without the lock must say Verified:
- **a key with a head** (a neck and a wider cap, socket cut as the key is): half A off half B is **Blocked**; the same key tapered toward its tip, as the planner makes them, is **Verified**;
- **a flange on half B's side wall locked under a skirt of half A's mating wall**: half B off half A is **Blocked**; the flange without the skirt is **Verified**;
- **a barbed inlet post of Master A** (the half cut for it): half A out of Master A is **Blocked**; the same post without a barb is **Verified**.
The unmodified plan's four half and product sweeps are Verified. The test finds a place in the wall of half B with neither a key nor a socket of the planner's own (the planner puts both in the corners).

**Reuse between motions: measured, and not done.** The six sweeps differ in the moving body and the obstacles, so what could be shared is the finding of the opposing faces (the footprint grid and the reach tables). It is timed now (`SweepOutcome::collectMs`, on the trace line): over the knife-edge lens, the plate and the three-piece block it is **0.1 s of 15 s of sweeps (0.4 %), the slowest 11 ms**. The rest is the prisms and cuts of the kernel (step 070: 96 % of release time is in 127 sweeps of more than 1,024 prisms). Reusing it across motions would save at most that 0.4 %, so no structure is shared.

**Redundant checks: none removed.** The step allows removing a check only where logical equivalence is proven. The product's two sweeps against half B and half A are not implied by the two halves' sweeps (a body can be free of the other half and still held by the impression), and no pair of the six was proven equivalent; all six stay.

**Not done.** The fixtures alter the final solids by hand and run the production sweeps on them; they do not make the planner itself build a locked key (it refuses to: the key's draft is clamped at 0 to 15 degrees). The vents are not given a fixture of their own: their channel is cut in half A as the sprue's is and is carried by the same two sweeps of half A. A curved seam's keys were not altered.

## Phase 7, step 078: verification resources under a hanging kernel

**What was open.** The sweeps already had a time limit for a looping kernel call (60 s, the threads given up and the release reported not certified), caps on threads and on memory, cancellation and a deadline, and they run the six checks in order and stop at the first that fails. The read-back of the exported meshes (curved plans, about 9 s and the peak memory of a lens plan) stopped at the first refusal, capped its threads and caught kernel faults per pair, but had **no timeout**: a looping call would hang the plan, because the caller's own thread also took pairs and the threads were joined.

**What was changed.** `readBackOverlapVolumes` now has the sweep's design (`MasterReadBack.cpp`): the pairs run on threads that own what they read (copies of the meshes, a reduced copy of the hooks: cancel token, deadline, memory limit, thread cap; not the caller's stage callback) and each on its own engine copy; the caller only waits, polling the cancel and the deadline, and when a pair has been in the kernel for `sweepTimeoutMs` the threads are given up and the plan ends as `unresolved_verification/kernel_stalled` ("the geometry kernel did not finish reading the exported meshes back within 60 s ... the pieces as exported are not certified"), never a pass. No thread keeps a pointer into the caller's meshes, so the caller may free them at once.

**Stress tests** (`tst_master_resource_stress`, with a stand-in engine that blocks every Boolean until released, `StallingMeshEngine`):
- a hung sweep is given up within its timeout (0.4 s set, under 3 s measured), is Unverified with `kernelStalled`, and when the call is released every thread it had in the kernel finishes and the process is back at the threads it began with;
- a hung read-back is given up within its timeout, the meshes it read are freed by the test while the threads are still in the kernel, and the threads finish and are gone after the release;
- a cancel and a deadline in the past end a sweep and a read-back with `cancelled` and `deadline`;
- a memory limit far under what the process holds narrows the sweep to one thread and changes neither its verdict nor its overlap;
- a refusal in the read-back ends the pairs behind it (the pair that overlaps by 500 mm^3 refuses; the two after it are not started);
- twelve rounds mixing cancelled, hung and normal sweeps (a 0.2 s timeout) leave the process with its threads.

**Checks.** 98 programs pass (the fixtures included), the 208 fixtures give 178 successes with none failing or changed.

**Early exit on a witnessed collision, inside one sweep: not done, with the reason.** A chunk whose cut already exceeds the blocked volume could stop the chunks behind it, but the verdict of a sweep is not the volume: an overlap of any volume is first judged against the owner's film rule (a film no thicker than the kernel's resolution is contact), and 198 of 1,093 sweeps of the fixture run are exactly large-volume films. A volume taken from a part of the overlap cannot be shown to give the same verdict as the whole; stopping on it would change the film rule's outcome. The ordered stops that are proven equivalent are in: the planner stops at the first failing check of the six, and the read-back at its first refusal.

**Overlap meshes.** A sweep keeps the cut of each chunk until the union; the pieces are solids, not meshes, and only the non-empty ones are kept at the union. Releasing a piece as soon as it is known empty was not measured as worth anything: the process memory the sweeps reach (a median of 139 MiB, at most 530) is dominated by the threads' engine copies and prisms, not by the pieces.

**Limits.** The stand-in blocks `intersect`, the call in which the looping was seen; a loop in another call (an import) is not simulated. The ceiling on a real hung kernel call is still the operating system's (the worker's job object, step 087): a thread given up on keeps running until the process ends.

## Phase 7, step 080: one release-validation contract, and the faster verifier not enabled

**Decision recorded.** The step says to promote a faster verifier only after steps 069 to 079 pass, and otherwise to leave it out, remove the failed production experiments, keep the safe path and record the performance gate as unmet. The faster verifiers (`TranslationClearance`, `InitialOverlap`) cannot apply the owner's film rule: they say how far material travels before a line clears and whether interiors share a point, not how thick an overlap is, and replacing the sweep with the column measurement would have changed the verdict of 15 of 1,076 sweeps (fourth round). They were **not enabled**. The performance gate of 069 to 080 is **unmet**: the release sweeps still take 320 s of a 208-fixture run (1,093 sweeps, 96 % of it in 127 of them; step 070), and the lens plan 19.8 s more than the baseline for its two added stages (096 follow-up).

**What is in production for the release of a plan, and nothing else:**
1. the six **sweeps** of a two-part plan (half A out of Master A, half B out of Master B, half A off half B and the product, half B off half A and the product, the product up out of half B and down out of half A) and the two of a three-piece plan, all by `verifySweep` with the film rule, called only from the construction;
2. the **moved-apart check** of a thin seam (the halves and the product moved by 0.05 to 40 mm and their overlap measured);
3. the **read-back** of the exported meshes (five overlaps at rest, with a stall timeout since step 078).
The sweep's own stops (the prism budget, the time limit of a looping kernel call, the cancel, the deadline and the memory cap) are part of the same contract.

**What was removed or checked.** The failed production experiments of the fourth round were removed when they failed (the exact-reach filter that stalled one fixture, the "sweep only where the check finds something" ordering; the test code that remains is under `tests/`, not in production). No replaced full-sweep path, redundant helper or control remains: a scan of the master and geometry headers for functions with no production caller (step 089) finds only the documented kept ones; every profile control has a reader (step 020). There is no ambiguity resolver to keep: the production sweep is itself the exact resolution (a prism cut by the kernel), and a second, bounded one would be a second contract.

**The guard** (`tst_master_single_release_contract`, reads the sources of `core`, `app`, `engines`, `io` and `viewport`): (a) none of them mentions `TranslationClearance`, `InitialOverlap`, `StallingMeshEngine` or `MasterIndependentCheck`; (b) `verifySweep(` is called in the sweep's own files and in `MasterConstruction.cpp` and nowhere else, and exactly eight times there (six + two); (c) a thread is detached in exactly two files, `MasterSweep.cpp` and `MasterReadBack.cpp`, the two places that give up on a hung kernel call, each with its test (`tst_master_resource_stress`, step 078: the threads finish after the call is released and none is left). A second verifier, a ninth sweep or a new detached thread now fails a test.

**No detached-worker regression.** The only detached threads are those two, they own what they read, and the stress tests show them gone after release; the geometry worker's own tests (kill, cancel, no orphan, hard memory ceiling) pass unchanged in the full suite.

**What is left of Phase 7:** 073 (a bounded exact ambiguity resolver: it needs a verifier worth resolving for, and none was proven), 075 (the numerical-contact policy: a fused hook case still open), 076 and 077 (the release and assembly motions on the exported meshes, and the inverse registration: these add a sweep pass over the exported meshes and could refuse plans that pass now). They need decisions about the film rule and about what the exported meshes may newly refuse.

## Phase 9, step 096 follow-up 2: why the lens plan builds a fourth candidate (bisected)

The first follow-up left one question open: the baseline built three curved candidates for the knife-edge lens and the final four, because the two builds do not search the same axes. The curved axes the plan tries were listed (the trace of the first seconds of the plan) at the baseline and at seven commits between it and the head, building each in turn:

| commit | the sixth curved axis tried |
|---|---|
| `7593b5c` baseline, `5fcea04` (035), `148c4fa` (042 census), `06ab2c3` (036, 037) | `(-0.1266, -0.1651, -0.9781)` |
| **`d0867ed` (038)**, `45427be` (040), `b609919` (049), the head | **`(-0.0725, 0, -0.9974)`** |

**It changed in step 038**, which found and fixed two defects of how the candidate axes are made: exact face normals were dropped as duplicates of inexact principal axes (a solid turned 20.7 degrees lost two of its three feasible flat seams), and a face's direction was the mean of everything in its 2-degree cell, polluted by curved surface leaving it tangentially (now seeded by the largest triangles and aligned to 1e-4 rad). A lens is round in plan, so its principal axes are arbitrary and the baseline's `(-0.1266, ...)` was one of them; after the fix the axis near the pole is the exact face direction `(-0.0725, 0, -0.9974)`. Both are legitimate candidates. The baseline's happened to be accepted at the third construction and the new one fails the single-closed-solid check (two bodies) at the second, and the fourth is accepted: this is which axis the kernel builds cleanly, not a worse search. The step 038 fix was made for correctness (the fixture `knife-edge lens, flat underside #1` was lost by the reordering alone and kept by the rewrite).

**So the 18.8 s is fully accounted for**: 19.8 s are the two verification stages added on 1 December (the thin-seam moved-apart check, 10.9 s, and the read-back, 8.9 s), a fourth construction attempt of about 4 s is paid for by a seam search 2.8 s faster, and the memory is the read-back's and the sweeps' threads (about 150 to 230 MiB each). Nothing in the lens plan is unexplained now.

**What a saving would cost (estimates from the stage clock, not measurements):** running the six moves of the thin-seam check on up to three threads means each thread imports the halves and the product again and builds the two "rest of" unions (about 2 to 3 s each by the counting table of the three-piece block), so about 10.9 s becomes about 6 s at 250 MiB more; scaling the read-back's allowance by the pair's triangles would cut its 860 MiB peak toward the 440 MiB of one thread and add about 6 s. Neither was built. Both trade the verification's time against its memory, on the stages that certify a curved plan.

## Phase 6, step 061, second attempt: the pairwise check after the keys: it works and costs 24 to 40 % of a plan

**Why again.** Step 067 showed that the stall of `knife-edge lens, wavy underside #1`, which step 061 had blamed on its pairwise check, also happens at commits without it (the commit before 061 stalled in a back-to-back run, the head did not). So the pairwise check was retried, this time **after** the keys are cut, where the halves are already evaluated (the planner tests them for emptiness and validity there), and not before, where asking for a volume forces the lazy Boolean tree early.

**What it checks** (kept as `logs/mm-v3/061-pairwise-after-keys.patch`, not applied): the two working halves share no volume, and neither holds any of the product (three intersections of whole halves), beside the volume bound of the first attempt; an adaptive seam is allowed the film it declares over the product's area (twice the thin-column tolerance times the area).

**Measured** (same machine, one binary with the check switched by an environment variable, three alternating runs each, medians):

| case | without | with | cost |
|---|---|---|---|
| frustum, 12k triangles | 2.26 s, 3.9 s CPU | 3.16 s, 5.7 s CPU | **+0.9 s (+40 %)** |
| wavy plate (curved) | 2.43 s, 6.1 s CPU | 2.97 s, 7.2 s CPU | **+0.6 s (+24 %)** |
| knife-edge lens (curved, thin) | 62.8 s, 180 s CPU | 83.3 s, 212 s CPU | **+20.5 s (+33 %)** |

Memory is unchanged (the peak private bytes agree to 4 %), every run succeeded with and without the check, and **none stalled in 18 runs**: the stall is not the check's. The check never refused a plan here: it costs a third of a plan's time to confirm what the sweeps, the fidelity measure and the read-back confirm later anyway, and what it would save on a bad candidate (the inversion, 0.5 s, and part of the sweeps) is small against what it costs on every good one.

**Decision left to the owner.** 061 stays FAIL on its own terms (the gate names the pairwise tests before inversion). Accepting +24 to +40 % of plan time for them, or accepting the volume bound as the gate, or a tier (the pairwise check only where the halves are small, the bound elsewhere) is a choice of time against an earlier refusal; the code to enable it is the patch above.

## Owner decisions of 8 December 2026 (steps 061, 053, 076-077, 021)

**Overridden later the same day (and the next): the owner then asked for steps 053, 073, 075, 076 and 077 to be fixed. The decisions below on those five steps (marked FAIL / not built / unmet) no longer stand; the sections after the 075 section say what was built, measured and left limited.**

Asked what to do with the items that waited on the owner, the answers were:
- **Step 061: accept the volume bound as the gate.** The cavity volume bound before inversion (the envelope beyond the halves is at least the product less the keys) is the check; the pairwise Booleans (+24 to +40 % of plan time, never refused a plan, patch kept) are not applied. 061 is **PASS** with the stated limits: it does not test that the halves are disjoint or that none holds product smaller than the keys' volume; the sweeps, the fidelity measure and the read-back still catch those, after inversion.
- **Steps 076 and 077: leave FAIL.** The release and assembly motions on the exported meshes are not built: the sweeps run on the final solids and the read-back checks the exported meshes at rest; a new refusal risk and about 20 s per curved plan are not taken without a failing case.
- **Step 053: accept the fallback.** The ordered, non-opposing directions requirement stays marked unmet in the diagnostic and in the ledger; no further work.
- **Direct Mold's validator: a winding warning.** `validateAndPreparePartSolid` now counts edges shared by two faces that run along them in the same direction and warns `part_solid_inconsistent_winding` (closed solid layer) when there are any; it still accepts the mesh, repairs nothing and refuses nothing more than before (it is a port of the reference implementation), so no verdict of the direct tool changes. A consistently wound solid, inside out included, gets no warning. `tst_validity_layers` pins it: one flipped face warns; the inside-out solid and the closed cylinder do not. The mold, wire, reference-equivalence, segmentation and application smoke tests pass.
- **Steps 075 and 073: leave FAIL** (second round of questions, same day). The film rule and today's verdicts stay as they are; a check on the local thickness of an overlap would have refused 14 of 1,073 verified sweeps of the fixture run, so it is not built, not even as a warning. The fused hook (a hook fused to a film in one body, averaged away by the mean) stays a documented limit of the owner's film rule; 073 has no verifier to resolve for.
- **Steps 029 and 030: leave BLOCKED.** Holes and self-crossing meshes keep being refused with an actionable message; no hole closing, no mesh-arrangement library.
- **Lens savings: not asked for** (the question offered them; the answer chose only the warning), so neither is built.

## Phase 7, step 075 reopened and closed: the fused hook

**Why it was open.** The film rule (the owner's) calls an overlap contact when its mean thickness 2V/A is within the film limit and no edge-connected body of it is thicker on average (a real lump apart from the film is caught). A hook **fused to** a film, one body, is averaged away by the film it stands on: a 0.3 mm hook on a 100 mm sheet has a mean thickness of 0.001 mm. The step asks that the global estimate be validated against the local penetration thickness, that numeric epsilon be told from manufacturing clearance, and that a sub-resolution sliver and a real thin hook be controls.

**What was added** (`isContactFilm`, `MasterSweep.cpp`): after the two tests above, the thickness is measured where it is. From the centre of each triangle of the overlap's surface (every triangle up to 40,000, an even stride beyond) rays are cast into the body (along the inward normal, along the motion axis, and six leaning 40 degrees from the normal); the **shortest hit** is the thickness there (so the rim of a film reads the film's thickness, not the sheet's length). The area of the surface where that thickness exceeds the limit is a lump; a lump of more than `limit^2` (the footprint of a hook as thick as the limit is thicker than it is wide at least) makes the overlap not a film, as before: Blocked or Unverified by its volume.

**Numeric epsilon.** Two surfaces that coincide to a few micrometres (a model far from the origin or rotated: float32 rounding of 3e-6 mm at 30 mm) make a sheet thinner than the coordinates' noise, whose inward rays leave through its cracks and strike the far side of the part. Such a measure claims more volume (a face of area a and thickness t stands for a t / 2) than the overlap holds. **A measure that claims more than four times the body's volume is not believed** (a lump that is really there claims about three times its own) and the body is judged by its mean as before: it is numeric epsilon, not a hook. The first version of this check, without that test, refused six plans of the existing suite (a tilted flared cup, a rotated wavy plate, rotated mushrooms, a far-from-origin model) on films 1e-8 mm thick; with it they plan as before.

**Controls** (`tst_master_twopart`, `contact_aHookFusedToAFilmIsNotContactAndALoneFilmOrSliverIs`): a sheet 1e-5 mm thick (sub-resolution) is contact; a film and two films meeting in a corner are contact; a real thin hook 0.3 mm alone is not; **the same hook standing on the film (one body) is not**; a 50 um bump fused to the film is not (ten times the limit) and a 4 um bump is (within it); on an adaptive seam's declared film (0.2 mm) a 0.15 mm sheet is contact and a 0.5 mm hook fused to it is not. The independent thin-rim disagreement (lens #5) was resolved earlier (addendum 4).

**Checks.** 99 programs pass; the 208 fixtures give the same 178 successes with none changed or failing: the new rule refuses nothing that the planner builds today, and the earlier column measurement's 14 would-be refusals (a different, stricter measure) are not made by this one.

**Limits.** The thickness is an estimate sampled on the surface (rays can leave a thin body through a crack and read too much; the volume test above catches that, and a hook fused to a noise-thin film in the same body is then judged by the mean, so it can still pass); a hook thinner than the limit of the declared film (0.2 mm on an adaptive seam) is within the owner's declared tolerance by definition.

## Phase 5, step 053 built: two halves that leave in two directions, made exactly

**The method** (`core/master/MasterOrderedExact.cpp`, `makeOrderedHalves`; header has the full text). In the frame where half A leaves along +z and half B along `dB`: the shadow of the product (its own faces extruded down, no voxels) is B's start, less the product. Half B is cast in a master poured from the side it leaves by, so B is then **closed**: it takes every line from a point of B along +dB to the envelope and every line from those down to the floor (A leaves along +z and nothing of A may lie under B), repeatedly, until nothing is added. Where a line along +dB meets the product, B cannot leave along dB and the pair is refused with a reason. A is the envelope less the product and B. No margins, no alteration of the product, two connected halves, no third component. The step-052 attempts failed because the cut was a staircase or a lifted staircase; the cut here is the product's own faces and walls parallel to the directions (zero draft, sliding contact, which the film rule already treats as contact).

**Integration into the single planner.** Not a parallel engine: `buildThreePieceUnguarded` has an `ordered` branch (pieces from `makeOrderedHalves`, the same inlet, vents, masters, release checks, exported-mesh checks and read-back), `seam.kind` is `"ordered"`, `masters.size() == halves.size() == 2`. The contract accepts the kind (an ordered half has no registration keys: pieces that leave in two directions locate by their sliding faces, as a three-piece mold's do); `partitionOf` already says such a plan is not order independent (half A first) and `tst_master_partition` pins it. `planTwoPartMasters` tries the ordered pairs after opposing halves fail and **before a side core** (two pieces are fewer than three): the product's own flat-face directions, then the census pair; up to 16 pairs, 40 s, each pair a build in full held to the same checks. `MasterIndependentCheck.h`, which shares no code with the planner, has a branch for ordered plans (each half along its own release direction, A first).

**Controls** (independently verified, not coverage estimates). `tst_master_ordered_exact` (the construction alone, four labelled examples): a block with blind holes opening on +z and +y, the same with +z and +x, a box, a cylinder: the two halves and the product add up to the envelope to 1e-6, no two overlap, each is one closed manifold body, the sweeps of A (along +z) and of B (along dB) find 0.00000 mm^3. `tst_master_ordered_plan` (through the planner): both blocks get `seam.kind == "ordered"`, two masters, two halves, release directions square to each other, `validateMasterPlan` clean, every release check Verified including five on the exported meshes, and the independent check passes; the same block turned 90 degrees is made too; a block with holes on three faces is refused or made some other way, never as an ordered plan. `tst_master_generalization`: the two "in axis" pair cases moved from three pieces to two ("2 pieces, ordered"), the turned ones stay three pieces; the table of unsupported motion classes now lists this one as supported. `tst_master_twopart`, `tst_master_partition`, `tst_master_printability`, `tst_master_repetition` and `tst_master_generalization` were given a block with holes opening on +x, -x and +z (`SideCoreFixtures.h`) as their three-piece example: it needs three directions, which no pair of directions can free, and a block with holes on two faces now gets two halves, turned or not.

**Defects found by building it, and fixed.** (1) B must be closed along dB and down, not only built from pockets: the first version gave halves that could not be cast (a pocket meeting the product). (2) A union of what the closure adds, not a union of everything, leaves B untouched where it is already closed (a re-union left edges shared by four faces). (3) Faces within 1e-4 of parallel to the sweep made sheets thinner than the kernel can hold and a layer of nothing on the cut; they are left out of the sweep. (4) The kernel leaves a half with a non-manifold edge at some sweep reaches (a margin of 3 mm and 10 mm in the x-hole example, clean at the others): a half that is not one clean closed solid is made again with another reach, and infeasibility is believed from the first attempt only (a later reach once reported a false 24 mm^3 hit). (5) The sweep of half B in an oblique frame took 53 s for 1,966 faces where 400 take 0.4 s; a pair whose half B has more than 1,200 faces is given up, and the closure is capped at three rounds. (6) The product out of half A is half A off the product seen from the other body, already certified; sweeping it again as a second prism set differed by a 4 mm^3 film on the tilted facets of a cylinder and refused a correct plan, so an ordered plan does not repeat it.

**Cost, measured.** An ordered pair that works costs about 1 s (0.3 s for a cylinder, 9 ms for a box). The stage runs only after opposing halves fail: on a product that then needs a side core the added time is 3.7 s (a block turned 37 degrees, 15.0 s to 18.7 s); on a product the planner refuses (three faces of holes) it is +14 s (10 s to 25 s). `tst_master_generalization` took 80 s before the exported-mesh checks, 228 s with them and 327-372 s with the ordered stage, so its ctest timeout is now 1,200 s (it was the 300 s default, which it exceeded).

**Limits.** Turned products are made (see the section after this one); turned and moved off the origin are made too (the section after the tilted one). An ordered half has no registration keys. Faces within 1e-4 of parallel to a sweep are left out of it (not a product alteration: they are within 1e-4 of the line the sweep follows). Three or more directions in the halves are not attempted (side cores remain the route, and a core may now leave along its own direction: the section after the three-direction one).

## Phase 5, step 053, the tilted product

**What was left.** A block with holes on two faces turned 37 degrees got a side core (49 s) and not two halves. Three causes, each found by running the planner on the case and then the construction alone in the planner's own frame.

1. **The pairs were tried in the wrong order.** The planner paired the first face-normal axis with every other direction (the sampled census directions, oblique, included) before it tried the second and third as half A's direction, only one sense of half A's direction, and ran out of its 16 attempts. A turned block's three face normals are the only pairs that can work. The pairs are now ordered by the larger place of the two directions in the list (the product's own flat-face directions first), in both senses of both, so the 24 pairs of the first three directions are tried first (0.2 to 0.4 s each when infeasible); the cap is 32 attempts and 40 s.
2. **Rounding left specks and sheets.** The mesh arrives in single precision and is rotated: the walls of a hole drilled along an axis are parallel to it only to 1e-6 rad (2.4e-6 measured on the facets, 2.6e-7 after the existing plane snap). The shadow of the product and the product's wall then leave bodies of 1e-6 to 1e-9 mm^3 along the walls (15 of them on the first example), and the sweep of one of them along the second direction is a slab through the product (hits of 25,901, 319 and 74 mm^3 at the three snap stages). Fixes: `snapEdgesAlongAxes` puts the vertices joined by edges within 1e-5 rad of an axis on a common line (none moved more than 5e-5 mm, as the plane snap), applied to ordered builds only; and bodies of half B under 1e-3 mm^3 plus 1e-5 of the mold (the planner's own measure of a speck) are dropped before anything is swept and after each step that adds mold. A first try with `simplify` removed nothing.
3. **A sweep costs by its faces, and half of them sweep nothing.** The swept solid is the solid plus the prisms of its *leading* faces only (a line along the shift that leaves the solid leaves it through one), so the sweep builds those only. Half B's complexity bound is now 800 leading faces (it was 1,200 faces of any kind, which refused a turned block whose rounding had fragmented half B to 1,284).
4. **The read-back refused a correct plan.** Two pieces that meet along a face tilted to the axes, written in single precision in the model's frame, overlap by a sheet over the whole face: 11 microns thick, 0.74 mm^3, against the check's 0.05 mm^3. The pair check now accepts an overlap whose mean thickness (2V/A) is at most 0.02 mm (a fifth of a print layer) as the two pieces in contact; the check of a piece against the product is still by volume.

**Evidence.** Through the planner, each turn gives `seam.kind` "ordered", two masters, `validateMasterPlan` clean and the independent check passing: a block with holes on two faces turned 37 degrees about z, about x and about y, about the skew axis (0.3, -0.5, 0.8), 71 degrees about (1, 2, 3), 90 and 120 degrees (3 to 10 s each; the 37-degree skew turn took 49 s as a three-piece mold); and the twopart block (holes at mid-height on adjacent faces) turned 37, 71 and 113 degrees (`tst_master_ordered_plan`, `tst_master_twopart`). `tst_master_ordered_exact` holds the frame-level controls (the construction alone on the turned float mesh: made with both snaps and the speck removal, refused without them). 104 programs pass (`tst_master_fixtures` timed out in the full run because the machine slept; alone it passes), the 208 fixtures give the same 178 successes, none changed, sum of plan times 2,158 s (2,067 s before).

**Cost.** The ordered stage on a product that still needs a side core (the block with holes on +x, -x and +z): 10.8 s without it, 24.3 s with it (+13.5 s; the same size as for a refused product); **superseded by the section after the moved one: the census gate brings it to +0.4 s**. `tst_master_generalization` takes 340 to 360 s (ctest timeout 1,200 s).

**What is still not made.**
- The outcome depends on the rounding of the particular mesh (with the axes off by 1e-7 the construction alone failed on a block that it made with exact axes): the engine's checks refuse what is not clean, so the cost of a bad draw is the side core. (The grid of the next section removed the failures found at distance.)

## Phase 5, step 053, the turned product that is also moved

**What was left.** A block with holes on two faces, turned and 30 to 130 mm from the origin, got a side core. The construction on the same mesh at the origin was made, so the work was to find what the distance changes. The planner's meshes were dumped at the construction (a temporary, opt-in write of the product as the build sees it) and replayed on the planner's own engine, the precise twin, with a trace of half B's validity after each stage.

**Findings.**
1. The product's coordinates are single precision, so their noise grows with the distance from the origin (a spacing of 1.5e-5 mm at 130 mm). Coordinates a fraction of a micron apart are one coordinate seen through single precision, and **the precise twin keeps them apart** (the default engine merges them within its tolerance, which is why the construction alone, on the default engine, looked clean): the Booleans leave bodies and edges a tenth of a micron long, and the export's welding then makes them edges shared by four faces. B0 (the shadow minus the product) was clean in every failing case; the bad edges appeared in what the closure adds (2 to 10 of them), and two of the four dumped pairs had them in half A too.
2. **The fix is to round the product to a grid of a micron** in the ordered build, after the snaps and the centering (a move of 5e-7 mm at most, under the Boolean tolerance of 8.5e-7): on the four dumped meshes, half A one body and half B one manifold body with no bad edge, at a 1 micron grid and at 10 microns, where all four had them without (twin engine).
3. Three things that go with it: the product is **built around its own center** (the frame's origin at the middle of its box; the center is added back when the pieces return to the model's frame and is in the master's `printFromModel`, so the masters and the exported-release check need no other change), which a move of 30 mm needed; the **snap gap grows with the farthest coordinate** (7e-7 of it, 91 microns at 130 mm, never under the 5e-5 of before), since a vertex group that has to move farther than the gap is left as it is; and **a master that comes out as one real body and specks** (9e-8 mm^3, a sliver gap between two columns of the headspace on the top face of a piece that came from a general rotation, floating in the freeboard) is kept as its real body (exactly one body of 1e-3 mm^3 or more; several real bodies are still refused).
4. The retry's test of a clean half now leaves out specks as the planner does (a half is clean when, without bodies under 1e-3 mm^3 plus 1e-5 of the mold, it is one closed manifold body); it required half A to be one body, so a speck in A made every construction run its three retries for nothing.
5. Tried and removed because they did nothing or made it worse: moving the whole scene by a fraction of a millimetre on each retry (B0 went from 0 to 56 and 122 bad edges: an inexact translation destroys the equalities the snaps made); clipping the sweeps with a larger box and cutting at the envelope once (alone it cleaned the default engine's result and not the twin's); one Boolean for the closure instead of a difference and a union (identical results).

**Evidence.** `tst_master_ordered_plan`, `aTurnedBlockMovedOffTheOriginIsMadeToo`: a block with holes on two faces turned 40 degrees and moved (30, -20, 10) and (80, -100, 60), turned 120 degrees and moved (110, 90, -115), and unturned and moved (120, -90, 100): each `seam.kind` "ordered", two masters, `validateMasterPlan` clean, independent check passing (13 s for the four). `tst_master_generalization`: the two turned-and-moved pair cases (turned by 10 to 170 degrees, moved by up to 120 mm) are two halves again, 20 cases as labelled. 104 programs pass (5,197 s), the 208 fixtures give 178 successes, none changed, sum of plan times 2,058 s (2,067 s before; compared with `compare_fixtures.py`).

**Limits.** The two-direction halves of a product are not made when half B has more than 800 leading faces; the outcome of a turned product still depends partly on how its coordinates round (a mesh at a different place or turn can be one that the grid does not clean).

## Phase 5, step 053, the block that needs three directions, turned

**What was left.** A block with holes opening on +x, -x and +z needs three directions (opposing halves along x and a side core along z); turned 37 degrees it was recorded as getting no plan, with ordered halves on or off (22 s).

**Finding 1: the "no plan" was already gone.** Planned again with ordered halves off, the turned block gave a three-piece mold in 3.9 s, and with the default settings seven placements all gave a three-piece mold with 3 masters, `validateMasterPlan` clean and the independent check passing: 37 degrees about the skew axis (0.3, -0.5, 0.8) and about z, 71 degrees about (1, 2, 3), 113 degrees, 37 degrees moved (80, -100, 60), 120 degrees about (1, 1, 1) moved (110, 90, -115), and unturned moved (120, -90, 100). The earlier result was recorded before the read-back's film rule for two pieces (0.02 mm) and the master's speck rule (a master that is one real body and specks keeps its real body), which apply to three-piece molds too; neither was made for this case.

**Finding 2: the ordered attempts cost 20 to 82 s there and cannot work.** Two halves leave in two directions; this product needs three. They were tried first (24 axis pairs and the oblique ones), every one refused. The census gate that skips them (the best pair of directions leaves more than 2 % of the mold trapped) was too loose: measured on five products with the best-pair figure now written to the search log ("census pair for two halves in two directions"), **products two halves free show exactly 0 mm^3 trapped for their best pair** (a block with holes on two faces, turned or not, and with holes on adjacent faces), and **the three-direction block shows 0.259 % unturned and 0.108 % turned**. The gate is now 0.05 % of the mold, between them.

**Result.** The seven placements take 4, 14, 40, 3, 27, 7 and 11 s (39, 26, 82, 36, 63, 20 and 25 s before); the ordered stage on the unturned side-core product costs +0.4 s (10.96 s without it, 11.34 s with it; it was +13.5 s). `tst_master_generalization` takes 258 s (340 to 360 s). 104 programs pass (4,991 s); the 208 fixtures give 178 successes, none changed, sum of plan times 2,031 s (2,067 s before; `compare_fixtures.py`).

**Tests.** `tst_master_ordered_plan`, `aBlockThatNeedsThreeDirectionsIsMadeTurnedAndMovedToo` (three of the placements: three-piece, 3 masters, `validateMasterPlan` clean, independent check, and no ordered attempt in the search log); the generalization set has the turned-and-moved three-direction block, labelled three pieces (21 cases as labelled); the cost test now says what the gate saves.

**Limits.** The gate is a voxel census: a product that two halves could free and for which the census reports more than 0.05 % of the mold trapped would skip the ordered stage and get a side core (none was seen: 0 on every product that two halves free here, including the 208 fixtures, which are unchanged). A product that needs more than three directions is still refused.

## Phase 5, step 053, more than three directions: cores that each leave along their own

**What was refused.** A three-piece mold had half A along +u, half B along -u and its side cores all along one direction v. A product whose cores need different directions (holes opening on +x, +y and +z; on +x, -x, +z and +y) was refused as trapped: no pair of directions, and no single direction for the cores, frees it.

**What was built.**
- `assignCoreDirections` (`MasterSideCore.cpp`): for each core and each candidate direction, the core is moved along it in finite steps up to half the mold's size and must overlap neither half B nor the product, and be flat-topped along it (pourable open at the top as one piece); each pair (core, direction, other core) records whether the core would hit the other. Then one direction per core and an order of release are chosen so that each core is clear of every core still in place and of any other that leaves along the same way, using as few distinct directions as possible and the earliest candidates. With one candidate it is the old test (the cores are all obstacles to one another).
- `analyzeSideCores` takes the candidates (every other direction of the product, both senses; the first sets the frame as before), and now stops at once when the mold hidden from both +u and -u is in more cores than a plan holds (3), before any direction is tried.
- `buildThreePiece` with a list of directions: each core takes its own direction from `assignCoreDirections` run on the real pieces, is poured in its own frame, and is released in its own frame against half B, the product, the cores still in place and the cores that leave the same way (a core that has come out along another way is not an obstacle). The exported-release check and the independent check apply the same rule; the plan's seam text and fingerprint name every core direction.
- `planTwoPartMasters`: after the single-direction pairs fail, each half-A direction (not one along which half A already failed) is tried with all the others as candidates, up to six directions and 30 s (`profile.allowMultiDirectionCores`, on by default).

**Controls.** `tst_master_ordered_plan`: a block with holes on +x, -x, +z and +y gets a three-piece mold (half A along +z, half B along -z, cores along -x, +x and +y: five masters), every release check Verified, `validateMasterPlan` clean, the independent check passing, the cores in at least two directions, and the plan comes from the new search; a block with holes on three adjacent faces (+x, +y, +z), refused until now, gets half A, half B and two cores in two directions (four masters; refused again with `allowMultiDirectionCores` off); a block with holes on six faces is still refused (the hidden mold is in four or five cores, a plan holds three). The same four-direction block turned 37 degrees and moved (60, -40, 25) gets a plan too (five masters, independent check ok). `tst_master_generalization`: "holes on three faces" is no longer a trapped product (three pieces, 21 cases as labelled).

**Cost, measured.** The search runs only when the single-direction pairs have failed: three adjacent faces 11 s refused before, 13 s planned now; four directions turned and moved 41 s refused before, about 44 s planned; **six faces, still refused, 32 s to 49 s (+17 s)**, the six directions tried taking 1.3, 1.4, 1.1, 6.1, 5.3 and 1.1 s (four exit at the core count; the two oblique ones pay for their shadows). 104 programs pass (5,078 s); the 208 fixtures give 178 successes, none changed, sum of plan times 1,943 s (2,067 s before).

**Limits.** A product that needs more than three cores, or whose cores each need a direction that is not one of the product's own directions (a skew hole), is refused as before; a plan holds half A, half B and three cores. The cores are released in the order found, which the plan states (C, D, E); a different order that also works is not offered. Whether a product is made depends on the candidate directions, which are the product's flat-face directions and principal axes and the census pair.

## Phase 7, steps 076 and 077: the release motions on the exported meshes

**What was missing.** Every release check judged the kernel's solids; the read-back (step 070 follow-up) checked the exported meshes only at rest. The plan's own meshes, in single precision and in their own frames, are what is printed, cast, displayed and exported.

**What was added** (`core/master/MasterExportedRelease.cpp`, `verifyExportedRelease`; run from the two-part, three-piece and ordered builds after the read-back). Solids are rebuilt from the exported meshes alone and each motion is swept again with the production sweep and the same film rule: **076** each cast working half lifts out of its own master (the half in the master's pour frame along +z, with the master as printed: inlet post, registration keys, walls); **077** the assembled halves come apart and the product leaves, in the order the plan states (each half along its own release direction, off the other half and the product; the product up out of half B and down out of half A). A motion that is not clear on the exported meshes refuses the plan (Blocked or Unverified, never a pass); each is recorded as a release check ("... on the exported meshes"). Six motions for two-part and three-piece plans (five for an ordered plan, as above); a three-piece plan has the ordered scheme of its own.

**Controls** (`tst_master_exported_release`): the plain plan is released on its exported meshes by six motions; a barbed inlet post added by hand to the exported master is found (half A cannot leave Master A); a flange on exported half B under a skirt of exported half A is found (the halves cannot come apart); the same plan unaltered stays released. 208 fixtures: 178 successes unchanged when this was added.

**Cost, measured.** +36 % of total plan time over the 208 fixtures when added; a curved plan about 20 s more (the knife-edge lens: six sweeps of 3-14 s each, about 40 s in all, 109 s for the plan run alone). The owner had declined it for that cost and for a new refusal risk; both are real. The refusal risk showed: one lens fixture (`knife-edge lens, wavy underside #1`) stalled in the kernel on a sweep in two of the last four fixture runs (see the open item below), once on the exported-mesh sweep.

**Limits.** Translation motions only; a sweep of a solid rebuilt from single-precision meshes by the same kernel and the same film rule is not an independent verifier (it is the same method on the delivered numbers, which is what the step asks for); the reverse motion is not run separately: the assembly is certified as the reverse of the extraction, valid because a sweep along a line is symmetric in direction; the pour frame check lifts the half along +z only (the pour direction), not along a path chosen to dodge a lock.

## Phase 7, step 073: the direct query before the prisms

**What was added** (`MasterSweep.cpp`, behind `profile.directReachQuery`, on by default): after the sliver filter, a footprint query (a separating-axis test of each opposing face's footprint against a grid of the moving triangles, then the exact test) drops the faces that have **no moving material under their footprint at all**; no prism is built for them. A face the query cannot settle keeps its prism, so unresolved is never turned into clear. `SweepOutcome.resolvedByQuery` counts the faces dropped; the trace line carries it.

**Controls** (`tst_master_direct_query`): on 160 random scenes the verdict, the volume and the witness are the same with the query off and on (56 blocked, 104 clear); it resolved 108 faces on 35 scenes and 625 prisms were built against 733; a face over the footprint is kept and one outside it is dropped; plans of a box, a frustum and two wavy plates have the same fingerprint, release checks and verdicts off and on.

**Measured on real plans: no gain.** The same plans take 68 / 69 ms (12 triangles), 467 / 487 ms (3,072), 1,945 / 1,940 ms (2,496) and 2,800 / 2,676 ms (5,472) with the query on / off: every opposing face of a mold half has the product or the other half under it (that is why it is an opposing face), so the query drops nothing there. The gate (a bounded path, no missed collision) is met; **the speed-up is not**, and none is claimed.

## The lens stall (`knife-edge lens, wavy underside #1`): a slow chunk, not a looping kernel

**Tools.** `CRAFT_SWEEP_STALL_DUMP=<folder>` makes a sweep that gives up write each chunk that was running (the moving body and the chunk's faces) to `stalled-N-chunkC.swpd`; `tst_master_stall_replay` (runs only with `CRAFT_STALL_REPLAY=<file>`) loads it and runs the same union and cut on a thread with a limit, then times the phases and other ways of making the cut. Looping the fixture alone (`CRAFT_FIXTURE_ONLY`) gave a stall on the third run (262 s; success in 314 s and 324 s before it) and its dump.

**Finding.** The stalled chunk (16 of 20 chunks, 256 faces, the moving body 91,010 triangles) **finishes**: alone it takes 53 to 56 s, volume 0.000084 mm^3. The sweep's limit is 60 s, so the chunk passes or fails the limit with the machine's load, which is why the stall is intermittent. It is not a looping kernel call and not degenerate geometry (the notes that said so for this fixture were wrong). A normal chunk takes about 1 s (median) and 2.5 s (most). In this one the union of the 256 prisms has **280,582 triangles** and takes 24 s, and the cut against the moving body takes 29 s; cut one by one the same 256 prisms take 4 s in all (0.03 s the slowest). The prisms of long faces (edges to 5 mm, prisms 5 to 6 mm long) overlap many neighbours' prisms and the union's arrangement grows much faster than their number. The same cut in groups: 8, 16 and 32 prisms 1.3 s in all, 64 1.4 s, 128 3.5 s, **256 53 s**, all with the same volume. Cutting each prism first and uniting the pieces is not better (20.5 s).

**A first fix tried and not kept (chunks of 64).** A chunk of 64 prisms makes the stalled chunk fast and the lens plan faster (109 s to 87-94 s alone; the fixture succeeded 6 of 6 times, 252 to 281 s, no stall) and gave 178 successes, but the same change makes other curved plans slower, measured on one build with the size switched by an environment variable, twice each: knife-edge lens #3 139 and 140 s with 256, 238 and 243 s with 64 (+70 %); wavy plate #3 85 and 87 s against 123 and 121 s (+42 %); over the 208 fixtures 2,074 s against 2,304 s (+11 %, the curved-thin class +30 %). Each smaller chunk is one more cut against a large moving body. Chunks stay at 256 and the stall stays an open item.

**The fix built: a redo in small groups at the limit** (`MasterSweep.cpp`, `profile.sweepRetryGroup = 32`; 0 switches it off). When a sweep reaches its time limit, the first threads are given up as before, but the chunks still running (and any not started) are cut again on fresh threads in groups of 32 faces, within a limit of their own. Only if that does not finish either is the kernel taken to be looping and the release reported `kernel_stalled`. A chunk's result is claimed under a mutex by whoever finishes it first, so the given-up thread, if it ever returns, writes nothing (a latecomer's result is never read). The count of chunks redone is in the sweep's outcome and in the trace line ("N chunk(s) redone in small groups after the time limit"). Nothing changes for a sweep that finishes inside its limit (the chunk size stays 256, so no plan gets slower); a sweep with a slow chunk now costs the limit (60 s) plus about the 1 to 2 s the groups take.

**Tested.** `tst_master_resource_stress`, `aChunkThatIsSlowNotLoopingIsCutAgainInSmallGroupsAndTheSweepGoesOn`: an engine whose union of more than 32 solids hangs (the shape of the real chunk) makes both chunks of a real sweep run past the limit; the sweep gives up on them, cuts them again, redoes 2 of 2 chunks, certifies the same verdict and the same overlap volume as the sweep with no hang (to 1e-9), finishes within the limit and a little, leaves no thread behind after the hang is released; with the retry off the same hang is `kernel_stalled`. The existing hung-sweep test (every intersect hangs) still ends in a stall within its time, now after its two limits. 104 programs pass; the 208 fixtures: 178 successes, none changed or failing, sum of plan times 1,994 s (2,067 s before); the lens fixture alone 6 of 6 successes (301-310 s).

**Shown on the real lens (12 December).** The stall itself comes in about one run in three, so the redo was forced instead: the slow chunk takes 53 s alone, so a lower limit makes the same chunk run past it. `CRAFT_SWEEP_TIMEOUT_MS` (a measurement override of the sweep limit and its redo; the profile's 60 s is what the planner uses) was set to 20,000 for the fixture alone: `CRAFT_FIXTURE_ONLY="knife-edge lens, wavy underside #1" CRAFT_SWEEP_TIMEOUT_MS=20000 CRAFT_MASTER_TRACE=<file>` with `tst_master_fixtures`. Result: **success** (303 s, the fixture passes), and the trace has "chunk(s) redone in small groups after the time limit" on exactly the two sweeps where the stall was seen, `working half A out of Master A` (4,921 faces in 20 chunks, 96.3 s) and the same sweep on the exported meshes (95.0 s). **The redone sweeps certify what an ordinary run certifies**: the same 4,921 opposing faces, 4,825.9 mm^2 of zero-draft contact and 0.0202218 mm^3 of overlap counted as contact, in both, as in an ordinary run of the same fixture (`LOG\hunt-trace1.txt`). A stall that comes again at the 60 s limit is therefore a success that takes the limit plus a few seconds more; if it is something else it will show as the old stall note with "nor the unfinished ones again in groups of 32 faces".

## Running the long suites: a run that loses its result when the machine sleeps

The full suite takes 1.5 hours and the fixtures alone 1 hour. Twice (the runs of 8 and 10 December) the machine slept part-way and ctest reported the test that was running as `Timeout` for the whole length of the sleep: `tst_master_repair` 36,664 s, `tst_master_fixtures` as part of a 41,062 s run, tests that take a minute alone. A timed-out fixture run writes no report, and the comparison that read it stopped with a traceback.

- `scripts/native/run-tests-awake.ps1` runs ctest with Windows asked not to sleep (`SetThreadExecutionState`, system required; the display may still turn off) and gives the request back when ctest ends. `-Regex` selects tests, `-FixtureReport` sets `CRAFT_FIXTURE_REPORT`, `-Log` keeps ctest's output. Checked: the request is held while it runs and is released after (the previous state read back with and without it).
- `scripts/native/master/compare_fixtures.py BASELINE.json NEW.json` prints the successes, passes and plan times of two fixture reports, the fixtures whose outcome changed or that fail, exit 0 when none did and none fails, 1 when one did, 2 when a report is missing or is not one (one line, no traceback).

Not covered: a sleep that the machine takes anyway (a closed lid on battery, a forced policy) still counts against ctest's wall-clock timeout; a run that reports `Timeout` for a test that takes minutes alone should be run again alone before it is believed.

## After close-out: ledger re-scored (2026-12-02)

Re-scored against the work since close-out (report addenda 1-19). Changed: 065 FAIL to PASS (vents), 056 FAIL to PASS (failure outcomes round-trip through worker and panel, tested), 011 FAIL to PASS (ownership and kernel contract), 022 FAIL to PASS (independent triangle oracle), 024 FAIL to PASS (one triangle tree), 028 FAIL to PASS (frame, precision, metamorphic controls), 031 FAIL to PASS (surface rebuild lattice and stop), 032 FAIL to PASS (preparation campaign), 035 FAIL to PASS (axis scan, Phase 4 begun), 068 FAIL to PASS (verification semantics), 036 FAIL to PASS (rotation-invariant axis search), 037 FAIL to PASS (seam intervals), 038 FAIL to PASS (offset and seam ranking), 039 FAIL to PASS (census measured against rays), 040 FAIL to PASS (surface columns audited, threaded, witness kept apart from the estimate), 041 FAIL to PASS (axis evidence ablated: nothing adopted), 043 FAIL to PASS (inlet and key checks before the cut), 044 FAIL to PASS (schedule bounded, recorded, reserve kept), 045 FAIL to PASS (flat controls verified), 033 FAIL to PASS (per-job planning context), 034 FAIL to PASS (proxy measured and tested, not introduced), 042 FAIL to PASS (census measured, budgeted by memory), 046 FAIL to PASS (partition contract), 047 FAIL to PASS (seam solvers profiled), 049 FAIL to PASS (traps judged by local thickness), 050 FAIL to PASS (independent directions inspected), 051 FAIL to PASS (ordered search designed and prototyped), 052 FAIL to PASS (construction methods evaluated: negative result, next method selected), 054 FAIL to PASS (pour orientations analysed per half), 055 FAIL to PASS (search effort measured; no reallocation justified), 057 FAIL to PASS (generalization set, motion classes stated), 058 FAIL to PASS (construction operations counted), 060 FAIL to PASS (seam extension by patches), 059 FAIL to PASS (source reuse measured, no cache), 066 FAIL to PASS (print criteria measured on the output), 067 FAIL to PASS (construction benchmarked old against new), 008 FAIL to PASS (one real trace with counters and units), 021 FAIL to PASS (validity layers), 018 FAIL to PASS (mesh copies counted, one removed), 020 FAIL to PASS (resource comparison; a deadline defect fixed), 084 FAIL to PASS (cache measured, none added), 089 FAIL to PASS (removal ledger), 085 FAIL to PASS (column builder layout), 087 FAIL to PASS (hard memory ceiling in the worker), 096 FAIL to PASS (controlled campaign), 070 FAIL to PASS (sweep profile), 072 FAIL to PASS (initial overlap in the continuous predicate), 074 FAIL to PASS (feature-induced lock fixtures), 078 FAIL to PASS (verification resources under a hanging kernel), 080 FAIL to PASS (one release-validation contract), 061 FAIL to PASS (owner accepted the volume bound), 075 FAIL to PASS (fused hook, local thickness). Notes updated, status unchanged: 049-055, 066, 075, 087, 097. Everything else is as at close-out. Counts: 94 PASS, 4 FAIL, 2 BLOCKED of 100 steps.

## Steps

| ID | Status | Evidence, observation, next action |
|---|---|---|
| 001 | PASS | state, commits and trees recorded above; tree was clean |
| 002 | PASS | master sources `core/master/`, geometry `core/geometry/`, `app/AppControllerMaster.cpp`, `GeometryWorker.cpp`, wire, store, export, tests, `scripts/native/` |
| 003 | PASS | call graph above |
| 004 | PASS | reuse map above |
| 005 | PASS | record above |
| 006 | PASS | configure and build exit 0; 13/13 focused suites. Limited: the full 55 were not run on the baseline |
| 007 | PASS | manifest above, missing assets listed |
| 008 | PASS | one real trace of four plans (flat, curved, three-piece, and a refusal with its subcode) with wall ms, process CPU s, working set and private MiB with peaks, threads, kernel calls by stage and kind, Booleans, imports, exports, candidates, delivered bytes and stage clocks, in units, written by `tst_master_trace_report` and kept as `MASTER_MOLD_V3_TRACE_008.txt`. Limited: one process (no worker or process-tree figures), no GPU measurement, no allocator counts, thread count at the end only. Earlier: reused `CRAFT_MASTER_TRACE`, added external measuring script. Missing: per-process-tree figures, sweep/prism/Boolean/candidate counters, export size |
| 009 | PASS | table above. Limited: load not controlled; no cold-cache run; app plus worker not measured |
| 010 | PASS | ranking above. Limited: transport, viewport and per-sweep costs not measured |
| 011 | PASS | ownership diagram and the kernel's contract in the section above; the detached sweep threads held a raw pointer to the caller's engine, now each job has its own engine (`makeThreadCopy`), with a test that counts the calls on the caller's engine after the sweep returns (4 before, 0 now) and a stress test of a shared lazily evaluated solid from eight threads (30 runs). Limited: the kernel has no written thread-safety statement, only its code; the crash of six simultaneous sweeps is unexplained and avoided; a destroyed engine being called is not tested directly |
| 012 | PASS | cancel, reset, input change, timeout and controller destruction leave no worker process (fifth round). Limited: window close and CPU sampling not done |
| 013 | PASS | one budget: deadline, memory limit, sweep thread cap, cancel; defaults from the app's timeout and free memory (fifth round). Limited: thread cap covers sweeps only |
| 014 | PASS | joined threads; `LOG\019-sweep-fault-*.txt`; planner stops on a stall. Limited: the stalled thread keeps running until the process ends (it no longer uses the caller's engine, see 011) |
| 015 | PASS | shared solid serialised; sweeps stable over the fixture suite. Limited: no dedicated repeated race test |
| 016 | PASS | cancel and deadline checked in ranking, voxel and ray loops, refinement, surface rebuild and sweeps; tests above. Limited: preflight and single kernel calls are not interruptible (worker kill covers them) |
| 017 | PASS | low-budget tests give structured resource errors, never a success; `bad_alloc` no longer a geometry failure. Limited: see the fifth round's limits |
| 018 | PASS | large allocations of a plan counted by the allocator (`tst_master_copy_account`) at the committed code and after: the planner's unconditional copy of the received seed and the end-of-plan float-to-double conversion for thin features removed (12,288-triangle plan: -221,286 bytes, one mesh; 36.2 MB in large blocks remain: 164 meshes' worth, kernel solids, voxel grids and trees); 91 programs and 208 fixtures unchanged. Limited: app/worker/wire hops read from the code, not measured; the large blocks not attributed; no 100,000-triangle case |
| 019 | PASS | stall then successful plan in the same process; fault guard test; worker failure and no-orphan tests. Limited: no injected kernel crash inside a real job |
| 020 | PASS | the same program built before step 011 and at the head, three runs per case, process CPU, thread peak, working set, outcome, cancel and deadline latency: curved and three-piece plans 36 to 50 % faster and 23 to 28 % less CPU, a refused cup 3 s to 1 s, outcomes unchanged; working set up 25 to 62 % and thread peak 6 to 9 in plans that sweep, small plans 30 ms slower (steps 054, 066); cancel stops within 13 ms in both; a defect found and fixed: a budget shorter than the reserve ended as `search_exhausted` instead of `resource_limit/deadline` (`tst_master_resources`). Limited: one machine, in-process harness (no worker), one old commit, sampler CPU included |
| 021 | PASS | four validity layers (input representation, closed solid, manufacturing feasibility, planner failure) as a contract common to both tools with each tool's own codes placed in them (18 direct Mold codes, 10 Master preflight codes, Master failures by code and subcode), rules left separate; the same ten defective meshes through both validators pinned in `tst_validity_layers`. Findings: direct Mold accepts a single flipped face and an inside-out solid with nothing said where Master repairs/refuses and says so (not changed: the direct validator is a port of the reference; owner decision); Master reports an out-of-range index as `non_finite_geometry`. Limited: the tools do not emit their layer, no panel shows it |
| 022 | PASS | an exact-integer oracle that shares no code with the predicates, checked by labelled pairs and by a second exact implementation in Python (150,000 pairs, no difference); documented contact semantics in the section above: exact for every segment and area contact, not exact at an isolated point (a property of the reference's rules, kept). Limited: integer corners 0 to 3 only (the oracle is exact only for small integers); the nearly-coplanar tolerance cases are covered by the earlier labelled tests, not by this oracle |
| 023 | PASS | the 37-triangle input is not available: recorded as not reproducible; general classes tested |
| 024 | PASS | one `TriangleTree` (box overlap, nearest with a bound, ray cast, checkpointed build, no copy of the mesh) replaces `BoxTree` and the signed distance's own tree; every caller moved; verified against brute force and a labelled cube, single and double precision, concurrent queries (`tst_triangle_tree`). Limited: the preflight keeps its grid for small triangles (025); cancellation inside one query is the visitor's; the kernel's own hierarchy is separate |
| 025 | PASS | table above and the differential test. Limited: the uniform grid is kept for small triangles; memory not re-measured |
| 026 | PASS | seven labelled neighbour pairs at 0.01x, 1x and 1000x, plain and tilted, both argument orders; exact oracle on the boat and duck. Limited: no independent re-derivation of the non-neighbour classification |
| 027 | PASS | `preflight_anIncompleteIntersectionCheckNeverAcceptsAMesh` |
| 028 | PASS | local frame for far models (sixth round) now judged at the resolution the coordinates were rounded at; the double-precision engine tried and found no better, so the float32 ingress is kept and its loss is measured; metamorphic controls for translation, rotation and scale (`tst_master_metamorphic`) found and fixed five defects; a lost-feature check (0.05 mm^3, not a film) added; a plate's pin and hole survive nine placements. Limited: six shapes and one plate; scale only 0.5x and 2x; no metamorphic set of its own for three-piece molds; the stalled knife-edge lens passing is unexplained |
| 029 | BLOCKED | owner decision (8 Dec): left blocked; duplicates and reversed faces repaired with change metrics; closing holes needs the owner's decision; degenerate-face removal and safe welds not added |
| 030 | BLOCKED | owner decision (8 Dec): left blocked; the boat needs a mesh arrangement (new algorithm or library: approval needed); current refusal shown to be correct |
| 031 | PASS | lattice edge from the error budget (a policy in the profile) and the thinnest wall, cells counted before the work and capped, the cap said when it binds; the stop is a labelled budget heuristic plus an extrapolation estimate, not one model's rule; the deviation is called sampled everywhere (tested); synthetic crossings at three sizes (`tst_master_repair`): the same cells and 0.79 of a cell of deviation at each. Limited: the lattice is uniform (no adaptive refinement), one geometry family, the real boat not re-measured, and a budget under a cell cannot be met on a model with sharp edges, so the default budget refuses most rebuilds above about 35 mm |
| 032 | PASS | labelled controls (valid, invalid, legal and near contact, thin walls, tiny features, multiple and nested shells, open surface, real intersection, repaired meshes) at three sizes, turned and far: 130 valid accepted, 108 invalid refused, 2 too coarse to decide and not accepted; 0 false rejects, 0 false accepts, counted by the test; found and fixed two false-accept cases (a tiny far model, touches taken for no crossing: now an unfinished check) and one repair that failed turned; timing recorded. Limited: no duplicate helper was removed; a turned post resting on a box is refused; controls are generated shapes, not real models |
| 033 | PASS | a per-job immutable `PlanningContext`: the received mesh (counts, bounds, fingerprint) apart from the prepared mesh (owned), bounds and centroid at once, triangles, tree and thin features built once on first use whichever threads ask, `describes()` as the invalidation test, a lifetime that does not depend on the seed; the two-part planner takes its triangle set and centroid from it (`tst_master_context`, 6 tests: ownership, immutability, lifetime, invalidation, build-once under 8 threads). Limited: the axis search, side-core analysis, read-back and repair still build their own; the saving was not measured; the received mesh is not kept |
| 034 | PASS | the proxy defined as the scan of the largest triangles by area, whose interval provably contains the whole's (a subset can only miss faces): 0 violations in about 4,600 axis comparisons on nine shapes up to 91,200 triangles and subsets of 1, 5 and 20 %, never rejecting a feasible axis; the axes it fails to reject measured (0 to 160 of about 170, depending on the shape and the share); net saving 25 ms at 35k and 65 ms at 91k triangles; **not introduced into the planner** (a hundredth of a plan, and the rejected axes' exact gaps order the curved search) (`tst_master_proxy`). Limited: area subsets only, generated shapes, no feature-aware hierarchy, no proxy for the census, scans timed outside a plan |
| 035 | PASS | the axis scan without branches, in blocks of eight over chunks of triangles: 32-35 ns to 4.5 ns per axis and triangle (7 times), a plan's scan 1,374 ms to 271 ms at 229,440 triangles; 4,554 scans bit-identical to the old scan (kept as the reference in `tst_master_planning_bench`). Limited: no hand SIMD; the scan of refined axes uses the same function |
| 036 | PASS | the flat-seam axis search finds the same seam at the same width however the shape is turned (24 turns of 7 shapes, symmetric ones included, 1,179 axes checked against their opposites): `tst_master_directions`. Limited: no oriented bounding box, no cheap-first order, tests the axis search only |
| 037 | PASS | the planner's feasible interval equals the one worked out by hand on five analytic solids; seams inside it release on the real kernel and sweep (15 of 15), seams clear of it are blocked (4 of 4), both ends release (`tst_master_offsets`). Limited: boxes and unions along z; nothing closer to an end than 1.5 mm except the ends themselves |
| 038 | PASS | ranking tested on eight shapes: every offset inside its interval (305), the off-centre case, the score as its terms, orders and ties, turned shapes; three search defects found and fixed on the way (centroid offset on an interval end, exact face normals dropped for inexact principal axes, face directions polluted by tangent curved surfaces: 1.2e-4 rad off, now < 1e-6) (`tst_master_ranking`, `tst_master_directions`). Limited: three score terms only; the seam term depends on which axes are kept, drift measured on round shapes |
| 039 | PASS | the census compared voxel by voxel with the exact ray on five shapes, axes, cube diagonals and oblique directions, with a thin-wall cup and a narrow gap: leaks 0 to 0.5 % along axes, up to 2.7 % on diagonals, 38 to 78 % on other directions; false trapped 0.04 % at most; thin walls invisible (`tst_master_voxel_agreement`); the "split probably exists" wording corrected. Limited: the census was kept for ordering, not replaced; one resolution |
| 040 | PASS | the surface-column measure audited on analytic tunnels (exact on a square tunnel, 2.1 % to 0.04 % on a round one from 20 to 320 columns, 0.01 % under a turn); the estimated volume kept apart from a witnessed column (tallest gap, its place, the count, hairlines under 0.001 mm not counted as witnesses, odd columns counted); axes shared among up to four threads, 1.40 s to 0.41 s for 103 axes on 159,200 triangles, figures equal to one thread; opt-in refinement of trapped-region edges gives a four-times finer grid's figure for 37 to 44 % of its rays (`tst_master_columns`). Limited: no certified total; a hollow between rays is invisible at any refinement (shown); refinement not used by the planner; `proposeSplit` serial |
| 041 | PASS | the exact evidence measured as an axis order against the current order over all 208 fixtures: same 178 successes, axes tried before a pass-0 win 5.15 to 3.44, 10 % fewer axes tried, but 57 ms of plans of tens of seconds and a total inside the run-to-run noise (+3.7 % and -7.3 % for identical runs); the variant that also let refinement skip its stall check faulted the kernel on a thin-rim lens and was removed; nothing adopted, default unchanged, opt-in level kept (`tst_master_axis_evidence`). Limited: no rejection design (infeasible plans take 0.7 to 1.6 s: nothing to save); campaigns not run with the option on; small meshes |
| 042 | PASS | the census measured (memory and time over grids 64 to 160 and 48 to 192 directions: 13 to 38 MiB and 0.17 to 0.57 s at the default; the cost grows with the cube of the grid and the square of D) and compared: the same verdict on five shapes at all six settings (hollow ball 6.7096 to 6.7256 %); 2.7 to 3 times faster with identical answers (first part); a census that would not fit the job's memory limit is made on a coarser grid, said in the log, with the same verdict (`tst_master_census_scaling`). Limited: no top-K, no pair dropping (the all-pairs minimum is what makes an obstruction witnessed); five generated shapes, one trapped; thin-walled shapes at fine grids not tried; memory sampled |
| 043 | PASS | the inlet search and the key-draft check, which depend on the product, axis and profile alone, now come before the working halves are cut: a candidate without an inlet no longer pays for the cut (candidates reaching the Booleans 3 to 1 on a frustum with two inletless candidates; 1, 2 and 9 ms saved per refused candidate at 192, 768 and 3,072 triangles, below the machine's noise in plan time); key and printer refusals tested to cut nothing; the viable candidate is still reached and passes the independent check (`tst_master_early_rejection`); 208 fixtures and both campaigns unchanged. Limited: no estimate-based rejection; the costly failures (overlaps in verification) are known only after construction; a clock-visible saving needs larger models than were measured |
| 044 | PASS | search counts bounded and recorded (at most 6 flat built, 11 curved axes, 4 refinements over 188 plans; every plan's log ends with a schedule line of counts); an offset on an axis refused for want of an inlet is skipped and does not use the cap (6 built, 3 skipped on a box with an impossible inlet); keys too tall for their draft end the plan before any search; no refinement or new phase starts in the last 20 s of the job's own deadline, tested with a refinement that runs and one that is refused with the reason in the log (`tst_master_early_rejection`); 208 fixtures and both campaigns unchanged. Limited: no division of the budget between candidates (it would starve thin-column successes, whose time is all build and verification); one fixture stalled in a sweep in one full run and passed alone, not attributed; reserve value 20 s is a policy, not measured |
| 045 | PASS | seven planar controls (box, tapered frustum, chamfered cylinder, washer, ring, gear, flange with an off-centre seam) as made, turned, moved 1.2 m, half and double size, turned and 100 mm away, and the box in 4, 16 and 64 times the triangles: all 42 changes planned and independently checked, the plane kept in 41, counts and times recorded; a candidate refused before anything is cut no longer uses up the cap on built candidates (a defect found by the half-size flange; tested with a cap of two on the frustum); 208 fixtures and both campaigns unchanged (`tst_master_flat_controls`). Limited: the half-size flange loses its plane to a release-sweep overlap of 0.069 mm^3 (a known limit in the test, cause not found); spool #1 takes a curved route since the drafted sides (0.4 s to 2.0 s); the baseline comparison of small classes is inside the machine's noise; thin-column classes are slower than the step-009 baseline, not investigated; generated shapes only |
| 046 | PASS | the plan stated as two complementary domains and two ranked release paths, with source, seam, halves and pour frames as separate layers (`MasterPartition.h`); the structural rules (exactly two outputs, order, unit directions, opposing along the pull axis, rigid pour frames in which the cast half lifts along the pour direction) are part of `validateMasterPlan`; the geometric rules (disjoint, one connected whole by contact, additive) checked with the kernel on a flat, a tapered, a curved and a three-piece plan, and each rule shown to fire (`tst_master_partition`); 208 fixtures unchanged. Limited: no non-opposing plan exists to test ordering; the envelope is not checked apart from the halves; the geometry check takes about 50 s so it is a test, not a planner step |
| 047 | PASS | the seam solvers count their work and time their phases into an optional per-thread trace (no result changes with it installed): planar, curved, thin-column and exhausted cases traced, directly and inside whole plans; projection is 1 to 6 ms, a succeeding solve is mostly relaxation (140.6 of 164 ms uniform, 36.4 of 58.9 ms adaptive, both at the cap of 400 sweeps), a failing one mostly bounds (58 uniform solves = 39 % of a refused plan), the adaptive solver bounds every vertex again each round, and the solvers are 3 to 5 % of a plan that succeeds (`tst_master_seamfield_profile`). Limited: no optimization (048 is closed); one pull axis per case; allocations and memory of the grids not counted |
| 048 | PASS | speed-up table above, identical outcomes. Limited: memory limit not enforced; seam algorithm itself unchanged |
| 049 | PASS | trapped mold judged region by region, by the tallest gap in each (thin: at most the 0.1 mm contact tolerance; real: more) instead of by its share of the product's volume; analytic film (80 mm^3, 5e-3 of the product: free), knife-edge wedge (thin at 0.08 mm, real at 0.5), 0.5 mm tunnel (8.3e-5 of the product: the old test called it free; real), 6 mm slot, turned (`tst_master_traps`); used by the ring-sweep gate and the exact-evidence message; 208 fixtures and both campaigns unchanged. Limited: one axis at a time; a one-column region is called real; the tolerance is the contact rule's; the census's share and the owner's film rule unchanged |
| 050 | PASS | the condition for two halves that leave in different directions stated with its proof obligations (P1 nothing trapped, P2/P3 each half one body, P4/P5 each clears the product and A meets no B, P6 reverse assembly and P7 the interface open); coverage shown symmetric in the two orders and necessary only; five labelled examples measured with exact rays (two adjacent-hole blocks feasible, a box, three holes and a hollow ball infeasible); the naive visibility partition leaves B in two pieces in both feasible examples, which is why the planner makes a third piece; a hand-made partition with B given a slab behind the first direction is two connected bodies satisfying P1-P5 on both (`tst_master_independent_directions`). Limited: axis-aligned blocks with holes only; P6 and P7 not measured; nothing built; voxel resolution 48 |
| 051 | PASS | the ordered search designed and prototyped on a voxel model: on every line B is a prefix between B_min (blocked along the first direction) and B_max (up to the first voxel blocked along the second), certifying infeasibility by a trapped witness or by B_min lying in two pieces of B_max, and otherwise joining B by shortest paths inside B_max (with a bridge thickness); an independent checker for P1-P6; found and accepted on three block examples and a box, proved impossible on a hollow ball and a three-hole block, six kinds of bad proposal each rejected for its own obligation, and a mask-built case with nothing trapped and no two-body partition (`tst_master_ordered_partition`). Limited: voxel model at 48 (evidence, not bounds, for "cannot be joined"); first direction a grid axis; axis-aligned examples; no surface built; the greedy step can only answer Unresolved |
| 052 | PASS | a documented negative result with the method to try next: the halves written as B = R_B - P and A = E - R_B - P for a cut c(x, y) along the first direction; the voxel staircase (M1) and a smooth cut kept inside the voxel-derived bounds (M2) built with the kernel and measured on the holes examples, a box and a cylinder: both leave B in two bodies on the examples that need an ordered pair (a ring of 48 to 87 mm^3 on the wall of a hole), M1 leaves A colliding on every shape (84 to 178 mm^3), M2 has 71 vertex conflicts at the silhouette and a B sweep overlap of 254 mm^3, and passes only on the box and the cylinder; selected for 053, unproved: a cut from the product's exact faces by the seam solver with its roles turned (`tst_master_ordered_build`). Limited: M4 not built; axis-aligned examples; a sphere not built (voxel model disagrees with the rays at the surface) |
| 053 | PASS | two halves that leave in two directions are made exactly (the product's own faces extruded, half B closed along its direction and down; no voxels, no margin, no third component, no product change) inside the single planner (`seam.kind` "ordered", tried before a side core) and verified independently on labelled controls: blocks with blind holes on two faces (+z/+y, +z/+x) and the block turned a quarter turn pass the independent check, `validateMasterPlan` and the exported-mesh release checks; a block with holes on three faces is never given an ordered plan; infeasible pairs are refused with a reason (`tst_master_ordered_exact`, `tst_master_ordered_plan`, `tst_master_partition`, `tst_master_generalization`); 103 programs and 208 fixtures unchanged. Turned products are made too (37, 71, 90, 113, 120 degrees about several axes; 3 to 10 s). Turned and moved off the origin (30 to 130 mm) are made too (built around the product's center, coordinates rounded to a micron, snap gap scaled with the distance). Limited: half B over 800 leading faces is given up; no registration keys on ordered halves; +0.4 s on a side-core product (the census gate); a turned block that needs three directions gets its three-piece mold. Earlier: the research of steps 050-052 did not reach a method (M4a left slivers and B overlaps of 133 and 802 mm^3), the fallback was applied and the requirement marked unmet; three-piece molds for square pairs (report addenda 9-19) remain the route for tilted products |
| 054 | PASS | each working half analysed for the orientations in which it can be poured and lifted out of its master (no undercut along d, by the trapped-mold test of 049 on the half; height and footprint reported): hand-made halves with a known answer (a staircase releasable on every axis, a C blocked along the 15 mm gap and open along the others, a side-open pocket) and the halves of box, frustum, cylinder and curved-seam plans (own direction and its reverse releasable in all 8; all four lateral directions blocked by undercuts of 5.5 to 49.5 mm); each plan's log says how each master could be poured (`tst_master_pour_orientation`); 82 programs, 208 fixtures and both campaigns unchanged. Limited: no master built in an alternative orientation, so "releasable" is the analysis's claim on a 120 grid and one-piece printability of alternatives is not checked; nothing in the planner's halves has a real alternative; three-piece cores not analysed |
| 055 | PASS | the allocation measured by fixture class from the planner trace (`scripts/native/master/plan_phases.py`): everything before the census (flat discovery and failed flat builds) is 23 ms at the median and 169 ms at most, 0.55 % and at most 9.4 % of a plan that is found by a curved seam; a plan that succeeds is 71 to 96 % construction and verification; the census is the only movable fixed cost (0.34 to 0.66 s, 11 to 40 % of short curved plans, half of a refused one) and moving it changes plans, so not done; repeated work under 1 %; the rules that allocate effort now (caps, refused-before-the-cut, equivalent skip, deadline reserve, abandon when the gap stops closing) listed; no reallocation justified; 208 fixtures and campaigns unchanged. Limited: one run; no census-after-cheap-axes experiment |
| 056 | PASS | each outcome carries its code, release stage, subcode, message, diagnostics and region; the messages name the motion class tried, the candidate count and that a bounded search is not proof. Round trips, each with a test that fails when the subcode is dropped from the wire: every code x every stage x every subcode the planner can emit (`tst_master_wire`), four different failures through the worker process with every field equal to the same job run here (`tst_geometry_worker`), and a failure in the panel with its category label, code, subcode and message (`tst_app_workflow`). Limited: the panel shows the category label and message in the banner, and the subcode only as a field; the failure of a three-piece attempt is text inside a no-plan message; no manual UI session |
| 057 | PASS | a set of 19 products from a seed of its own, labelled by construction before the run, default profile, no threshold set from a fixture: asymmetric turned and moved (5), curved seams (3), direction pairs (4, a three-piece mold each), thin features (4), trapped on purpose (3); exact output count, reported fidelity and the independent re-verification checked on every success, no false success on a trapped product; 19 of 19 as labelled (one label corrected: a cup with a 1.5 mm wall has no place for the inlet, a named refusal); the motion classes not built are listed with their evidence (two different non-opposite directions, combined motions, closed cavities, products too thin for an inlet) (`tst_master_generalization`). Limited: few small generated families, not a coverage measure; three-piece only for directions square to the faces |
| 058 | PASS | a counting engine (`engines/mesh/CountingMeshEngine.h`) that counts every kernel call by kind and stage with time and triangles, including the sweep threads and the precise twin; measured on a flat, a flat with refused candidates, a curved and a three-piece plan: 61, 116, 165 and 4,250 calls; imports are the most numerous (56 prism imports in a 192-triangle frustum, 3,446 shadow-prism imports in a three-piece choice of seam = 65 % of that plan), the construction of the wavy plate's halves makes 33 intersections (the vent search, see 062), verification is 85 % of the curved plan's kernel time, every candidate imports and exports the product again (`tst_master_construction_profile`). Limited: no operation removed (059-062, 067 do that); same content through the counting engine, not the same triangle order (cause not found); one product of each kind |
| 059 | PASS | the repeated imports of a plan measured by fingerprint through the counting engine on ten products: the flat, tapered and turned plans repeat none; the curved ones repeat five product-sized imports, all in the release verification, on the thread copies of the engine that steps 011 and 070 require (a solid belongs to the engine that made it); the three-piece repeats small shadow prisms; all together 101 ms, 1.16 % of 8.7 s of plans (2.6 % of a curved plan), most of it on engines a cache could not share with; no cache built (it would also hold a solid of the product for each frame tried) (`tst_master_source_reuse`). Limited: ten products; the re-export for the inlet not counted as repeats |
| 060 | PASS | the faces on the seam are extended as one solid for each patch of edge-sharing faces instead of one prism for each triangle (`patchPrismMeshes`): the same solid as the union of the separate prisms (kernel union volumes equal to 1e-16 for a disc, a ring, two discs, a graph over a grid; a pinched patch falls back to separate prisms); the frustum's plan makes 12 imports instead of 59, 69 kernel calls instead of 116, 22 calls and 22.9 ms for the halves instead of 69 and 37.8; flat-ended, tapered, ringed and turned products plan with two masters, each half one closed solid, independent check clean (`tst_master_seam_extension`); 85 programs, 208 fixtures, both campaigns unchanged. Limited: other prisms (headspace, shadow, sweeps) not merged, a patch there need not project one to one; a fixture run does not show the saving, the count of calls does |
| 061 | PASS | owner decision (8 Dec): the volume bound on the cavity before inversion is the gate; the pairwise tests were built twice, cost +24 to +40 % of plan time and never refused a plan, and are not applied (patch kept). Limited: no test that the halves are disjoint or hold no product below the keys' volume before inversion (the sweeps, fidelity and read-back catch it after). Earlier: the halves are already W_i = D_i - extended product from two complementary domains; a volume bound on the cavity (at least the product less the keys) is checked before the masters are made; the pairwise tests (domains disjoint, no half holds product) were built and cost a dense curved plan enough kernel time to stall its sweep (`knife-edge lens, wavy underside #1`, 5 of 5 runs), so they are left out; `partition` refusal untested directly. Earlier: not started |
| 062 | PASS | ray prefilter, identical inlets, thin/small/tapered/rotated/organic fixtures including `no_inlet` cases. Limited: sites not ranked by wall thickness. Audited again in Phase 6 (`tst_master_inlet`): the search makes one intersection for a plan on a thin plate, a small cube, a tapered body (turned and not), an organic blob and a wavy plate, and none on a candidate refused for want of an inlet; the 33 intersections recorded for the wavy plate in step 058 are the vent search, not the inlet's (33 with vents, 1 without); the inlet's size is written as named manufacturing constraints (`MasterTolerances.h`, the same values); a needle and a thin-walled cup are named no-inlet refusals. A stronger ray test was written and removed (nothing to save; it would refuse sites the Boolean accepts) |
| 063 | PASS | keys covered by single-body and release checks; one-way assembly control. Limited: fixed corner sites, zero draft |
| 064 | PASS | verified existing: one body per master, matching fill volume, independent seating check |
| 065 | PASS | containment and trapped-pocket check on every master, with controls; air vents generated for the high points of a two-part cavity the inlet does not serve (addendum 8, `construction_aSecondPeakOfTheCavityGetsAnAirVent`); fill volume checked against the piece within 1e-6 relative. Limited: no vents on adaptive seams (a kernel stall) or on three-piece molds (inlet only, said in the plan); no fluid simulation; not physically tested |
| 066 | PASS | the finished masters held to documented criteria measured on their own meshes (`checkPrintability`): one closed body, standing on the bed, within the printer (with a quarter turn), a wall at least as thick as declared and at least the thin-feature limit (a ray inward from the outside faces and the underside), overhang reported with its support assumption; 13 masters of a box, a frustum (turned and moved), a cylinder, a curved plan and a three-piece mold all meet them, each criterion seen to fail on a master made to break it; every plan's log carries the figures and a failed criterion is a plan warning (`tst_master_printability`); 88 programs and 208 fixtures unchanged. Limited: the thickness of the impression's own thin features is the plan's existing warning, not a criterion; print orientation not chosen again; support area, not volume; strength, adhesion and material behaviour not claimed. Earlier: closed manifold, printer volume, key draft, thickness and support warnings; the mold block's outer sides are now drafted 2 degrees on flat seams (addendum 6), curved seams and three-piece molds stay straight and say so; thickness and support are warnings, not checks; the eighth-round fixture regression is gone (fixtures unchanged) |
| 067 | PASS | old (`2b7b419`) against new (head) on a box, a frustum, a curved plate and a three-piece block, five runs each: kernel calls, Booleans, imports and exports equal or fewer (frustum 116 to 69 calls, 59 to 12 imports), times within the spread or better, peak working set not higher; the 146 fixtures give the same verdicts as before step 058 apart from the intermittent stall of one; back to back against the commit before 061 the thin-column fixtures run in the same times; nothing superseded to remove (`prismMesh` is still used by four other callers). Limited: whole-program peak, no dense (100,000 triangle) case, one old commit. The step also shows the stall attributed to 061's pairwise check was not established (it stalled without that code) |
| 068 | PASS | the model written down (`MASTER_MOLD_V3_VERIFICATION_SEMANTICS.md`) and seven cases with analytic answers run against the production sweep (`tst_master_verification_semantics`): unbounded motion, thin and distant obstacles, contact behind, beside and ahead, zero-draft sliding with its area, the overlap volume, mirrored motion, the unverified band. Limited: the sweep only (not initial overlap, the stage order or the film rule), small boxes only |
| 069 | PASS | continuous check with analytic controls, including an obstruction far along the motion and legal contact (fourth round). Limited: not wired into `MasterIndependentCheck`; no initial-overlap detection |
| 070 | PASS | every sweep records its prisms, chunks, chunk times, unions, cuts, imports, threads and process memory (trace line, no verdict change); the baseline over the 208 fixtures: 1,093 sweeps, 333 with prisms, 329,036 prisms, 320 s, 96 % of it in 127 sweeps of more than 1,024 prisms, 10 sweeps over 4,096 prisms taking 146 s; clear 892, film written off 198, refused 3; 44,607 faces left out (at most 0.185 mm^3); the thin-rim disagreement reproduced under 075 (`tst_master_verification_semantics`, `campaign` scripts `sweep_profile*.py`). Limited: memory sampled at chunk ends, not a kernel peak; one run |
| 071 | PASS | box-tree pruning in the continuous check. Limited: test code, not the production verifier |
| 072 | PASS | the start of the motion added to the continuous predicate (`InitialOverlap`, test code): proper crossings, corners strictly inside, inward probes; touching of every kind is clear; 1,500 box pairs agree with the exact overlap, 120 rotated pairs with the kernel's intersection volume, 12 release motions (pin in a through hole, peg in a blind hole, sealed cavity, grazing walls and edges, standing on a body) with the translation predicate (`tst_master_initial_overlap`). Limited: test code, not promoted (no film rule); a skin thinner than the 1e-4 mm probe on a shared face is not seen |
| 073 | PASS | a direct footprint query drops the opposing faces that have no moving material under them before any prism is built; a face it cannot settle keeps its prism (unresolved is never turned into clear); same verdict, volume and witness with the query off and on across 160 random scenes (108 of 733 faces resolved, 625 prisms against 733) and the same plan fingerprints on four real shapes (`tst_master_direct_query`). Limited: **no speed-up on real plans** (every opposing face of a real mold half has material under it; plans take the same time off and on); owner decision of 8 Dec (leave FAIL) overridden at the owner's request |
| 074 | PASS | the six release sweeps run on the final solids (keys, sprue, vents, mating walls, product); three feature-induced locks (a key with a head, a flange under a skirt of the mating wall, a barbed inlet post) built on the final solids of a real plan are Blocked by the production sweep and their tapered or barbless controls are Verified (`tst_master_feature_locks`); finding the opposing faces is 0.4 % of sweep time, so no structure is shared between motions; no check proven redundant, none removed. Limited: locks are injected by hand, no vent or curved-seam fixture of its own |
| 075 | PASS | the contact-film rule now measures the thickness where it is (shortest ray into the body from every triangle of the overlap) beside the mean: a hook fused to a film is refused (a 0.3 mm hook on a 100 mm sheet, a 50 um bump, a 0.5 mm hook on an adaptive seam's film), a sub-resolution sliver, a film, a 4 um bump and a declared 0.2 mm film are contact; thickness below the coordinates' noise is numeric epsilon (a measure claiming more than four times the overlap's volume is not believed); 99 programs and 208 fixtures unchanged (`tst_master_twopart`). Limited: sampled estimate; a hook fused to a noise-thin film can still pass by the mean. Earlier: owner decision (8 Dec): left FAIL, the film rule and today's verdicts unchanged; separate-body lumps refused; the thin-rim disagreement is resolved: lens #5 is no longer a false success (the moved-apart overlap check refuses it on that axis and it succeeds on another, addendum 4), with the allowance unchanged and that check no longer independent of the independent one; a sheet thinner than the contact limit in an obstacle no longer blocks a three-piece sweep (addendum 17). Fused hook still open; no new real thin-hook control |
| 076-077 | PASS | the release motions are run again on solids rebuilt from the exported meshes alone: each cast half out of its own master in the pour frame (inlet post, keys, walls) and the assembled halves apart and the product out, in the order the plan states, with the production sweep and film rule; two-part, three-piece and ordered plans; refused when not clear (`tst_master_exported_release`: a barbed post on the exported master and a flange under a skirt are found, the unaltered plan stays released); 208 fixtures unchanged when added. Limited: translations only; the same kernel and film rule on the delivered numbers, not an independent verifier; assembly certified as the reverse of the extraction; +36 % total plan time over the fixtures (about +20 s per curved plan); one lens fixture stalls in the kernel intermittently, once on an exported-mesh sweep (open item above). Owner decision of 8 Dec (not built) overridden at the owner's request |
| 078 | PASS | the read-back now has the sweep's design: threads that own what they read, a stall timeout (`unresolved_verification/kernel_stalled`, never a pass), cancel and deadline polling; stress tests with a stand-in kernel that hangs: a hung sweep and a hung read-back given up within the timeout, their threads finish after release and none is left, cancel and deadline codes, memory limit narrows threads without changing a verdict, a read-back refusal ends the pairs behind it, 12 mixed rounds leave the thread count (`tst_master_resource_stress`); 98 programs and 208 fixtures unchanged. Not done: early exit inside one sweep (the film rule makes a partial volume unsafe); a hang in a call other than `intersect` not simulated |
| 079 | PASS | 1,076-sweep differential, one disagreement left open (fourth round) |
| 080 | PASS | the faster verifiers were not enabled (they cannot apply the film rule) and the performance gate of 069 to 080 is recorded as unmet; production has exactly one release-validation contract: the sweeps (six, or two for a three-piece plan, by `verifySweep` only from the construction), the thin-seam moved-apart check and the read-back; a source-reading guard fails on a test-only verifier in production, on a ninth `verifySweep` call, or on a detached thread outside the two stall paths (`tst_master_single_release_contract`); stress tests show those threads gone after release. Not done: a bounded ambiguity resolver (nothing to resolve for) |
| 081 | PASS | mean and sampled maximum separated and labelled; lost-pin control. Limited: sampled, not bounded; compared with the prepared part, not the source |
| 082 | PASS | topology change reported on rebuild, with controls. Limited: a warning, not a refusal |
| 083 | PASS | fixed limits centralised; scale, rotation, tessellation controls (translation: sixth round). Limited: not every epsilon |
| 084 | PASS | the job's cache is `PlanningContext` (content fingerprint identity, immutable, build-once, owned copy; hit/miss, invalidation and lifetime tests in `tst_master_context`); per-job repetition measured with an optional tree-build ledger: 25 trees over 25 different meshes in four plans, no repeat, all trees 0.1 to 4.6 % of a plan; no cross-job cache built (at most 4.6 %, below the 10 % spread of a plan's time) (`tst_master_repetition`). Limited: triangle sets not counted, the count's identity is a hash of the first 64 triangles, no cross-job cache so none tested for stale reuse |
| 085 | PASS | large allocations attributed to stages; the column builder's per-column vectors replaced by one array laid out by counting: 916,597 allocations to 757 and 40 % less time for the ranking of 105 axes of a 12k-triangle mesh, 16 % fewer bytes, every result identical to the last bit (digest pinned); small plans 10 to 20 % less CPU, large plans unchanged within noise; 94 programs and 208 fixtures unchanged (`tst_master_columns_layout`). Not met: the first measurement's time targets for 49k to 998k triangles (kernel Booleans, not layout); GPU upload of intermediate bodies not measured |
| 086 | PASS | direction scan threaded, same result at 1/2/4. Limited: CPU seconds not recorded; Booleans serial |
| 087 | PASS | the worker puts itself under an operating-system memory ceiling (job object; the soft limit and half again and 256 MiB, or a job's own): a 40 MiB ceiling ended a job as `resource_limit/memory` at 39.9 MiB private, a 16 GiB one left the plan untouched (`aHardMemoryCeilingBoundsAJobTheSoftLimitDoesNotSee`, a real worker process); the worker is a `QCoreApplication` with no window, QML or graphics context; 94 programs and 208 fixtures unchanged; no false success, stale geometry or unbounded allocation found. Limited: no manual session of preview and export of a three-piece plan, viewer GPU use not measured, the ceiling is Windows only |
| 088 | PASS | moved, not rewritten; builds; identical fixture results. Limited: one move, not one build per module |
| 089 | PASS | removal ledger of every master/geometry function without a production caller, the flags, Qt/QML state, profile entries and CMake sources, each checked: `masterOutcomeCodeFromName` and the standalone outcome wire form removed (tests moved to the result form the application uses); the piece planner (owner), the ordered-partition prototype (053), `evaluatePlanarAxis`, `checkPartitionGeometry` and the validity tables kept with the reason; clean build, affected programs pass. Limited: full suite not rerun for the two removals; symbol search does not see pointer or macro calls |
| 090 | PASS | verified existing: app smoke runs and workflow tests (two masters, no cut state), direct Mold suites pass. Limited: no manual UI session |
| 091 | PASS | wire and store tests; export round trip above. Limited: the 3MF is checked by the writer's own read-back |
| 092 | PASS | atomic publish, stale-result and no-orphan tests (fifth round). Limited: UI-thread work (snapshot copy) not profiled |
| 093 | PASS | module inventory, risks, historical marks. Limited: the piece planner remains without a production caller (089) |
| 094 | PASS | every open entry reviewed and left explicitly open in the table and report section 6. Limited: no further repair attempted (close-out) |
| 095 | PASS | planner frozen, fresh seeded holdout, every outcome reported. Limited: 39 shapes, no thin-column family |
| 096 | PASS | baseline `7593b5c` and final `c5ea060` built from one source file, nine cases, ten alternating fresh-process runs each (170 runs, same input hashes): wall, process CPU, peak working set and private, thread peak, stage clock, kernel and Boolean counts (final), GPU counters read 8,743 times (0 B, 0 %), outcomes apart (success, refusal, timeout), P50/P95 with n; raw data and commands in `campaign-096/`. Findings: 12k frustum -24 %, spool -49 %, plate -32 %, cup -86 %, three-piece block now planned; **knife-edge lens +34 % time and 2.5x memory, cause not explained**; small plans 14 to 25 ms slower. Limited: planner in one process (no app/worker), n = 10, no unverified case occurred |
| 097 | PASS | 56/56 CTest, package and install verification (re-run on commit `8c6ffc4`: 56/56, package built and its install checks passed). Disclosed: campaign entry skips, two reported (not asserted) fixture misses, one earlier unexplained failure, two window-focus smoke tests that failed once in a full run and passed alone, MSI installer not run |
| 098 | PASS | review in report section 5; physical test NOT RUN |
| 099 | PASS | `MASTER_MOLD_V3_REPORT.md` |
| 100 | PASS | delivered with status PARTIAL; gaps and commands in the report |
