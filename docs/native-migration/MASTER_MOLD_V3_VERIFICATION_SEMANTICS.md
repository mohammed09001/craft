# What "released" means in the Master Mold planner (step 068)

This is the model the release checks decide. Each statement marked **[tested]** is a case with a known answer in `native/tests/tst_master_verification_semantics.cpp`, run against the production
sweep (`verifySweep`). Statements marked **[stated]** describe what the code does but are not pinned by that test (where they are checked elsewhere, it says so).

## The motion

- **Rigid translation along one axis.** One body (the moving body) translates along +z (`dz = +1`) or -z (`dz = -1`) in the frame of its own release; every other body is fixed. No rotation, no two-axis motion.
- **Motion distance: unbounded.** The body keeps moving until it is clear of everything. An obstacle ahead blocks it however far away it is and however thin it is: a slab touching ahead, a slab 20 mm along and a sheet
  0.5 mm thick 500 mm along each block, with the body's whole volume in front of it. **[tested]** (There are no time steps, so nothing can slip between samples.)
- **Mirror symmetry.** A motion down gives the answers of the mirrored motion up. **[tested]**

## Contact and penetration

- **The bodies do not overlap at the start.** Overlap at rest is not what the sweep measures; it is judged on the exported meshes (the read-back: each half with the product, each cast half with its master, the two halves),
  and by the stage checks on the kernel's solids. **[stated]** The sweep does not detect an initial overlap (step 072's gap).
- **Contact behind or beside is allowed.** A body sitting on a slab and leaving it, and a body whose footprint shares only an edge with an obstacle, are released with no overlap. **[tested]**
- **Contact ahead is blocked.** A body touching a face that opposes its motion is stopped at once. **[tested]** (slab at distance 0 above the body)
- **Sliding along a face parallel to the motion (zero draft) is contact.** A cube in a pocket of its own width is released, and the area it slides along (4 x 10 x 10 mm^2) is reported. **[tested]**
  A wall that is parallel to the motion to the resolution of the input (it leans by less than the reach over its own height) counts as parallel. **[stated]**
- **The overlap is the volume of the moving body that lies in front of an obstacle face that opposes the motion**, the footprints overlapping: an obstacle covering 2 mm of a 10 mm wide body gives 200 mm^3 and nothing
  for the rest. **[tested]**

## Tolerance and the three answers

| Overlap | Answer | Meaning |
|---|---|---|
| at most `clearVolumeMm3` (1e-6 mm^3) | verified | numerical noise; the release is certified |
| between the two limits | unverified | not certified, never reported clear **[tested]** |
| at least `blockedVolumeMm3` (1e-3 mm^3) | blocked | a witnessed obstruction |

- **Films.** An overlap that is only a film no thicker than the kernel's resolution (twice the tolerance, or the thin-column tolerance of an adaptive seam) laid over a face is contact, and is written on the release check.
  The film rule is the owner's (fourth round) and is **not** changed or tested here. **[stated]**
- **Faces the kernel cannot hold** (longest edge within twice the tolerance, or a sliver finer than eight float32 spacings) are left out of the sweep, counted, and bounded by area x prism length, and written on the
  check. **[stated]**
- **Resource limits.** More opposing faces than `maxSweepPrisms`, or a sweep that outlives `sweepTimeoutMs`, is unverified (never clear). **[stated]**

## Clearance

There is **no manufacturing clearance** in the sweep: bodies are the exact exported solids, and a cast half sliding in its master with zero gap is released (zero-draft contact). The only "clearance" is the numerical
tolerance above (1e-6 mm^3 of overlap, a film of twice the tolerance). A real running clearance (a gap that keeps parts from binding) is a design parameter of the pieces, not something the check supplies. **[stated]**

## Extraction order and the stages

The stages (`MasterReleaseStage`) are, in order: (1) each cast working half lifts out of its printed master (`master_to_working_mold`); (2) the two halves mate with their registration and the assembly motion is clear
(`working_mold_assembly`); (3) the halves separate from each other and from the cast product (`product_release`). Six sweeps are made for a two-part mold (A out of master A, B out of master B, half A off half B and
the product, half B off half A and the product, the product up, the product down). A mold is released only when every sweep is verified. **[stated]** (Covered by the planner and fixture tests, not by the semantic cases.)

## What this does not settle

- The sweep's verdicts on thin films are a rule the owner chose and that is not independently certified (see the fourth round and the thin-rim analysis).
- Initial overlap, an ordered extraction of three pieces beyond what the stages say, and the inverse assembly motion are not separately specified by a test here (steps 076 and 077).
- The cases are small boxes with exact answers; they pin the model, they do not sample the shapes the planner meets (the fixture suite and the campaigns do).
