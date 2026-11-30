#pragma once

// Release verification: can one rigid body slide away from the others.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <string>
#include <vector>

#include "master/PlannerCommon.h"

namespace craft::planner {

struct SweepOutcome {
  MasterVerification verification = MasterVerification::Verified;
  int opposingFaces = 0;
  double slidingAreaMm2 = 0;
  double overlapMm3 = 0;
  int skippedFaces = 0;           // opposing faces too small for the kernel to hold (longest edge within twice the tolerance), left out of the sweep
  double skippedBoundMm3 = 0;     // the most swept volume those faces can hide: sum of area x prism length
  double skippedAreaMm2 = 0;      // their total area: a hidden obstruction needs a footprint
  double filmContactMm3 = 0;  // overlap that is only a film no thicker than filmLimitMm: counted as contact, and written on the release check
  double filmLimitMm = 0;
  double elapsedMs = 0;
  bool kernelStalled = false;  // a kernel call outlived the time limit and its thread is still running: nothing more may be built in this process
  std::string note;
};

SweepOutcome verifySweep(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm = 0);

}  // namespace craft::planner
