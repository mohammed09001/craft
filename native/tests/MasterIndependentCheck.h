#pragma once

// Independent re-verification of a successful Master Mold outcome. It shares no code with the planner's sweep: the halves and the masters are rebuilt from
// their meshes with the Boolean kernel, must not overlap each other or the original model, are translated step by step along their release axis against the
// rest, and each cast half is mapped into its master's print frame through the reported transform and checked to sit flush in it and lift straight out.
// Returns the first violation as text, or an empty string when everything holds. Test code only.

#include <cmath>
#include <string>

#include "MasterFixtureMeshes.h"

namespace craft::fixtures {

inline std::string independentCheck(IMeshGeometryEngine& e, const MeshPayload& original, const MasterMoldOutcome& outcome) {
  if (!outcome.success()) return "not a success: " + describe(outcome);
  const MasterMoldPlan& plan = *outcome.plan;
  if (!validateMasterPlan(plan).empty()) return "the plan violates its own contract: " + validateMasterPlan(plan).front();
  if (plan.masters.size() != 2) return "not exactly two masters";
  const double tol = 1e-5;
  MeshPayload floatOriginal = original;  // the planner works on the float32 coordinates an STL carries
  for (double& c : floatOriginal.positions) c = static_cast<double>(static_cast<float>(c));
  const SolidPtr part = e.solidFromMesh(floatOriginal, tol, "part");
  const SolidPtr wa = e.solidFromMesh(plan.halves[0].mesh, tol, "A"), wb = e.solidFromMesh(plan.halves[1].mesh, tol, "B");
  if (volumeOf(e, e.intersect(wa, wb)) >= 5e-2) return "the two working halves overlap";
  if (volumeOf(e, e.intersect(wa, part)) >= 5e-2) return "half A overlaps the product";
  if (volumeOf(e, e.intersect(wb, part)) >= 5e-2) return "half B overlaps the product";

  const Point3 ax = plan.seam.pullAxis;
  const SolidPtr restA = e.unionOf({wb, part}), restB = e.unionOf({wa, part});
  for (const double t : {0.05, 0.4, 1.0, 3.0, 10.0, 40.0}) {
    if (volumeOf(e, e.intersect(e.translate(wa, ax.x * t, ax.y * t, ax.z * t), restA)) >= 1e-2) return "half A touches the rest while sliding up";
    if (volumeOf(e, e.intersect(e.translate(wb, -ax.x * t, -ax.y * t, -ax.z * t), restB)) >= 1e-2) return "half B touches the rest while sliding down";
    if (volumeOf(e, e.intersect(e.translate(part, ax.x * t, ax.y * t, ax.z * t), wb)) >= 1e-2) return "the product touches half B while lifting out";
  }

  for (int i = 0; i < 2; ++i) {
    const MasterTool& tool = plan.masters[static_cast<std::size_t>(i)];
    if (tool.facts.componentCount != 1) return tool.name + " is not one connected body";
    if (!tool.facts.watertight || !tool.facts.manifold) return tool.name + " is not a closed manifold surface";
    if (std::fabs(tool.facts.bounds.min.z) >= 1e-6) return tool.name + " does not stand on the print bed";
    const SolidPtr master = e.solidFromMesh(tool.mesh, tol, "master");
    const SolidPtr half = e.solidFromMesh(mapped(plan.halves[static_cast<std::size_t>(i)].mesh, tool.printFromModel), tol, "half in print frame");
    if (volumeOf(e, e.intersect(master, half)) >= 1e-2) return "the cast half overlaps " + tool.name;
    const double flush = std::fabs(volumeOf(e, e.unionOf({master, half})) - (master->volume() + half->volume()));
    // 1e-2 mm^3 plus one millionth of the volume: the Boolean kernel leaves a film of about 1e-7 of the volume on a large curved interface (measured on a rotated
    // wavy plate: 0.0106 mm^3 of 178,669), while a real misfit of 0.001 mm over 1,000 mm^2 is 1 mm^3, five times the bound at this size.
    if (flush >= 1e-2 + 1e-6 * (master->volume() + half->volume())) return "the cast half and " + tool.name + " do not form a flush pair (volume discrepancy " + std::to_string(flush) + " mm^3 of " + std::to_string(master->volume() + half->volume()) + ")";
    for (const double t : {0.05, 1.0, 5.0, 30.0, 120.0})
      if (volumeOf(e, e.intersect(e.translate(half, 0, 0, t), master)) >= 1e-2) return "the cast half catches on " + tool.name;
    if (std::fabs(tool.fillVolumeMm3 - half->volume()) >= 1e-3 * half->volume()) return tool.name + ": the fill volume does not match the cast half";
  }
  if (plan.releaseChecks.size() < 4) return "fewer than four release checks";
  for (const auto& chk : plan.releaseChecks)
    if (chk.verification != MasterVerification::Verified) return "a release check is not verified";
  if (!plan.fidelity.measured) return "reproduction fidelity was not measured";
  if (plan.fidelity.maxDeviationMm > plan.fidelity.toleranceMm) return "fidelity outside tolerance";
  return {};
}

}  // namespace craft::fixtures
