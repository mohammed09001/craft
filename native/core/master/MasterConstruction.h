#pragma once

// One candidate: working halves, inlet, keys, the two masters and their checks.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "master/MasterSeamField.h"
#include "master/PlannerCommon.h"

namespace craft::planner {

struct Candidate {
  V3 axis;       // model-frame release axis, half A pulls toward +axis
  double seamMm; // flat seam: its offset along `axis` in the model frame
  double widthMm;
  std::shared_ptr<const HeightField> field;  // curved seam: h(x, y) in the frame of `axis`; null for a flat seam
  std::optional<V3> pairB;                   // two release directions: half B leaves along this model-frame direction after half A left along `axis`
  bool straighten = false;                   // put short edges along the pull exactly parallel first (the last resort for a film left by rounding)
};

struct BuildResult {
  std::optional<MasterMoldPlan> plan;
  std::optional<MasterFailure> failure;
};

double workingWallFor(const MasterProcessProfile& profile, const Bounds3& b);

/// A three-piece mold: half A leaves along `u`, one to three side cores along `v` (model frame, both exact), half B along -u, each piece cast in its own master.
/// Nothing is built unless the pieces fill the mold, every release verifies, and every master holds its material.
BuildResult buildThreePiece(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const V3& v, double toleranceMm, double reachMm,
                            const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit);
/// The same with the cores free to leave along different directions: `coreDirections` (model frame, the first sets the frame) are the directions a core may leave along; each core takes one of them and
/// they come out in an order in which none is in another's way (assignCoreDirections). With one direction it is the build above.
BuildResult buildThreePiece(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const std::vector<V3>& coreDirections, double toleranceMm,
                            double reachMm, const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit);
/// Two halves that leave in two different directions (step 053): half A along `u`, then half B along `v`, made exactly from the product's surface (MasterOrderedExact.h) and built, masted and verified by the same
/// per-piece machinery as the three-piece mold, with no side core.
BuildResult buildOrdered(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const V3& v, double toleranceMm, double reachMm,
                         const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit);
BuildResult buildCandidate(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const Candidate& cand, double toleranceMm, double reachMm,
                           const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit);

}  // namespace craft::planner
