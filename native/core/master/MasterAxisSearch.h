#pragma once

// Which release axes and flat seam offsets are worth building.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <vector>

#include "master/PlannerCommon.h"

namespace craft::planner {

struct AxisScan {
  double minProj = kInf, maxProj = -kInf;
  double lower = -kInf;  // highest projection of any face opposing half A's pull (facing -u)
  double upper = kInf;   // lowest projection of any face opposing half B's pull (facing +u)
};

struct AxisCandidate {
  V3 u;
  PlanarAxisEvaluation e;
  int order = 0;
};

//
// For an axis whose flat seam is feasible, every offset inside the exact feasible interval [lo, hi] releases both halves; they differ in quality. Offsets are
// scored on three normalised preferences (never hard constraints; the hard ones are the interval itself and the two halves not being degenerate):
//   clearance  min(c - lo, hi - c) / (width / 2): 1 at the middle of the interval, 0 at its ends, where a face begins to oppose the pull (release margin);
//   seam       1 - L(c) / Lmax: L is the length of the parting line, the cut of the plane through the surface (short = simpler seam, less to seal and register),
//              Lmax the longest of all the candidates';
//   balance    min(hA, hB) / max(hA, hB) for the two halves' heights along the axis (print height; a preference, halves need not be equal).
// score = 0.45 clearance + 0.35 seam + 0.20 balance. Offsets are generated coarse to fine: seven fractions of the interval plus the centroid projection, then the
// neighbourhood of the best of them is refined at half and quarter spacing. The halves are built around the working-mold envelope, so even a seam at the end of
// the part leaves material on both sides; their validity is decided by building them.
struct SeamOffset {
  double offset = 0, clearance = 0, seamLength = 0, balance = 0, seamScore = 0, score = 0;
};

struct SeamAxis {
  V3 axis{0, 0, 1};
  int order = 0;  // the axis's rank in the candidate list, for deterministic ties
  double lo = 0, hi = 0, mn = 0, mx = 0;
  std::vector<SeamOffset> offsets;  // best first
};

/// A face counts as opposing the motion (looking down or up along `u`) when its normal makes more than `sine` with the plane square to `u`. With `resolutionMm` > 0 a wall that is
/// within that distance of parallel over its own height along `u` also counts as parallel: the input's rounding tips a wall 0.8 mm high by a few 1e-5 mm, an angle of 1e-4
/// that the fixed `sine` of 1e-5 would take for an undercut (and a pin or a hole on a plate that was turned or moved 300 mm from the origin then had no release axis at all).
AxisScan scanAxis(const TriSet& t, const V3& u, double sine, double resolutionMm = 0);
/// `count` axes scanned over the same triangles in one pass of the triangle data; `out[k]` is exactly scanAxis(t, axes[k], ...).
void scanAxisBlock(const TriSet& t, const V3* axes, std::size_t count, double sine, double resolutionMm, AxisScan* out);
PlanarAxisEvaluation evaluateFromScan(const AxisScan& s, const V3& u, double planeTol);
std::vector<V3> candidateAxes(const TriSet& t, const std::vector<float>& positions);
/// The directions the shape itself suggests: the normals of its (up to three) largest flat faces covering at least `minFaceShare` of the surface, then its
/// principal axes. A body of revolution or with a flat base often has a seam only within a few degrees of one of these, closer than a sampled direction comes.
std::vector<V3> structuralAxes(const TriSet& t, const std::vector<float>& positions, double minFaceShare);
/// For a body nearly symmetric about one axis (the other two principal variances within `tolerance` of each other, the third apart from them): two unit
/// directions spanning the plane square to that axis. Nothing otherwise.
std::optional<std::pair<V3, V3>> symmetryRing(const std::vector<float>& positions, double tolerance);
AxisCandidate refineAxis(const TriSet& t, AxisCandidate best, double sine, double planeTol);
std::vector<SeamAxis> rankFlatSeams(const TriSet& tris, const std::vector<AxisCandidate>& feasible, const V3& centroid, std::size_t maxAxes, const MasterMoldEngineHooks& hooks);

}  // namespace craft::planner
