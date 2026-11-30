#pragma once

// Curved parting surfaces: a height field z = h(x, y) in the pull frame.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "master/PlannerCommon.h"

namespace craft::planner {

//
// With both halves translating along +-Z, a mold point can leave upward only if no part of the product lies above it in its column, and downward only if
// none lies below it. In a column the product meets (one interval [lo, hi]) that puts every mold point below lo in half B and every point above hi in
// half A, so a seam is admissible exactly when lo <= h <= hi in each such column; outside the product's footprint h is free. A column holding two
// intervals has mold between them that can go neither way, and shows up here as an empty interval. The bounds come straight from the faces: a face
// looking down (outward normal -Z) is the bottom of an interval, so h must be at or above it over its whole footprint; a face looking up is a top, so h must
// be at or below it. The grid is conservative: each vertex must satisfy every face that touches the cells around it, evaluated exactly over the clipped
// footprint, so the piecewise-linear h cannot dip through a face between vertices.
struct HeightField {
  int nx = 0, ny = 0;  // cells
  double x0 = 0, y0 = 0, dx = 1, dy = 1;
  std::vector<double> h;  // (nx + 1) * (ny + 1), index j * (nx + 1) + i
  double hMin = 0, hMax = 0, hMean = 0;
  double minClearanceMm = kInf;  // smallest distance, over the grid vertices, from the seam to a face that bounds its column (down-facing below it, up-facing above it)
  int touchingVertices = 0;      // grid vertices whose seam lies within 1e-6 mm of such a face (a seam tangent to a face of the product)
  // Adaptive field (a balanced quadtree, each leaf a fan from its centre): the vertices and triangles are kept explicitly; nx, ny, dx, dy, x0, y0 describe the base grid (the domain).
  bool adaptive = false;
  std::vector<double> vx, vy, vh;
  std::vector<std::uint32_t> tri, ring;  // triangles counter-clockwise from above; the domain boundary, counter-clockwise, hanging nodes included
  int leafCount = 0;
  double finestCellMm = 0;       // edge of the smallest leaf (the larger of its two sides)
  double residualGapMm = 0;      // worst column left unsatisfied (<= the thin-column tolerance): the seam cuts through the product's surface by up to half of it there
  int residualVertices = 0;      // vertices with a positive residual gap
  double at(int i, int j) const { return h[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx + 1) + static_cast<std::size_t>(i)]; }
  double xAt(int i) const { return x0 + dx * i; }
  double yAt(int j) const { return y0 + dy * j; }
};

struct PullTriangles {
  std::vector<double> v;  // 9 per triangle, pull frame
  std::vector<double> n;  // 3 per triangle, unit, (0,0,0) when degenerate
  Bounds3 bounds;
  std::size_t count() const { return n.size() / 3; }
};

struct HeightFieldAttempt {
  std::shared_ptr<const HeightField> field;
  std::string why;          // when there is none: the worst unsatisfiable vertex
  double worstGapMm = 0;    // lower bound minus upper bound at that vertex
  int badVertices = 0;
};

PullTriangles pullTriangles(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Frame& frame);
HeightFieldAttempt solveHeightField(const PullTriangles& tris, const Bounds3& domain, int cells, double sine, double tolMm, const MasterMoldEngineHooks& hooks);
HeightFieldAttempt solveAdaptiveHeightField(const PullTriangles& tris, const Bounds3& domain, int baseCells, int maxLevel, double sine, double thinTolMm, const MasterMoldEngineHooks& hooks, bool stallCheck = true);
std::pair<double, double> heightRange(const HeightField& f, double x, double y, double radius);
MeshPayload heightFieldBody(const HeightField& f, double zBottom);

}  // namespace craft::planner
