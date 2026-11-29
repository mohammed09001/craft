#pragma once

// Independent re-verification of a successful Master Mold outcome. It shares no code with the planner's sweep: the halves and the masters are rebuilt from
// their meshes with the Boolean kernel, must not overlap each other or the original model, are translated step by step along their release axis against the
// rest, and each cast half is mapped into its master's print frame through the reported transform and checked to sit flush in it and lift straight out.
// Returns the first violation as text, or an empty string when everything holds. Test code only.

#include <cmath>
#include <string>

#include "MasterFixtureMeshes.h"

namespace craft::fixtures {

/// The volume the Boolean kernel can leave as a film on a shared interface of a mesh: the float32 spacing at its largest coordinate (the kernel stores single
/// precision positions, so two faces that coincide in double precision differ by up to a few spacings) times its surface area, on top of 1e-2 mm^3. A real
/// misfit of 0.01 mm over 1,000 mm^2 is 10 mm^3, far above this bound.
inline double filmBound(const MeshPayload& m) {
  double maxAbs = 0, area = 0;
  for (const double c : m.positions) maxAbs = std::max(maxAbs, std::fabs(c));
  for (std::size_t t = 0; t < m.triangleCount(); ++t) {
    double p[3][3];
    for (std::size_t k = 0; k < 3; ++k)
      for (std::size_t a = 0; a < 3; ++a) p[k][a] = m.positions[3 * m.indices[3 * t + k] + a];
    const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2], vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
    area += 0.5 * std::sqrt((uy * vz - uz * vy) * (uy * vz - uz * vy) + (uz * vx - ux * vz) * (uz * vx - ux * vz) + (ux * vy - uy * vx) * (ux * vy - uy * vx));
  }
  return 1e-2 + 4 * 1.2e-7 * maxAbs * area;
}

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
    const double overlapUp = volumeOf(e, e.intersect(e.translate(wa, ax.x * t, ax.y * t, ax.z * t), restA));
    if (overlapUp >= 1e-2) return "half A touches the rest while sliding up (" + std::to_string(overlapUp) + " mm^3 after " + std::to_string(t) + " mm)";
    const double overlapDown = volumeOf(e, e.intersect(e.translate(wb, -ax.x * t, -ax.y * t, -ax.z * t), restB));
    if (overlapDown >= 1e-2) return "half B touches the rest while sliding down (" + std::to_string(overlapDown) + " mm^3 after " + std::to_string(t) + " mm)";
    if (volumeOf(e, e.intersect(e.translate(part, ax.x * t, ax.y * t, ax.z * t), wb)) >= 1e-2) return "the product touches half B while lifting out";
  }

  for (int i = 0; i < 2; ++i) {
    const MasterTool& tool = plan.masters[static_cast<std::size_t>(i)];
    if (tool.facts.componentCount != 1) return tool.name + " is not one connected body";
    if (!tool.facts.watertight || !tool.facts.manifold) return tool.name + " is not a closed manifold surface";
    if (std::fabs(tool.facts.bounds.min.z) >= 1e-6) return tool.name + " does not stand on the print bed";
    const SolidPtr master = e.solidFromMesh(tool.mesh, tol, "master");
    const SolidPtr half = e.solidFromMesh(mapped(plan.halves[static_cast<std::size_t>(i)].mesh, tool.printFromModel), tol, "half in print frame");
    const double overlapVolume = volumeOf(e, e.intersect(master, half));
    const double film = filmBound(tool.mesh);
    if (overlapVolume >= film) return "the cast half overlaps " + tool.name + " by " + std::to_string(overlapVolume) + " mm^3 (half " + std::to_string(half->volume()) + ", master " + std::to_string(master->volume()) + ")";
    const double flush = std::fabs(volumeOf(e, e.unionOf({master, half})) - (master->volume() + half->volume()));
    if (flush >= film) return "the cast half and " + tool.name + " do not form a flush pair (volume discrepancy " + std::to_string(flush) + " mm^3 of " + std::to_string(master->volume() + half->volume()) + ")";
    for (const double t : {0.05, 1.0, 5.0, 30.0, 120.0})
      if (volumeOf(e, e.intersect(e.translate(half, 0, 0, t), master)) >= 1e-2) return "the cast half catches on " + tool.name;
    if (std::fabs(tool.fillVolumeMm3 - half->volume()) >= 1e-3 * half->volume()) return tool.name + ": the fill volume does not match the cast half";
  }
  if (plan.releaseChecks.size() < 4) return "fewer than four release checks";
  for (const auto& chk : plan.releaseChecks)
    if (chk.verification != MasterVerification::Verified) return "a release check is not verified";
  if (!plan.fidelity.measured) return "reproduction fidelity was not measured";
  if (plan.fidelity.meanDeviationMm > plan.fidelity.toleranceMm) return "fidelity outside tolerance";
  return {};
}

}  // namespace craft::fixtures
