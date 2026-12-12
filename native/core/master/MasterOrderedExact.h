#pragma once

// Two halves that leave in two different directions, made exactly from the product's own surface (step 053). A is the half that leaves first, along +z of the frame given; B leaves second, along `dB`.
//   shadow = the product swept along -z down to the floor of the envelope: the points whose line along +z meets the product (the product's own faces extruded, no voxels);
//   B      = (envelope ∩ shadow) - product, then closed: B takes, repeatedly, every line from a point of B along +dB to the envelope (B leaves along +dB, so what lies in front of it along dB is B's too) and
//            every line from those down to the floor (A leaves along +z, so nothing of A may lie under B); where a line along +dB meets the product, B cannot leave that way and the pair is refused;
//   A      = envelope - product - B.
// Nothing is voxelised and no margin is left: the cuts are the product's own faces and walls parallel to the directions (zero draft: sliding contact, as the film rule treats it). A sweep is the solid and the
// prisms of its leading faces only (a line along the shift that leaves the solid leaves it through one); faces within 1e-4 of parallel to the shift are left out (a sheet of picometres the kernel cannot hold).
// A product that arrived turned, in single precision, leaves specks of mold along its walls (bodies of 1e-6 mm^3 and less): bodies under 1e-3 mm^3 plus 1e-5 of the mold are dropped from half B at the start and
// after each step that adds mold. A pair is refused, with a reason and no halves, when a line along dB meets the product, when the closure does not settle in three rounds, when half B has more than 800 leading
// faces along dB (a sweep of 983 took 53 s: an oblique pair that does not fit), or when A or B would not be one body. A half that is not one clean closed solid is made again with another sweep reach (the Booleans
// meet coincident edges at some reaches); infeasibility is believed from the first attempt only.

#include <string>

#include "master/MasterEngine.h"
#include "master/PlannerCommon.h"

namespace craft::planner {

struct OrderedHalves {
  bool made = false;
  std::string why;
  SolidPtr a, b;
  int pockets = 0;
};

/// `part` and `partMesh` are the product in the frame (z is A's direction), `env` the box of the mold, `dB` B's direction in the frame.
OrderedHalves makeOrderedHalves(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, const Bounds3& env, const V3& dB, double toleranceMm, const MasterMoldEngineHooks& hooks);

}  // namespace craft::planner
