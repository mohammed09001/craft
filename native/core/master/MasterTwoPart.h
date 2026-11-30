#pragma once

// Automatic two-part Master Mold planner. The modules behind it: MasterPreparation (repairing the source), MasterAxisSearch (release axes and flat seams),
// MasterSeamField (curved seams), MasterConstruction (halves, inlet, keys, masters), MasterSweep (release verification), MasterTwoPart (the search that
// ties them together).
//
// Input: the original model, untouched. No Split by Face, mold or cut is needed. Output: a `MasterMoldOutcome` with exactly two printable master
// tools (A and B) and the two virtual working-mold halves they are inverted from, or a structured failure.
//
// Method (opposing translation along one axis u; a flat parting plane u.x = c first, a height-field seam z = h(x, y) in u's frame when no plane works):
//   1. Release axis. For a candidate u, half A (u.x >= c) pulls toward +u and half B toward -u. A flat cut at c is release-compatible exactly when
//      no surface of the part that faces against u lies above the plane and no surface that faces along u lies below it (an "against" surface
//      with mold material on its outer side would be run into by the half that has to slide past it). Over the triangles of the part this is a closed
//      form: c must lie in [max projection of any against-facing triangle, min projection of any along-facing triangle]. Axes come from the world
//      axes, principal axes, dominant face normals and a Fibonacci sample, with local refinement of the best; every axis is judged on every triangle,
//      so unseen areas are never assumed safe.
//   2. Working halves. In the frame where u is +Z, with envelope B and part P: W_A = (B - P) in z >= c, W_B = (B - P) in z <= c, plus the final-cast
//      inlet (sprue) above the apex and three registration keys of complementary polarity in the flange.
//   3. Masters. Each half is placed in its own pour frame with its flat parting face on the master floor and the part impression rising from it
//      (half B is turned over): M_i = E_i - (T_i(W_i) + headspace), an open-top tool with base, integral walls, the impression, the inlet post and the
//      key pits / pins. Nothing detachable is required.
//   4. Verification on the final feature-complete solids: for each of the four release motions (cast half out of its master, the two working halves
//      apart, product out of the mold) every obstacle face that opposes the motion is extruded back over the moving body and intersected with it
//      exactly. That is a continuous swept-volume test, not discrete samples. A face that opposes the motion and reaches the moving body is a witnessed
//      block; one whose overlap cannot be classed against tolerance is "unverified", never a pass.
//
// Honest limits: translation along one axis only, the two halves in opposite senses. A part that needs two other directions is reported as no feasible plan,
// which is a bounded-search outcome, not proof that no rigid two-part solution exists. On refined (thin-column) seams, overlap in films up to twice the
// thin-column tolerance counts as contact.

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "master/MasterContract.h"
#include "master/MasterEngine.h"
#include "master/MasterProfile.h"

namespace craft {

/// One evaluated release axis (exposed for tests and diagnostics).
struct PlanarAxisEvaluation {
  Point3 axis;                // unit
  double minProjectionMm = 0; // extent of the part along `axis`
  double maxProjectionMm = 0;
  double lowerMm = 0;         // highest projection of any face that opposes half A's pull: the seam must be at or above it
  double upperMm = 0;         // lowest projection of any face that opposes half B's pull: the seam must be at or below it
  double widthMm = 0;         // upperMm - lowerMm after clamping to the part's extent; >= 0 means a flat seam exists
  bool feasible = false;
};
PlanarAxisEvaluation evaluatePlanarAxis(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis,
                                        double slidingSine);

/// Whether an overlap solid (closed mesh of the given volume) is only a film laid over a face, i.e. contact: the mean thickness 2V/A of the whole is at most
/// `maxThicknessMm`, AND no edge-connected body of it is on average thicker than that limit or kContactLumpFloorMm, whichever is larger. The second test stops
/// a lump that stands apart from being averaged away by a large film; it only ever refuses what the first accepts. NOT detected: a hook fused into the same
/// body as a film. (Sampling for local thickness was tried and removed: films whose two faces coincide in float32 were read as lumps and refused good plans.)
// Ten micrometres: below what a printed tool resolves. At 1 um a curved seam's own micrometre wedges (3e-6 mm^3 in all) refused a releasable plan.
inline constexpr double kContactLumpFloorMm = 0.01;
bool isContactFilm(const MeshPayload& overlap, double volumeMm3, double maxThicknessMm);

/// What a finished master actually holds, measured on its solid: the space inside its bounding box that is not master.
struct MasterContainment {
  int fillBodies = 0;     // separate empty spaces; exactly one is right: a second is a pocket nothing can be poured into
  bool openAtTop = false;
  double wallMm = 0;      // least distance from the fill space to the four outer sides (0 or less: it leaks through a wall)
  double floorMm = 0;     // least distance from the fill space to the print bed
};
MasterContainment inspectMasterContainment(IMeshGeometryEngine& engine, const SolidPtr& master);

/// Walls and gaps of the product thinner than `limitMm`, by a short ray from the middle of each face (a sample of at most about 20,000 faces, so a lower
/// count): inward for a wall (a thin, fragile feature of the printed master), outward for a gap (a thin fin of mold material). Only surfaces roughly facing
/// each other count, so sharp edges do not read as thin.
struct ThinFeatures {
  int walls = 0, gaps = 0;                 // sampled faces that have one
  double thinnestWallMm = 0, narrowestGapMm = 0;
};
ThinFeatures findThinFeatures(const MeshPayload& part, double limitMm);
inline constexpr double kThinFeatureLimitMm = 1.2;  // about three nozzle widths of a filament printer

/// The farthest sampled point of either surface from the other: every vertex and face centre, thinned by an even stride to about `samples` of each per mesh.
/// A finite sample, so a LOWER estimate of the true maximum: a narrow feature between samples can be missed.
double sampledSurfaceDeviationMm(const MeshPayload& a, const MeshPayload& b, std::size_t samples = 30000);
// The reproduction check of every successful plan only reports the figure, so it samples less: 30,000 cost 1.2 s on an 80,000-triangle part.
inline constexpr std::size_t kFidelitySamples = 5000;

/// `seed` must carry world-space positions (worldMeshFromSnapshot). Throws CodedError("cancelled") when `hooks.cancel` is set.
MasterMoldOutcome planTwoPartMasters(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile = MasterProcessProfile{},
                                     const MasterMoldEngineHooks& hooks = {});
}  // namespace craft
