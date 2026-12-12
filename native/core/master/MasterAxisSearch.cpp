#include "master/MasterAxisSearch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <mutex>
#include <numeric>
#include <unordered_map>
#include <optional>
#include <thread>
#include <tuple>
#include "geometry/TriangleTree.h"
#include "geometry/GeometryTolerance.h"
#include "geometry/MeshAnalysis.h"
#include "geometry/SignedDistance.h"
#include "master/MasterCoverage.h"
#include "master/MasterGuard.h"
#include "master/MasterPlanning.h"
#include "master/MasterSplit.h"
#include "master/MeshRepair.h"

namespace craft::planner {

// The scan of a block of axes over the same triangles, triangles in chunks and the whole block run over each chunk, so that the triangle data (96 bytes a triangle) is read from memory
// once per block and not once per axis: one axis at a time was bound by memory (35 ns for 12 flops), the block by the arithmetic. Each axis's figures are the minimum and maximum of
// the same values as one axis alone gives, taken in the same order of triangles, so a block gives exactly what the axes would one by one.
void scanAxisBlock(const TriSet& t, const V3* axes, std::size_t count, double sine, double resolutionMm, AxisScan* out) {
  constexpr std::size_t kChunk = 256;  // 24 kB of triangles: stays in the first-level cache across the block
  const std::size_t tc = t.count();
  for (std::size_t k = 0; k < count; ++k) out[k] = AxisScan{};
  for (std::size_t begin = 0; begin < tc; begin += kChunk) {
    const std::size_t end = std::min(tc, begin + kChunk);
    for (std::size_t k = 0; k < count; ++k) {
      const V3& u = axes[k];
      double minProj = out[k].minProj, maxProj = out[k].maxProj, lower = out[k].lower, upper = out[k].upper;
      const double ux = u[0], uy = u[1], uz = u[2];
      const bool tolerant = resolutionMm > 0;
      for (std::size_t i = begin; i < end; ++i) {
        const double* v = &t.v[i * 9];
        const double* n = &t.n[3 * i];
        const double p0 = v[0] * ux + v[1] * uy + v[2] * uz;
        const double p1 = v[3] * ux + v[4] * uy + v[5] * uz;
        const double p2 = v[6] * ux + v[7] * uy + v[8] * uz;
        const double lo = p0 < p1 ? (p0 < p2 ? p0 : p2) : (p1 < p2 ? p1 : p2);
        const double hi = p0 > p1 ? (p0 > p2 ? p0 : p2) : (p1 > p2 ? p1 : p2);
        minProj = lo < minProj ? lo : minProj;
        maxProj = hi > maxProj ? hi : maxProj;
        const double nu = n[0] * ux + n[1] * uy + n[2] * uz;
        const double magnitude = nu < 0 ? -nu : nu;
        // a wall, parallel to the resolution of the input, counts as neither (no branch: both comparisons are made for every triangle and the figures chosen)
        const bool wall = tolerant && magnitude < 0.1 && (hi - lo) * magnitude <= resolutionMm;
        const bool down = !wall && nu < -sine;
        const bool up = !wall && !down && nu > sine;
        lower = down && hi > lower ? hi : lower;
        upper = up && lo < upper ? lo : upper;
      }
      out[k].minProj = minProj;
      out[k].maxProj = maxProj;
      out[k].lower = lower;
      out[k].upper = upper;
    }
  }
}

AxisScan scanAxis(const TriSet& t, const V3& u, double sine, double resolutionMm) {
  AxisScan s;
  scanAxisBlock(t, &u, 1, sine, resolutionMm, &s);
  return s;
}

PlanarAxisEvaluation evaluateFromScan(const AxisScan& s, const V3& u, double planeTol) {
  PlanarAxisEvaluation e;
  e.axis = toPoint(u);
  e.minProjectionMm = s.minProj;
  e.maxProjectionMm = s.maxProj;
  e.lowerMm = std::max(s.lower, s.minProj);
  e.upperMm = std::min(s.upper, s.maxProj);
  e.widthMm = e.upperMm - e.lowerMm;
  e.feasible = e.widthMm >= -planeTol;
  return e;
}

// --- candidate axes --------------------------------------------------------------------------------------------------------------------------

void addAxis(std::vector<V3>& axes, const V3& raw) {
  if (norm(raw) < 1e-12 || !std::isfinite(norm(raw))) return;
  const V3 u = unit(raw);
  for (const V3& a : axes)
    if (std::fabs(dot(a, u)) > 0.99966) return;  // within 1.5 degrees of an axis already listed (either sense)
  axes.push_back(u);
}

namespace {

/// Covariance of the vertex cloud.
std::array<double, 9> vertexCovariance(const std::vector<float>& positions) {
  std::array<double, 9> cov{};
  const std::size_t vc = positions.size() / 3;
  if (vc > 0) {
    V3 mean{0, 0, 0};
    for (std::size_t i = 0; i < vc; ++i)
      for (int a = 0; a < 3; ++a) mean[static_cast<std::size_t>(a)] += positions[3 * i + static_cast<std::size_t>(a)] / static_cast<double>(vc);
    for (std::size_t i = 0; i < vc; ++i) {
      const V3 d{positions[3 * i] - mean[0], positions[3 * i + 1] - mean[1], positions[3 * i + 2] - mean[2]};
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) cov[static_cast<std::size_t>(r * 3 + c)] += d[static_cast<std::size_t>(r)] * d[static_cast<std::size_t>(c)] / static_cast<double>(vc);
    }
  }
  return cov;
}

void addPrincipalAxes(std::vector<V3>& axes, const std::vector<float>& positions) {
  if (positions.size() < 3) return;
  for (const Point3& p : principalAxesOfCovariance(vertexCovariance(positions))) addAxis(axes, toV3(p));
}

/// Directions that a lot of the surface looks along, either sense, largest first, each with its share of the surface. A direction is a set of triangles whose normals agree to 1e-4 radian: a flat face
/// gives exactly its own normal, and the area is the area of the flat face, not of whatever curved surface happens to leave it at a few degrees.
///
/// The triangles are first sorted into cells 2 degrees wide (by the rounded components of the normal), only to keep the comparison local; within a cell the largest triangles seed the directions, and a
/// triangle joins the first direction whose seed it agrees with. A direction that was the mean of everything in its cell, as it once was, is not the normal of the face at the centre of it when
/// the cell also holds the curved surface that meets the face tangentially (a lens with a flat underside): the mean is a fraction of a degree off, and a seam along a direction that is off by more than 1e-5
/// is not a zero-draft seam at all. Directions in neighbouring cells that agree (one face's triangles are shared between cells by the noise of the coordinates when its normal lies on a cell edge, and a
/// normal with a z within the noise of zero is turned over by the fold) are then one again.
std::vector<std::pair<double, V3>> faceDirections(const TriSet& t) {
  constexpr double kSameDirection = 1.0 - 5e-9;  // cos(1e-4 rad)
  constexpr std::size_t kDirectionsPerCell = 16;  // bounds the work on a finely tessellated curve whose every triangle looks a little differently
  struct Piece {
    double area;
    V3 n;
  };
  double total = 0;
  std::map<std::tuple<int, int, int>, std::vector<Piece>> cells;
  for (std::size_t i = 0; i < t.count(); ++i) {
    V3 n{t.n[3 * i], t.n[3 * i + 1], t.n[3 * i + 2]};
    if (norm(n) == 0) continue;
    const V3 a{t.v[i * 9], t.v[i * 9 + 1], t.v[i * 9 + 2]}, b{t.v[i * 9 + 3], t.v[i * 9 + 4], t.v[i * 9 + 5]}, c{t.v[i * 9 + 6], t.v[i * 9 + 7], t.v[i * 9 + 8]};
    const double area = 0.5 * norm(cross(sub(b, a), sub(c, a)));
    if (n[2] < 0 || (n[2] == 0 && (n[1] < 0 || (n[1] == 0 && n[0] < 0)))) n = scaled(n, -1);
    const auto key = std::make_tuple(static_cast<int>(std::lround(n[0] * 30)), static_cast<int>(std::lround(n[1] * 30)), static_cast<int>(std::lround(n[2] * 30)));
    cells[key].push_back({area, n});
    total += area;
  }
  struct Direction {
    double area;
    V3 seed, sum;  // the largest triangle's normal, and the sum of normal x area of the triangles that agree with it
  };
  std::vector<Direction> found;
  for (auto& [key, pieces] : cells) {
    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& x, const Piece& y) { return x.area > y.area; });
    std::vector<Direction> here;
    for (const Piece& p : pieces) {
      Direction* home = nullptr;
      for (Direction& d : here)
        if (dot(d.seed, p.n) >= kSameDirection) {
          home = &d;
          break;
        }
      if (!home) {
        if (here.size() >= kDirectionsPerCell) continue;  // the smallest triangles of a cell that has no more room are left out
        here.push_back({0, p.n, {0, 0, 0}});
        home = &here.back();
      }
      home->area += p.area;
      for (std::size_t k = 0; k < 3; ++k) home->sum[k] += p.n[k] * p.area;
    }
    found.insert(found.end(), here.begin(), here.end());
  }
  std::stable_sort(found.begin(), found.end(), [](const Direction& x, const Direction& y) { return x.area > y.area; });
  std::vector<Direction> merged;
  for (const Direction& d : found) {
    Direction* home = nullptr;
    for (Direction& m : merged)
      if (std::fabs(dot(m.seed, d.seed)) >= kSameDirection) {
        home = &m;
        break;
      }
    if (!home) {
      merged.push_back(d);
      continue;
    }
    const double sign = dot(home->seed, d.seed) > 0 ? 1 : -1;
    home->area += d.area;
    for (std::size_t k = 0; k < 3; ++k) home->sum[k] += sign * d.sum[k];
  }
  std::stable_sort(merged.begin(), merged.end(), [](const Direction& x, const Direction& y) { return x.area > y.area; });
  std::vector<std::pair<double, V3>> ranked;
  for (const Direction& d : merged) ranked.emplace_back(total > 0 ? d.area / total : d.area, d.sum);
  return ranked;
}

}  // namespace

std::vector<V3> structuralAxes(const TriSet& t, const std::vector<float>& positions, double minFaceShare) {
  std::vector<V3> axes;
  const std::vector<std::pair<double, V3>> faces = faceDirections(t);
  for (std::size_t i = 0; i < faces.size() && i < 3 && faces[i].first >= minFaceShare; ++i) addAxis(axes, faces[i].second);
  addPrincipalAxes(axes, positions);
  return axes;
}

std::optional<std::pair<V3, V3>> symmetryRing(const std::vector<float>& positions, double tolerance) {
  if (positions.size() < 3) return std::nullopt;
  const std::array<double, 9> cov = vertexCovariance(positions);
  const auto axes = principalAxesOfCovariance(cov);
  std::array<V3, 3> u;
  std::array<double, 3> variance{};
  for (std::size_t k = 0; k < 3; ++k) {
    u[k] = unit(toV3(axes[k]));
    for (std::size_t r = 0; r < 3; ++r)
      for (std::size_t c = 0; c < 3; ++c) variance[k] += u[k][r] * cov[3 * r + c] * u[k][c];
  }
  for (std::size_t odd = 0; odd < 3; ++odd) {
    const std::size_t a = (odd + 1) % 3, b = (odd + 2) % 3;
    const double pair = std::max(variance[a], variance[b]);
    if (pair > 0 && std::fabs(variance[a] - variance[b]) <= tolerance * pair && std::fabs(variance[odd] - 0.5 * (variance[a] + variance[b])) > tolerance * pair)
      return std::make_pair(u[a], u[b]);
  }
  return std::nullopt;
}

std::vector<V3> candidateAxes(const TriSet& t, const std::vector<float>& positions) {
  std::vector<V3> axes;
  addAxis(axes, {0, 0, 1});
  addAxis(axes, {0, 1, 0});
  addAxis(axes, {1, 0, 0});

  // Dominant face normals: flat faces are the natural seam-parallel directions. They come before the principal axes: an axis within 1.5 degrees of one already in the list is not added, and where
  // the shape is square or round in plan the principal axes of the plane are arbitrary (a square plate turned 20 degrees gave them 0.4 degrees off the sides), so the exact normal of the side was
  // being dropped as a duplicate of an inexact principal axis, and with it the seam along it (zero draft needs an axis within 1e-5).
  const std::vector<std::pair<double, V3>> faces = faceDirections(t);
  for (std::size_t i = 0; i < faces.size() && i < 8; ++i) addAxis(axes, faces[i].second);
  addPrincipalAxes(axes, positions);

  // Fibonacci hemisphere.
  constexpr int kSphere = 320;
  for (int i = 0; i < kSphere; ++i) {
    const double z = 1.0 - 2.0 * (i + 0.5) / kSphere;
    if (z < 0) break;
    const double r = std::sqrt(std::max(0.0, 1 - z * z));
    const double phi = kPi * (3.0 - std::sqrt(5.0)) * i;
    addAxis(axes, {r * std::cos(phi), r * std::sin(phi), z});
  }
  return axes;
}

/// Pattern search around a promising axis: widen the seam interval by small rotations. Deterministic and bounded.
AxisCandidate refineAxis(const TriSet& t, AxisCandidate best, double sine, double planeTol) {
  double step = 3.0 * kPi / 180.0;
  int evaluations = 0;
  while (step > 0.04 * kPi / 180.0 && evaluations < 120) {
    const Frame f = frameForAxis(best.u);
    bool improved = false;
    for (int k = 0; k < 4 && evaluations < 120; ++k) {
      const double dx = (k == 0 ? step : k == 1 ? -step : 0), dy = (k == 2 ? step : k == 3 ? -step : 0);
      const V3 cand = unit({best.u[0] + f.row[0][0] * std::tan(dx) + f.row[1][0] * std::tan(dy), best.u[1] + f.row[0][1] * std::tan(dx) + f.row[1][1] * std::tan(dy),
                            best.u[2] + f.row[0][2] * std::tan(dx) + f.row[1][2] * std::tan(dy)});
      ++evaluations;
      const PlanarAxisEvaluation e = evaluateFromScan(scanAxis(t, cand, sine, planeTol), cand, planeTol);
      if (e.widthMm > best.e.widthMm + 1e-12) {
        best.u = cand;
        best.e = e;
        improved = true;
        break;
      }
    }
    if (!improved) step *= 0.5;
  }
  return best;
}

// --- flat seam search: where along each feasible axis ---------------------------------------------------------------------------------------------------

/// Length of the cut of the plane u . x = c through the surface, from the triangles' projections (3 per triangle, precomputed).
double partingLineLength(const TriSet& tris, const std::vector<double>& proj, double c) {
  double length = 0;
  for (std::size_t t = 0; t < tris.count(); ++t) {
    const double d[3] = {proj[3 * t] - c, proj[3 * t + 1] - c, proj[3 * t + 2] - c};
    if ((d[0] > 0 && d[1] > 0 && d[2] > 0) || (d[0] < 0 && d[1] < 0 && d[2] < 0)) continue;
    V3 pts[2];
    int found = 0;
    for (int e = 0; e < 3 && found < 2; ++e) {
      const int f = (e + 1) % 3;
      if ((d[e] > 0) == (d[f] > 0) && d[e] != 0 && d[f] != 0) continue;
      if (d[e] == d[f]) continue;
      const double s = d[e] / (d[e] - d[f]);
      if (s < 0 || s > 1) continue;
      for (int a = 0; a < 3; ++a)
        pts[found][static_cast<std::size_t>(a)] = tris.v[t * 9 + static_cast<std::size_t>(3 * e + a)] + s * (tris.v[t * 9 + static_cast<std::size_t>(3 * f + a)] - tris.v[t * 9 + static_cast<std::size_t>(3 * e + a)]);
      ++found;
    }
    if (found == 2) length += norm(sub(pts[0], pts[1]));
  }
  return length;
}

std::vector<SeamAxis> rankFlatSeams(const TriSet& tris, const std::vector<AxisCandidate>& feasible, const V3& centroid, std::size_t maxAxes, const MasterMoldEngineHooks& hooks) {
  std::vector<SeamAxis> axes;
  double lMax = 0;
  for (std::size_t i = 0; i < feasible.size() && axes.size() < maxAxes; ++i) {
    throwIfCancelled(hooks);
    const AxisCandidate& cand = feasible[i];
    SeamAxis a;
    a.axis = cand.u;
    a.order = cand.order;
    a.lo = cand.e.lowerMm;
    a.hi = cand.e.upperMm;
    a.mn = cand.e.minProjectionMm;
    a.mx = cand.e.maxProjectionMm;
    const double ext = a.mx - a.mn;
    if (!(ext > 0)) continue;
    // The halves are built around the working-mold envelope, not just the part, so a seam at the very end of the part still leaves material on both sides;
    // only an interval outside the part is empty. Whether the halves are valid is decided by building them.
    const double lo = std::clamp(a.lo, a.mn, a.mx), hi = std::clamp(std::max(a.lo, a.hi), a.mn, a.mx);  // the feasible interval clamped to the part's extent (it may start or end outside it)
    std::vector<double> proj(tris.count() * 3);
    for (std::size_t t = 0; t < tris.count(); ++t)
      for (std::size_t k = 0; k < 3; ++k) proj[3 * t + k] = tris.v[t * 9 + 3 * k] * cand.u[0] + tris.v[t * 9 + 3 * k + 1] * cand.u[1] + tris.v[t * 9 + 3 * k + 2] * cand.u[2];
    const double w = hi - lo;
    std::vector<double> coarse;
    if (w <= 0) {
      coarse.push_back(lo);
    } else {
      for (const double f : {0.1, 0.25, 0.4, 0.5, 0.6, 0.75, 0.9}) coarse.push_back(lo + f * w);
      // The offset that balances the halves by mass, kept inside the band the other offsets are drawn from. Clamped onto an end of the interval it lies in the plane of the face that ends the interval, where
      // the cut of the plane through the surface is that whole face's outline (160 mm for a cap whose cut elsewhere is 120): a seam length that is nothing about the seam, that sets the longest seam every other offset's
      // score is measured against, and that changes with the turn of the shape (a face tipped by a degree is cut by the plane in a line, not along its outline).
      coarse.push_back(std::clamp(dot(centroid, cand.u), lo + 0.1 * w, hi - 0.1 * w));
    }
    const auto measure = [&](double c) {
      SeamOffset s;
      s.offset = c;
      s.clearance = a.hi - a.lo > 0 ? std::min(c - a.lo, a.hi - c) / (0.5 * (a.hi - a.lo)) : 1.0;
      s.seamLength = partingLineLength(tris, proj, c);
      const double hA = a.mx - c, hB = c - a.mn;
      s.balance = std::max(hA, hB) > 0 ? std::min(hA, hB) / std::max(hA, hB) : 0.0;
      return s;
    };
    for (const double c : coarse) a.offsets.push_back(measure(c));
    if (w > 0) {  // refine around the best coarse offset (by clearance and balance alone: the seam term needs the global maximum), at half and quarter spacing
      const double spacing = 0.15 * w;
      double localMax = 0;
      for (const SeamOffset& s : a.offsets) localMax = std::max(localMax, s.seamLength);
      const auto local = [&](const SeamOffset& s) { return 0.45 * s.clearance + 0.35 * (localMax > 0 ? 1.0 - s.seamLength / localMax : 1.0) + 0.20 * s.balance; };
      std::size_t best = 0;
      for (std::size_t k = 1; k < a.offsets.size(); ++k)
        if (local(a.offsets[k]) > local(a.offsets[best])) best = k;
      const double centre = a.offsets[best].offset;
      for (const double d : {-0.5 * spacing, 0.5 * spacing, -0.25 * spacing, 0.25 * spacing}) {
        const double c = centre + d;
        if (c >= lo && c <= hi) a.offsets.push_back(measure(c));
      }
    }
    for (const SeamOffset& s : a.offsets) lMax = std::max(lMax, s.seamLength);
    axes.push_back(std::move(a));
  }
  for (SeamAxis& a : axes) {
    for (SeamOffset& s : a.offsets) {
      s.seamScore = lMax > 0 ? 1.0 - s.seamLength / lMax : 1.0;
      s.score = 0.45 * s.clearance + 0.35 * s.seamScore + 0.20 * s.balance;
    }
    std::stable_sort(a.offsets.begin(), a.offsets.end(), [](const SeamOffset& x, const SeamOffset& y) { return x.score > y.score; });
    // Distinct offsets only: two within 3 % of the interval are the same choice.
    std::vector<SeamOffset> distinct;
    for (const SeamOffset& s : a.offsets) {
      bool dup = false;
      for (const SeamOffset& d : distinct) dup = dup || std::fabs(d.offset - s.offset) <= 0.03 * std::max(1e-9, a.hi - a.lo);
      if (!dup) distinct.push_back(s);
    }
    a.offsets = std::move(distinct);
  }
  std::stable_sort(axes.begin(), axes.end(), [](const SeamAxis& x, const SeamAxis& y) { return x.offsets.front().score != y.offsets.front().score ? x.offsets.front().score > y.offsets.front().score : x.order < y.order; });
  return axes;
}

}  // namespace craft::planner

namespace craft {

using namespace planner;

PlanarAxisEvaluation evaluatePlanarAxis(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis, double slidingSine) {
  const TriSet t = buildTriSet(positions, indices);
  const V3 u = unit(toV3(axis));
  return evaluateFromScan(scanAxis(t, u, slidingSine, inputResolution(t)), u, inputResolution(t));
}

}  // namespace craft
