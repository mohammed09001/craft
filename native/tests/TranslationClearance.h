#pragma once

// TEST CODE ONLY: an independent continuous check of a translation release. It shares nothing with the planner's prism sweep. It was tried as a faster
// release check and not promoted: it cannot say how thick an overlap is, so it cannot apply the planner's film-contact rule (see the execution ledger).

// Continuous collision of one rigid body translating along +z or -z, forever, against fixed bodies it does not overlap at the start.
//
// Predicate. The moving body S collides at some distance t > 0 exactly when, on some line parallel to the motion, material of an obstacle O lies ahead of
// material of S: sliding that point of S by the difference puts it on that point of O. So it is enough to compare, over the shared footprint, the trailing
// surface of S (faces turned against the motion) with the leading surface of O (faces turned along it). Their difference is linear over the overlap of two
// projected triangles, so its largest value is at a corner of that overlap polygon. No time steps, no swept solid, no Boolean.
//
// What it does not do: it assumes no interpenetration at the start (the mating-overlap check covers that), and a face within `slidingSine` of parallel to the
// motion is a sliding wall, whose footprint is negligible. Coordinates are the doubles given; nothing is welded or repaired.

#include <array>
#include <cstdint>
#include <vector>

#include "contracts/Geometry.h"
#include "master/MasterEngine.h"

namespace craft {

struct TranslationClearance {
  // NOT a penetration thickness: the largest distance an obstacle point lies ahead of a moving point on one line, i.e. the travel after which that line is
  // clear. 0 when clear. A 0.01 mm lip high above a body reports the whole height.
  double depthMm = 0;
  double thicknessMm = 0;  // largest depth x |n_z| (the larger of the two faces'): for surfaces that merely cross by rounding this stays at the rounding
  // Largest sampled length of MOVING material that has the obstacle ahead of it on one line, x |n_z|: for a skin of the moving body it is the skin's
  // thickness however far the obstacle is. A sideways overlap along a wall parallel to the motion is NOT measured by it (it reports the wall's height).
  double columnThicknessMm = 0;
  std::array<double, 3> witness{};  // the point of the largest thickness (mesh frame)
  std::uint64_t pairsTested = 0;
  std::uint64_t columnsDiscarded = 0;  // sample lines that did not enter and leave the body equally often (they ran into an edge): not measured
};

/// `direction` is +1 or -1 along z. Two faces whose footprints overlap in a strip no wider than `minWidthMm` (twice its area over its perimeter) only touch:
/// the rounding of two walls or edges that coincide must not read as a collision however far apart they are along the motion. Throws as throwIfCancelled does.
TranslationClearance translationClearance(const MeshPayload& moving, const std::vector<const MeshPayload*>& obstacles, double direction, double slidingSine,
                                          const MasterMoldEngineHooks& hooks = {}, double minWidthMm = 1e-5);

}  // namespace craft
