#pragma once

// An ordered two-domain partition of the mold, on a voxel model (step 051): the half A that leaves first along a, and the half B that leaves second along b. This is the design of the
// search, and the checker that holds any proposal to its obligations; nothing builds halves from it yet (053).
//
// The model. Voxels of the mold (the envelope less the product) are labelled A or B. `a` is a grid axis (the planner works in the frame of its first direction, where it is +Z); `b` is any
// direction. A voxel is BLOCKED along a direction when its straight ray meets the product (measured with exact rays by the caller, never by a sweep that leans toward free).
//   P1  no voxel is blocked along both: it could be in neither half;
//   P2  A is one connected body;   P3  B is one connected body;
//   P4  A leaves along a: no A voxel is blocked along a, and no B voxel lies in front of an A voxel on its line (A would run into B). Pairwise visibility alone does not say this;
//   P5  B leaves along b, A already gone: no B voxel is blocked along b;
//   P6  assembly, the motions reversed: B placed along -b into the product, then A along -a into the product and B, each swept voxel by voxel, meets neither.
//
// The search. On a line along a, the voxels that are not blocked along a are the last stretch of the line (nothing of the product in front of them); everything behind a product face is
// blocked and can only be B. In that last stretch A must be a suffix (no B in front of an A voxel) and B a prefix; B cannot contain a voxel blocked along b, so the prefix ends before the first
// such voxel, and everything from it on is A. So B lies between B_min (the voxels blocked along a) and B_max (those, and the prefix of every last stretch up to its first voxel blocked along b),
// and is a prefix on every line. That gives:
//   * infeasible, certified: some voxel is trapped (P1); or B_min has voxels in two components of B_max (no prefix set inside B_max joins them: P3);
//   * a partition: B = the component of B_max that holds B_min (it is a prefix on every line, since a component of a set closed behind is closed behind), A = the rest; when A is in several
//     pieces the pieces that B_max allows are given to B if that keeps B one piece, and what is left is reported `Unresolved`, not infeasible: this step of the search is greedy.
// Every partition the search returns has passed the checker; a partition it cannot make pass is `Unresolved`.

#include <cstdint>
#include <string>
#include <vector>

#include "master/MasterVoxels.h"

namespace craft {

struct OrderedProblem {
  voxels::Grid grid;
  std::vector<std::uint8_t> solid;          // the product
  std::vector<std::uint8_t> blockedFirst;   // 1: the voxel's ray along the first direction meets the product (mold voxels only)
  std::vector<std::uint8_t> blockedSecond;  // likewise along the second
  int axis = 2;                              // the first direction is along this grid axis ...
  bool positive = true;                      // ... toward increasing index (true) or decreasing
  /// P7, as far as a voxel model can say it: the voxels that join the second half's pieces are chosen where a cube of 2r + 1 voxels fits inside the mold the second half may hold, and each joining
  /// voxel is given to it with its neighbours to r voxels, so that the bridge is at least that thick. 0: a path one voxel wide is enough (what the checker's P1 to P6 need).
  int thicknessVoxels = 0;
};

/// 1 where the exact ray from the voxel's centre (and from two points a hundredth of a voxel aside it) along `d` meets the surface, for the mold voxels of `solid`; 0 elsewhere.
std::vector<std::uint8_t> exactBlockedMask(const voxels::Grid& grid, const std::vector<std::uint8_t>& solid, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices,
                                           const std::array<double, 3>& d);

/// Labels: 0 solid, 1 half A (leaves first), 2 half B.
struct OrderedChecked {
  std::vector<std::string> violations;  // empty: P1 to P6 hold
  int piecesA = 0, piecesB = 0;
};
OrderedChecked checkOrderedPartition(const OrderedProblem& problem, const std::vector<std::uint8_t>& labels);

enum class OrderedVerdict { Feasible, Trapped, BNotConnectable, Unresolved };
struct OrderedResult {
  OrderedVerdict verdict = OrderedVerdict::Unresolved;
  std::vector<std::uint8_t> labels;  // set when Feasible
  std::size_t trapped = 0, bMin = 0, bMax = 0, a = 0, b = 0;
  int piecesBMin = 0, piecesBMax = 0, piecesAFirst = 0;
  int thinnestBridgeVoxels = 0;  // the thickness the bridge was made to have (the problem's `thicknessVoxels`)
  std::string reason;
};
OrderedResult searchOrderedPartition(const OrderedProblem& problem);

}  // namespace craft
