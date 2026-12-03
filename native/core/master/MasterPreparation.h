#pragma once

// Making a defective source usable, and what can be said about it.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <optional>

#include "master/MasterTolerances.h"
#include "master/PlannerCommon.h"

namespace craft::planner {

std::optional<MasterSeedSnapshot> mergeOverlappingBodies(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed);
/// Rebuilds the outer skin of a surface that crosses itself on a lattice of cells `edgeMm` across (see chooseRepairLattice for how that is chosen).
std::optional<MasterSeedSnapshot> remeshSkin(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks, double edgeMm);

/// The lattice of a surface rebuild: a cell edge, and how many cells it makes over `bounds` (the grid is two cells wider on every side).
struct RepairLattice {
  double edgeMm = 0;
  double cells = 0;
  bool meetsBudget = true;  // false: the edge that the error budget and the thinnest feature ask for would need more cells than the cap, and this is the finest the cap allows
  std::string note;
};
double latticeCells(const Bounds3& bounds, double edgeMm);
/// The edge from the error budget (a share of it) and from the thinnest feature of the surface (half of it, so that a wall keeps at least two cells; 0: not known), no finer than
/// the floor; if that makes more cells than `cellCap` the finest edge the cap allows, said so.
RepairLattice chooseRepairLattice(const Bounds3& bounds, double budgetMm, double thinnestFeatureMm, double cellCap = kRepairLatticeMaxCells);

}  // namespace craft::planner
