#pragma once

// Making a defective source usable, and what can be said about it.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <optional>

#include "master/PlannerCommon.h"

namespace craft::planner {

std::optional<MasterSeedSnapshot> mergeOverlappingBodies(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed);
std::optional<MasterSeedSnapshot> remeshSkin(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks, double divisor);

}  // namespace craft::planner
