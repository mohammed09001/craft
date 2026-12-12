#pragma once

// The read-back of a curved-seam plan's exported meshes (steps 076 and 077): every piece the plan hands over is rebuilt as a solid from its own mesh and five overlaps are measured, because what is
// printed and cast is those meshes and not the kernel's solids that every earlier check judged: each working half with the product, each cast half (in its master's frame) with its master, and the two
// halves with each other. Internal to the Master Mold planner.

#include <exception>
#include <optional>
#include <string>
#include <vector>

#include "master/MasterContract.h"
#include "master/PlannerCommon.h"

namespace craft::planner {

/// One overlap of the read-back: two exported meshes, the volume at which their overlap refuses the plan, and the labels of the solids built from them.
struct ReadBackOverlap {
  const MeshPayload* a;
  const MeshPayload* b;
  const char* aLabel;
  const char* bLabel;
  double refusesAtMm3;
};

/// The five overlaps, in the order they are judged: half A with the product, master A with its cast half, half B with the product, master B with its cast half, half A with half B.
/// `castInMasterFrame[i]` is half i mapped into the frame of master i; `allowedCastMm3[i]` is the overlap master i may have with it.
std::vector<ReadBackOverlap> readBackOverlaps(const MeshPayload halves[2], const MeshPayload masters[2], const MeshPayload& product, const MeshPayload castInMasterFrame[2], const double allowedCastMm3[2]);

/// The volume of the overlap of each pair, in order, with the first thing that went wrong in each pair (a mesh that is not a solid, a cancel, a kernel fault). The pairs run on up to three threads, each on
/// its own copy of the engine; a pair that refuses or fails ends the pairs after it that have not started (their entries are zero and must not be read). See the definition.
std::vector<double> readBackOverlapVolumes(IMeshGeometryEngine& engine, const std::vector<ReadBackOverlap>& pairs, double toleranceMm, const MasterMoldEngineHooks& hooks, std::vector<std::exception_ptr>& errors,
                                           double stallTimeoutMs = 0, bool* stalled = nullptr);
/// `stallTimeoutMs` > 0: a pair that has been in the kernel that long is taken to be looping, the threads are given up (they own what they read) and `*stalled` is set; what finished is returned, the rest is zero and must not be read.

struct ReadBackRefusal {
  MasterReleaseStage stage;
  std::string what;
};

/// Reads the volumes in the order of the pairs: the first pair that failed rethrows its error, the first that reaches its limit refuses the plan with the words it has always had. None: the
/// pieces as exported are what they were judged to be.
std::optional<ReadBackRefusal> judgeReadBack(const std::vector<ReadBackOverlap>& pairs, const std::vector<double>& volumes, const std::vector<std::exception_ptr>& errors, const std::string halfNames[2],
                                             const std::string masterNames[2]);

}  // namespace craft::planner
