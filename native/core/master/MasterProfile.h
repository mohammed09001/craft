#pragma once

// The process profile of the two-part Master Mold planner: every manufacturing parameter the geometry depends on, in one place, with the value
// a part of the given size gets when a field is left unset. Lengths are millimetres. A profile encodes clearances and containment sizes; it does not
// assume a material. Three material roles stay separate: the rigid printed master, the rigid working-mold material cast into it (for slip casting,
// porous mold-making plaster) and the final cast material (the ceramic slip). None of them is assumed flexible.

#include <optional>
#include <string>
#include <vector>

namespace craft {

struct MasterProcessProfile {
  std::string profileId = "rigidTwoPart";
  std::optional<double> workingWallMm;      // working-mold margin around the part (default: 15 % of the largest extent, clamped to 10..25)
  std::optional<double> sprueRadiusMm;      // final-cast inlet radius (default: 4 % of the largest extent, clamped to 3..8)
  bool allowMultiDirectionCores = true;     // when no single direction frees all the side cores, each may leave along its own (tried before the product is refused)
  bool allowOrderedHalves = true;           // two halves that leave in two different directions, made exactly (step 053), tried for the pair of directions the census finds before a side core is
  bool allowSideCores = true;               // a product two halves cannot release may get a third piece, a side core, each cast in its own master (false: refuse it, saying so)
  double ventRadiusMm = 1.0;                // air vents: channels through half A over the cavity's other high points (0: none)
  int maxVents = 8;
  double masterWallMm = 4;                  // containment wall around the fill domain
  double masterBaseMm = 4;                  // minimum base thickness under the floor (raised to cover the key pits)
  double freeboardMm = 5;                   // open headspace above the fill level, inside the walls
  double sideDraftDeg = 2;                  // taper of the working mold's outer sides, narrowest at the parting face, so a cured half draws out of its master (0: straight)
  double keyRadiusMm = 2.5;
  double keyHeightMm = 4;
  double keyClearanceMm = 0.25;             // radial and axial clearance between a key and its socket
  double keyDraftDeg = 3;                   // taper of keys and sockets toward their tips, so the halves lift apart without dragging (they shape nothing of the product)
  double slidingSine = 1e-5;                // |sin(angle)| below which a face counts as parallel to the motion (zero-draft sliding contact)
  double blockedVolumeMm3 = 1e-3;           // swept overlap above this witnesses a block
  double clearVolumeMm3 = 1e-6;             // swept overlap at or below this is numerical noise; in between is "unverified"
  double wasteMargin = 0.10;                // added to each fill volume for the material estimate
  std::optional<double> workingMoldDensityGPerCm3;  // mass is reported only when this is known
  double fidelityToleranceMm = 1e-3;
  double repairBudgetShareOfLongestSide = 0.005;  // how far a rebuilt surface (a source that crosses itself, rebuilt on a lattice) may lie from the original, as a share of its longest side...
  double repairBudgetFloorMm = 0.2;               // ...and never less than this
  int maxConstructedCandidates = 6;
  bool directReachQuery = true;            // a release sweep first drops the opposing faces that have no moving material under their footprint (step 073); off: every opposing face gets its prism, as before
  int sweepRetryGroup = 32;                // a sweep that reaches its time limit cuts the chunks still running again in groups of this many faces before it reports a stall (0: report at once)
  double sweepTimeoutMs = 60000;           // one release sweep may take this long before the kernel is taken to be looping and the release is reported not certified
  int maxSweepPrisms = 12000;               // beyond this the sweep is reported unverified instead of being cut short
  double symmetricVarianceTolerance = 0.05; // two principal variances this close make a body nearly symmetric about the third axis
  double symmetryRingStepDeg = 3.0;         // spacing of the directions tried square to that axis when nothing else gave a seam
  double symmetryRingFinestDeg = 2e-4;      // the sweep closes in until its step is this small
  double structuralFaceShare = 0.05;        // a flat direction covering this share of the surface is tried for a curved seam after the sampled axes
  int maxCurvedAxes = 4;                    // release axes tried for a curved seam when no flat seam works
  std::vector<int> curvedSeamResolutions{64, 160};
  double thinColumnMaxGapCells = 6.0;       // a thin column leaves at most about three seam-grid cells of gap (every fixture that succeeded: 2.9 or fewer); more is an undercut
  double provablyFreeFraction = 1e-4;       // an axis whose exact trapped mold is at most this share of the product has a seam by construction: its refinement is never abandoned
  double thinColumnToleranceMm = 0.1;       // a curved seam may leave a column unsatisfied by up to this much (it cannot follow a knife edge exactly); reported on the plan
  double refinementStartLimitMs = 70000;    // no curved-seam refinement starts after this many ms (it can take a minute or more; the application limit is 180 s)
  double validationReserveMs = 20000;       // no refinement or new search phase starts in the last this-many ms of the job's own deadline (when it has one): what it finds must still be built and verified
  int curvedSeamRefinementLevels = 6;       // quadtree levels below the base grid where columns are thinner than the grid resolves
  int exactAxisSamples = 100;               // axes ranked by the exact trapped-mold test (a hemisphere; the three coordinate axes are added)
  int exactAxisColumns = 80;                // columns along the longest side of the footprint for that test
  int axisEvidence = 0;                     // 0: curved-seam axes are tried in the census order (the default); 1: those the exact test finds free of trapped mold are tried first, the others keep their order (step 041: same outcomes, 10 % fewer axes tried, no measurable time saved, so off)
  int coverageResolution = 128;             // voxels along the longest side for the trapped-mold census that ranks release axes
  int coverageDirections = 96;
};

}  // namespace craft
