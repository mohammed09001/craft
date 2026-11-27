#pragma once

// Where to cut a product so that every piece can be moulded in two rigid halves.
//
// A product whose mold is trapped for every direction pair (an enclosed cavity, three crossing holes, an undercut on both sides) has no two-part mold. Cutting the
// PRODUCT itself apart (and joining the pieces after casting) can remove the obstruction: each piece is a smaller body with its own release axis. The search is done
// on the real triangles, with no geometry kernel: a plane clips the solid intervals of every column of every sampled axis, and each piece is judged by how much of its mold is trapped
// (blocked along both senses of every one of a set of axes, the best axis counted). Candidate planes lie at the necks of the body (local minima of its cross-section
// along an axis) and at a few uniform positions; the cut that leaves the least trapped mold, with a small charge per cut, is taken, and the piece that is still worst
// is cut next, up to a limit. The result is a proposal: the real cutting and the planning of each piece happen elsewhere, and the voxel estimate leans toward
// "free" (see MasterCoverage.h), so a piece judged clean here can still fail there.

#include <array>
#include <string>
#include <utility>
#include <vector>

#include "contracts/Geometry.h"
#include "master/MasterEngine.h"

namespace craft {

struct SplitPlane {
  Point3 normal;       // unit
  double offset = 0;   // the "above" side is normal . x >= offset
};

struct SplitRegion {
  std::vector<std::pair<SplitPlane, bool>> sides;  // the half-spaces that bound the piece (true: the above side)
  double volumeMm3 = 0;
  double trappedMm3 = 0;           // mold trapped for the best of the sampled axes
  double trappedFraction = 0;      // of the piece's own volume
  Point3 axis;                     // the sampled axis with the least trapped mold (the likely release axis)
};

struct SplitOptions {
  int resolution = 96;                 // columns along the longest side of the product's footprint, per axis
  int axes = 120;                      // release axes sampled (a hemisphere; each is judged along both senses)
  int maxCuts = 3;
  double acceptTrappedFraction = 0.0001; // a piece with at most this much of its volume trapped is clean (any more and no height-field seam exists)
  double minPieceFraction = 0.04;        // no piece smaller than this share of the region it was cut from
  double cutPenaltyFraction = 0.0002;    // charged per cut, as a share of the volume cut: a tie-breaker, since any trapped mold at all rules out a seam
  double requiredReduction = 0.8;        // a cut is taken only if the two pieces together trap at most this share of what the piece trapped
  double budgetSeconds = 25;
};

struct SplitProposal {
  bool ran = false;
  double voxelMm = 0;
  double wholeTrappedFraction = 0;      // of the uncut product, for the same axes
  std::vector<SplitRegion> regions;     // one entry when no cut is needed or none helps
  int cuts = 0;
  bool clean = false;                   // every region at or under the accepted trapped fraction
  bool budgetSpent = false;
  double seconds = 0;
  std::string note;
};

/// How the mold trapped along one axis is made up: its volume by the height of the gap it fills in its column (a gap is the distance between two solid intervals
/// of a column). Thin gaps are crevices a small fill of the product would close; tall ones are real undercuts.
struct TrapProfile {
  double totalMm3 = 0;
  double maxGapMm = 0;
  double cellMm = 0;                           // the column width the measure used
  std::array<double, 5> byGapMm3{};            // gaps up to 0.2, 0.4, 0.85, 2 mm and taller
  static constexpr std::array<double, 4> kEdgesMm{0.2, 0.4, 0.85, 2.0};
};
TrapProfile trapProfileAlong(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis, int resolution);

/// A hemisphere of unit axes (the three coordinate axes first, then `count` Fibonacci points), each standing for both senses.
std::vector<Point3> sampleHemisphere(int count);

/// Mold trapped between two parts of the product along an axis, measured on the real triangles. Along `axis`, a point outside the product is blocked in both senses
/// exactly when it lies between two solid intervals of its own column, so the trapped volume is the sum of the gaps between consecutive intervals over all columns.
/// There is no voxel slipping (the voxel census can leak diagonally through thin walls and so favours oblique axes it should not). The columns are sampled on a
/// `resolution` x `resolution` grid over the product's footprint in the axis frame; the volume is that sampling's, accurate to a few per cent.
struct AxisTrap {
  Point3 axis;                // unit
  double trappedMm3 = 0;
  double trappedFraction = 0; // of the product's volume
};
std::vector<AxisTrap> rankAxesByTrappedMold(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const std::vector<Point3>& axes, int resolution,
                                            const MasterMoldEngineHooks& hooks);

/// `positions` / `indices`: the world-space product (a closed, consistently wound surface). Throws CodedError("cancelled").
SplitProposal proposeSplit(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const MasterMoldEngineHooks& hooks,
                           const SplitOptions& options = SplitOptions{});

}  // namespace craft
