#pragma once

// The release motions of a plan, run again on the meshes the plan hands over (steps 076 and 077). Every other release check judged the kernel's solids; what is printed and cast, and what the
// application displays and exports, are the plan's meshes, written in single-precision coordinates in their own frames. So each motion is repeated with solids rebuilt from those meshes alone:
//   076  each cast working half lifts out of its own master (the half in the master's pour frame, along +z, with the master as it is printed: its inlet post, its registration keys, its walls);
//   077  the assembled working halves come apart and the product leaves, in the order the plan states (each half along its own release direction, off the other half and the product; the
//        product up out of half B and down out of half A), in the model frame, with the same sweep and the same film rule as the checks on the kernel's solids.
// A motion that is not clear on the exported meshes refuses the plan, as a motion on the solids would: Blocked or Unverified, never a pass. Internal to the Master Mold planner.

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "master/MasterContract.h"
#include "master/MasterSweep.h"
#include "master/PlannerCommon.h"

namespace craft::planner {

/// What `verifyExportedRelease` asks of its caller for each motion: record the outcome as a release check (and return the failure it makes, if it makes one).
using ExportedRecord = std::function<std::optional<MasterFailure>(MasterReleaseStage stage, MasterToolId subject, const Point3& direction, const SweepOutcome& outcome, const std::string& what)>;
/// The sweep to run (the production one, or the production one with its retry): the moving solid and its mesh, the motion along +z (1) or -z (-1), the obstacles.
using ExportedSweep = std::function<SweepOutcome(const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles)>;

/// The two-part motions: `halves[i]` and `masters[i]` as the plan holds them, `product` in the model frame. Returns the first failure.
std::optional<MasterFailure> verifyExportedRelease(IMeshGeometryEngine& engine, const std::vector<VirtualWorkingHalf>& halves, const std::vector<MasterTool>& masters, const MeshPayload& product, double toleranceMm,
                                                   const MasterMoldEngineHooks& hooks, const ExportedSweep& sweep, const ExportedRecord& record);

}  // namespace craft::planner
