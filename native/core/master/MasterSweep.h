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
  // What the sweep did, for the profile of step 070 (counts and times; they change no verdict and are not written into the plan): the prisms it built (one for each opposing face kept), the chunks they
  // went in, the time of each chunk's union and cut, the Booleans (a union for each chunk of more than one prism, one cut for each chunk, one union of the pieces), the solids imported, the threads
  // and the most private memory the process held when a chunk finished.
  int redoneChunks = 0;     // chunks that ran past the time limit and were cut again in small groups (the sweep then went on; 0 when none did)
  int resolvedByQuery = 0;  // opposing faces the direct query found to have no moving material under their footprint at all: no prism was built for them (step 073)
  int prisms = 0, chunks = 0, workers = 0, unions = 0, intersections = 0, imports = 0;
  double collectMs = 0;  // finding the opposing faces (the footprint grid, the reach and the sliver filter), before any prism
  double chunkMsMin = 0, chunkMsMedian = 0, chunkMsMax = 0, peakPrivateMiB = 0;
  bool kernelStalled = false;  // a kernel call outlived the time limit and its thread is still running: nothing more may be built in this process
  std::string note;
};

SweepOutcome verifySweep(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm = 0);

}  // namespace craft::planner
