#include "master/MasterSeamField.h"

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

namespace {

thread_local SeamFieldTrace* gTrace = nullptr;
using TraceClock = std::chrono::steady_clock;
double secondsSince(TraceClock::time_point t) { return std::chrono::duration<double>(TraceClock::now() - t).count(); }

}  // namespace

SeamFieldTraceScope::SeamFieldTraceScope(SeamFieldTrace& trace) : previous_(gTrace) { gTrace = &trace; }
SeamFieldTraceScope::~SeamFieldTraceScope() { gTrace = previous_; }

// --- curved seam: a height field z = h(x, y) in the pull frame ----------------------------------------------------------------------------------------

PullTriangles pullTriangles(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Frame& frame) {
  const auto traceStart = TraceClock::now();
  PullTriangles t;
  const std::size_t tc = indices.size() / 3;
  t.v.resize(tc * 9);
  t.n.assign(tc * 3, 0.0);
  t.bounds = {{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}};
  for (std::size_t i = 0; i < tc; ++i) {
    V3 p[3];
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = indices[3 * i + static_cast<std::size_t>(k)];
      p[k] = frame.apply({positions[3 * vi], positions[3 * vi + 1], positions[3 * vi + 2]});
      for (int a = 0; a < 3; ++a) {
        t.v[i * 9 + static_cast<std::size_t>(3 * k + a)] = p[k][static_cast<std::size_t>(a)];
        t.bounds.min[a] = std::min(t.bounds.min[a], p[k][static_cast<std::size_t>(a)]);
        t.bounds.max[a] = std::max(t.bounds.max[a], p[k][static_cast<std::size_t>(a)]);
      }
    }
    const V3 c = cross(sub(p[1], p[0]), sub(p[2], p[0]));
    const double len = norm(c);
    if (len > 0 && std::isfinite(len)) {
      t.n[3 * i] = c[0] / len;
      t.n[3 * i + 1] = c[1] / len;
      t.n[3 * i + 2] = c[2] / len;
    }
  }
  if (gTrace) {
    ++gTrace->projections;
    gTrace->trianglesProjected += tc;
    gTrace->projectSeconds += secondsSince(traceStart);
  }
  return t;
}

using P2 = std::array<double, 2>;

/// A triangle cut by the four sides of a column's box. Fixed capacity: the seam solvers build millions of these, and a heap polygon was most of their time.
/// (A convex clip adds at most one corner; the room is for a rounding that makes a nearly degenerate polygon cross a side more than twice.)
struct ClipPoly {
  std::array<P2, 48> p;
  std::size_t n = 0;
  std::size_t size() const { return n; }
  const P2* begin() const { return p.data(); }
  const P2* end() const { return p.data() + n; }
  void assignTriangle(const double* v) {  // the footprint of a triangle stored as 9 doubles
    p[0] = {v[0], v[1]};
    p[1] = {v[3], v[4]};
    p[2] = {v[6], v[7]};
    n = 3;
  }
};

/// Keeps the part of a convex polygon with coordinate `axis` on the kept side of `bound` (Sutherland-Hodgman, one edge).
void clipEdge(ClipPoly& poly, std::size_t axis, double bound, bool keepGreater) {
  const auto inside = [&](const P2& q) { return keepGreater ? q[axis] >= bound : q[axis] <= bound; };
  std::size_t first = 0;
  while (first < poly.n && inside(poly.p[first])) ++first;
  if (first == poly.n) return;  // wholly inside: unchanged
  ClipPoly out;
  for (std::size_t i = 0; i < poly.n; ++i) {
    const P2& a = poly.p[i];
    const P2& b = poly.p[(i + 1) % poly.n];
    const bool ia = inside(a), ib = inside(b);
    if (ia && out.n < out.p.size()) out.p[out.n++] = a;
    if (ia != ib && out.n < out.p.size()) {
      const double t = (bound - a[axis]) / (b[axis] - a[axis]);
      out.p[out.n++] = {a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])};
    }
  }
  std::copy(out.begin(), out.end(), poly.p.begin());
  poly.n = out.n;
}

double polygonArea(const ClipPoly& p) {
  double a = 0;
  for (std::size_t i = 0; i < p.n; ++i) {
    const P2& u = p.p[i];
    const P2& v = p.p[(i + 1) % p.n];
    a += u[0] * v[1] - v[0] * u[1];
  }
  return std::fabs(a) / 2;
}

HeightFieldAttempt solveHeightField(const PullTriangles& tris, const Bounds3& domain, int cells, double sine, double tolMm, const MasterMoldEngineHooks& hooks) {
  HeightFieldAttempt result;
  const auto traceStart = TraceClock::now();
  std::uint64_t trUsed = 0, trClips = 0, trEmpty = 0, trSweeps = 0, trVertices = 0;
  double trBounds = 0, trRelax = 0;
  struct Flush {
    SeamFieldTrace* t;
    const HeightFieldAttempt& r;
    std::uint64_t &used, &clips, &empty, &sweeps, &vertices;
    double &bounds, &relax;
    TraceClock::time_point start;
    ~Flush() {
      if (!t) return;
      ++t->uniformCalls;
      if (r.badVertices > 0) ++t->uniformFailed;  // (the result may have been moved out by now: the count of bad vertices is what says it failed)
      t->uniformVertices += vertices;
      t->uniformTrianglesUsed += used;
      t->uniformCellClips += clips;
      t->uniformClipsEmpty += empty;
      t->uniformRelaxSweeps += sweeps;
      t->uniformBoundsSeconds += bounds;
      t->uniformRelaxSeconds += relax;
      t->uniformSeconds += secondsSince(start);
    }
  } flush{gTrace, result, trUsed, trClips, trEmpty, trSweeps, trVertices, trBounds, trRelax, traceStart};
  auto f = std::make_shared<HeightField>();
  const double w = domain.max.x - domain.min.x, d = domain.max.y - domain.min.y;
  const double cell = std::max(w, d) / cells;
  f->nx = std::max(1, static_cast<int>(std::ceil(w / cell)));
  f->ny = std::max(1, static_cast<int>(std::ceil(d / cell)));
  f->dx = w / f->nx;
  f->dy = d / f->ny;
  f->x0 = domain.min.x;
  f->y0 = domain.min.y;
  const std::size_t nv = static_cast<std::size_t>(f->nx + 1) * static_cast<std::size_t>(f->ny + 1);
  trVertices = nv;
  std::vector<double> lower(nv, -kInf), upper(nv, kInf);
  const auto idx = [&](int i, int j) { return static_cast<std::size_t>(j) * static_cast<std::size_t>(f->nx + 1) + static_cast<std::size_t>(i); };

  ClipPoly poly;
  const auto boundsStart = TraceClock::now();
  for (std::size_t t = 0; t < tris.count(); ++t) {
    if ((t & 0x3FFF) == 0) throwIfCancelled(hooks);
    const double nx = tris.n[3 * t], ny = tris.n[3 * t + 1], nz = tris.n[3 * t + 2];
    if (std::fabs(nz) <= sine) continue;  // a vertical face is never the top or the bottom of a column interval
    ++trUsed;
    const double* p = &tris.v[t * 9];
    const double minx = std::min({p[0], p[3], p[6]}), maxx = std::max({p[0], p[3], p[6]});
    const double miny = std::min({p[1], p[4], p[7]}), maxy = std::max({p[1], p[4], p[7]});
    const int iLo = std::max(0, static_cast<int>(std::ceil((minx - f->x0) / f->dx)) - 1), iHi = std::min(f->nx, static_cast<int>(std::floor((maxx - f->x0) / f->dx)) + 1);
    const int jLo = std::max(0, static_cast<int>(std::ceil((miny - f->y0) / f->dy)) - 1), jHi = std::min(f->ny, static_cast<int>(std::floor((maxy - f->y0) / f->dy)) + 1);
    const bool bottom = nz < 0;
    for (int j = jLo; j <= jHi; ++j)
      for (int i = iLo; i <= iHi; ++i) {
        ++trClips;
        poly.assignTriangle(p);
        clipEdge(poly, 0, f->xAt(i) - f->dx, true);
        clipEdge(poly, 0, f->xAt(i) + f->dx, false);
        if (poly.size() < 3) { ++trEmpty; continue; }
        clipEdge(poly, 1, f->yAt(j) - f->dy, true);
        clipEdge(poly, 1, f->yAt(j) + f->dy, false);
        if (poly.size() < 3 || polygonArea(poly) < 1e-9 * f->dx * f->dy) { ++trEmpty; continue; }  // a touch along an edge constrains no column
        double zExtreme = bottom ? -kInf : kInf;
        for (const P2& q : poly) {
          const double z = p[2] - (nx * (q[0] - p[0]) + ny * (q[1] - p[1])) / nz;
          zExtreme = bottom ? std::max(zExtreme, z) : std::min(zExtreme, z);
        }
        if (bottom) lower[idx(i, j)] = std::max(lower[idx(i, j)], zExtreme);
        else upper[idx(i, j)] = std::min(upper[idx(i, j)], zExtreme);
      }
  }

  trBounds = secondsSince(boundsStart);
  int worstI = 0, worstJ = 0;
  for (int j = 0; j <= f->ny; ++j)
    for (int i = 0; i <= f->nx; ++i) {
      const double gap = lower[idx(i, j)] - upper[idx(i, j)];
      if (gap > tolMm) {
        ++result.badVertices;
        if (gap > result.worstGapMm) { result.worstGapMm = gap; worstI = i; worstJ = j; }
      }
    }
  if (result.badVertices > 0) {
    result.why = std::to_string(result.badVertices) + " of " + std::to_string(nv) + " seam vertices (worst near x " + fmt(f->xAt(worstI)) + ", y " + fmt(f->yAt(worstJ)) +
                 ") must lie above a face that opens downward and below one that opens upward, by " + fmt(result.worstGapMm) + " mm: a column holds mold that can leave neither way.";
    return result;
  }

  // Smoothest seam inside the bounds: relax toward the neighbours' mean and clamp, so the seam is as flat as the product allows.
  const double kMargin = 0.2;
  std::vector<double> lo(nv), hi(nv), h(nv);
  double sum = 0;
  int finite = 0;
  for (std::size_t v = 0; v < nv; ++v) {
    const double L = lower[v], U = upper[v];
    const double m = std::isfinite(L) && std::isfinite(U) ? std::min(kMargin, 0.1 * std::max(0.0, U - L)) : kMargin;
    lo[v] = std::isfinite(L) ? L + m : -kInf;
    hi[v] = std::isfinite(U) ? U - m : kInf;
    if (lo[v] > hi[v]) lo[v] = hi[v] = 0.5 * (L + U);
    if (std::isfinite(lo[v]) && std::isfinite(hi[v])) { sum += 0.5 * (lo[v] + hi[v]); ++finite; }
    else if (std::isfinite(lo[v])) { sum += lo[v]; ++finite; }
    else if (std::isfinite(hi[v])) { sum += hi[v]; ++finite; }
  }
  const double seedValue = finite > 0 ? sum / finite : 0.5 * (tris.bounds.min.z + tris.bounds.max.z);
  for (std::size_t v = 0; v < nv; ++v) h[v] = std::clamp(seedValue, lo[v], hi[v]);
  const auto relaxStart = TraceClock::now();
  for (int sweep = 0; sweep < 400; ++sweep) {
    if ((sweep & 15) == 0) throwIfCancelled(hooks);
    ++trSweeps;
    double change = 0;
    for (int j = 0; j <= f->ny; ++j)
      for (int i = 0; i <= f->nx; ++i) {
        double s = 0;
        int n = 0;
        if (i > 0) { s += h[idx(i - 1, j)]; ++n; }
        if (i < f->nx) { s += h[idx(i + 1, j)]; ++n; }
        if (j > 0) { s += h[idx(i, j - 1)]; ++n; }
        if (j < f->ny) { s += h[idx(i, j + 1)]; ++n; }
        const std::size_t v = idx(i, j);
        const double next = std::clamp(s / n, lo[v], hi[v]);
        change = std::max(change, std::fabs(next - h[v]));
        h[v] = next;
      }
    if (change < 1e-7) break;
  }
  trRelax = secondsSince(relaxStart);
  f->h = std::move(h);
  f->hMin = *std::min_element(f->h.begin(), f->h.end());
  f->hMax = *std::max_element(f->h.begin(), f->h.end());
  f->hMean = std::accumulate(f->h.begin(), f->h.end(), 0.0) / static_cast<double>(nv);
  for (std::size_t v = 0; v < nv; ++v) {  // how close the finished seam comes to the faces that bound each column
    double clearance = kInf;
    if (std::isfinite(lower[v])) clearance = std::min(clearance, f->h[v] - lower[v]);
    if (std::isfinite(upper[v])) clearance = std::min(clearance, upper[v] - f->h[v]);
    f->minClearanceMm = std::min(f->minClearanceMm, clearance);
    if (clearance < 1e-6) ++f->touchingVertices;
  }
  result.field = std::move(f);
  return result;
}

/// The same seam problem on a balanced quadtree. A leaf is a square of the base grid halved `level` times; its triangles are a fan from its centre over its corners and
/// the midpoints of those edges that a finer neighbour subdivides, so the surface is conforming with no constraint on the hanging nodes. A vertex is bounded by the faces
/// within the largest leaf it belongs to (the argument of the uniform solver: every point of a triangle is within that box of every one of its vertices, so a convex
/// combination of vertex values that clear their bounds clears the faces). Leaves around vertices whose column is unsatisfiable by more than `thinTolMm` are split
/// until the gap falls under it. A gap that does not shrink by a quarter per level is a real undercut, not a thin column, and the search stops there.
HeightFieldAttempt solveAdaptiveHeightField(const PullTriangles& tris, const Bounds3& domain, int baseCells, int maxLevel, double sine, double thinTolMm, const MasterMoldEngineHooks& hooks, bool stallCheck) {
  HeightFieldAttempt result;
  const auto traceStart = TraceClock::now();
  std::uint64_t trIterations = 0, trVertexRounds = 0, trVisits = 0, trClips = 0, trSweeps = 0, trLeavesLast = 0, trLeavesMax = 0;
  double trBounds = 0, trStructure = 0, trRelax = 0;
  struct Flush {
    SeamFieldTrace* t;
    const HeightFieldAttempt& r;
    std::uint64_t &iterations, &vertexRounds, &visits, &clips, &sweeps, &leavesLast, &leavesMax;
    double &bounds, &structure, &relax;
    TraceClock::time_point start;
    ~Flush() {
      if (!t) return;
      ++t->adaptiveCalls;
      if (r.badVertices > 0) ++t->adaptiveFailed;
      t->adaptiveIterations += iterations;
      t->adaptiveVertexRounds += vertexRounds;
      t->adaptiveTriangleVisits += visits;
      t->adaptiveClips += clips;
      t->adaptiveRelaxSweeps += sweeps;
      t->adaptiveLeavesLast += leavesLast;
      t->adaptiveLeavesMax = std::max(t->adaptiveLeavesMax, leavesMax);
      t->adaptiveBoundsSeconds += bounds;
      t->adaptiveStructureSeconds += structure;
      t->adaptiveRelaxSeconds += relax;
      t->adaptiveSeconds += secondsSince(start);
    }
  } flush{gTrace, result, trIterations, trVertexRounds, trVisits, trClips, trSweeps, trLeavesLast, trLeavesMax, trBounds, trStructure, trRelax, traceStart};
  auto f = std::make_shared<HeightField>();
  const double w = domain.max.x - domain.min.x, d = domain.max.y - domain.min.y;
  const double cell = std::max(w, d) / baseCells;
  f->nx = std::max(1, static_cast<int>(std::ceil(w / cell)));
  f->ny = std::max(1, static_cast<int>(std::ceil(d / cell)));
  f->dx = w / f->nx;
  f->dy = d / f->ny;
  f->x0 = domain.min.x;
  f->y0 = domain.min.y;
  f->adaptive = true;
  using I64 = std::int64_t;
  const I64 fin = I64{1} << maxLevel;
  const double ux = f->dx / (2.0 * static_cast<double>(fin)), uy = f->dy / (2.0 * static_cast<double>(fin));  // one coordinate unit: half a finest cell
  const I64 maxX = 2 * fin * f->nx, maxY = 2 * fin * f->ny;
  const auto key = [](I64 x, I64 y) { return (static_cast<std::uint64_t>(x) << 32) | static_cast<std::uint64_t>(y); };
  const auto sizeOf = [&](int level) { return I64{2} << (maxLevel - level); };

  std::unordered_map<std::uint64_t, int> leaf;  // lower-left corner -> level
  for (int j = 0; j < f->ny; ++j)
    for (int i = 0; i < f->nx; ++i) leaf[key(2 * fin * i, 2 * fin * j)] = 0;
  const auto leafAt = [&](I64 px, I64 py) -> std::pair<std::uint64_t, int> {  // the leaf holding a point of the domain
    for (int l = 0; l <= maxLevel; ++l) {
      const I64 s = sizeOf(l);
      const std::uint64_t k = key(px / s * s, py / s * s);
      const auto it = leaf.find(k);
      if (it != leaf.end() && it->second == l) return {k, l};
    }
    return {0, -1};
  };

  std::vector<std::vector<std::uint32_t>> bucket(static_cast<std::size_t>(f->nx) * static_cast<std::size_t>(f->ny));
  for (std::size_t t = 0; t < tris.count(); ++t) {
    if (std::fabs(tris.n[3 * t + 2]) <= sine) continue;
    const double* p = &tris.v[t * 9];
    const int i0 = std::clamp(static_cast<int>(std::floor((std::min({p[0], p[3], p[6]}) - f->x0) / f->dx)), 0, f->nx - 1), i1 = std::clamp(static_cast<int>(std::floor((std::max({p[0], p[3], p[6]}) - f->x0) / f->dx)), 0, f->nx - 1);
    const int j0 = std::clamp(static_cast<int>(std::floor((std::min({p[1], p[4], p[7]}) - f->y0) / f->dy)), 0, f->ny - 1), j1 = std::clamp(static_cast<int>(std::floor((std::max({p[1], p[4], p[7]}) - f->y0) / f->dy)), 0, f->ny - 1);
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) bucket[static_cast<std::size_t>(j) * static_cast<std::size_t>(f->nx) + static_cast<std::size_t>(i)].push_back(static_cast<std::uint32_t>(t));
  }

  std::vector<I64> VX, VY, vS;
  std::vector<std::uint32_t> triIdx;
  std::vector<double> lower, upper;
  std::vector<std::uint32_t> lowerFace, upperFace;  // the face that set each bound (for the account of the worst vertex)
  std::unordered_map<std::uint64_t, std::uint32_t> vid;
  std::vector<std::uint32_t> seen(tris.count(), 0);
  ClipPoly poly;
  double prevWorst = kInf;
  constexpr std::size_t kMaxLeaves = 150000;

  for (int iter = 0;; ++iter) {
    throwIfCancelled(hooks);
    const auto structureStart = TraceClock::now();
    ++trIterations;
    trLeavesLast = leaf.size();
    trLeavesMax = std::max<std::uint64_t>(trLeavesMax, leaf.size());
    // vertices and triangles
    std::vector<std::pair<std::uint64_t, int>> leaves(leaf.begin(), leaf.end());
    std::sort(leaves.begin(), leaves.end());
    vid.clear(); VX.clear(); VY.clear(); vS.clear(); triIdx.clear();
    const auto vertexOf = [&](I64 x, I64 y) {
      const auto [it, inserted] = vid.emplace(key(x, y), static_cast<std::uint32_t>(VX.size()));
      if (inserted) { VX.push_back(x); VY.push_back(y); vS.push_back(0); }
      return it->second;
    };
    for (const auto& [k, lv] : leaves) {
      const I64 x = static_cast<I64>(k >> 32), y = static_cast<I64>(k & 0xFFFFFFFFu), s = sizeOf(lv);
      vertexOf(x, y); vertexOf(x + s, y); vertexOf(x + s, y + s); vertexOf(x, y + s);
    }
    for (const auto& [k, lv] : leaves) {
      const I64 x = static_cast<I64>(k >> 32), y = static_cast<I64>(k & 0xFFFFFFFFu), s = sizeOf(lv);
      const I64 cx[4] = {x, x + s, x + s, x}, cy[4] = {y, y, y + s, y + s};
      std::vector<std::uint32_t> ringV;
      for (int e = 0; e < 4; ++e) {
        ringV.push_back(vid.at(key(cx[e], cy[e])));
        const int n = (e + 1) % 4;
        const auto mid = vid.find(key((cx[e] + cx[n]) / 2, (cy[e] + cy[n]) / 2));  // present when a finer neighbour subdivides this edge
        if (mid != vid.end()) ringV.push_back(mid->second);
      }
      const std::uint32_t centre = vertexOf(x + s / 2, y + s / 2);
      for (const std::uint32_t v : ringV) vS[v] = std::max(vS[v], s);
      vS[centre] = std::max(vS[centre], s);
      for (std::size_t a = 0; a < ringV.size(); ++a) triIdx.insert(triIdx.end(), {centre, ringV[a], ringV[(a + 1) % ringV.size()]});
    }

    trStructure += secondsSince(structureStart);
    // bounds of every column
    const auto roundBoundsStart = TraceClock::now();
    const std::size_t nv = VX.size();
    trVertexRounds += nv;
    lower.assign(nv, -kInf);
    upper.assign(nv, kInf);
    lowerFace.assign(nv, 0xFFFFFFFFu);
    upperFace.assign(nv, 0xFFFFFFFFu);
    for (std::size_t v = 0; v < nv; ++v) {
      if ((v & 0x3FF) == 0) throwIfCancelled(hooks);
      const double px = f->x0 + static_cast<double>(VX[v]) * ux, py = f->y0 + static_cast<double>(VY[v]) * uy, hx = static_cast<double>(vS[v]) * ux, hy = static_cast<double>(vS[v]) * uy;
      const int i0 = std::clamp(static_cast<int>(std::floor((px - hx - f->x0) / f->dx)), 0, f->nx - 1), i1 = std::clamp(static_cast<int>(std::floor((px + hx - f->x0) / f->dx)), 0, f->nx - 1);
      const int j0 = std::clamp(static_cast<int>(std::floor((py - hy - f->y0) / f->dy)), 0, f->ny - 1), j1 = std::clamp(static_cast<int>(std::floor((py + hy - f->y0) / f->dy)), 0, f->ny - 1);
      const std::uint32_t stamp = static_cast<std::uint32_t>(v) + 1;
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i)
          for (const std::uint32_t t : bucket[static_cast<std::size_t>(j) * static_cast<std::size_t>(f->nx) + static_cast<std::size_t>(i)]) {
            if (seen[t] == stamp) continue;
            seen[t] = stamp;
            ++trVisits;
            const double* p = &tris.v[static_cast<std::size_t>(t) * 9];
            if (std::max({p[0], p[3], p[6]}) < px - hx || std::min({p[0], p[3], p[6]}) > px + hx || std::max({p[1], p[4], p[7]}) < py - hy || std::min({p[1], p[4], p[7]}) > py + hy) continue;
            ++trClips;
            poly.assignTriangle(p);
            clipEdge(poly, 0, px - hx, true);
            clipEdge(poly, 0, px + hx, false);
            if (poly.size() < 3) continue;
            clipEdge(poly, 1, py - hy, true);
            clipEdge(poly, 1, py + hy, false);
            if (poly.size() < 3 || polygonArea(poly) < 1e-9 * hx * hy) continue;
            const double nx = tris.n[3 * t], ny = tris.n[3 * t + 1], nz = tris.n[3 * t + 2];
            const bool bottom = nz < 0;
            double zExtreme = bottom ? -kInf : kInf;
            for (const P2& q : poly) {
              const double z = p[2] - (nx * (q[0] - p[0]) + ny * (q[1] - p[1])) / nz;
              zExtreme = bottom ? std::max(zExtreme, z) : std::min(zExtreme, z);
            }
            if (bottom) { if (zExtreme > lower[v]) { lower[v] = zExtreme; lowerFace[v] = t; } }
            else if (zExtreme < upper[v]) { upper[v] = zExtreme; upperFace[v] = t; }
          }
    }
    trBounds += secondsSince(roundBoundsStart);
    double worst = 0;
    std::size_t worstVertex = 0;
    int bad = 0;
    std::vector<std::uint32_t> badList;
    for (std::size_t v = 0; v < nv; ++v) {
      const double gap = lower[v] - upper[v];
      if (gap > thinTolMm) {
        ++bad;
        badList.push_back(static_cast<std::uint32_t>(v));
        if (gap > worst) { worst = gap; worstVertex = v; }
      }
    }
    result.badVertices = bad;
    result.worstGapMm = worst;
    if (bad == 0) break;
    const auto fail = [&](const std::string& reason) {
      const auto faceText = [&](std::uint32_t t) {  // the face's corners (pull frame), its z-normal and its footprint size
        if (t == 0xFFFFFFFFu) return std::string("none");
        const double* q = &tris.v[static_cast<std::size_t>(t) * 9];
        return "[(" + fmt(q[0]) + "," + fmt(q[1]) + "," + fmt(q[2]) + ") (" + fmt(q[3]) + "," + fmt(q[4]) + "," + fmt(q[5]) + ") (" + fmt(q[6]) + "," + fmt(q[7]) + "," + fmt(q[8]) + ")] nz " + fmt(tris.n[3 * t + 2]);
      };
      std::string where;
      if (bad > 0) where = "; worst at (" + fmt(f->x0 + static_cast<double>(VX[worstVertex]) * ux) + ", " + fmt(f->y0 + static_cast<double>(VY[worstVertex]) * uy) + "), box half-width " + fmt(static_cast<double>(vS[worstVertex]) * ux) +
                           " mm: bottom face at z " + fmt(lower[worstVertex]) + " " + faceText(lowerFace[worstVertex]) + " above top face at z " + fmt(upper[worstVertex]) + " " + faceText(upperFace[worstVertex]);
      result.why = std::to_string(bad) + " of " + std::to_string(nv) + " seam vertices stay unsatisfiable by up to " + fmt(worst) + " mm after refining the seam grid " + std::to_string(iter) +
                   " time(s) (" + reason + ")" + where + ": a column holds mold that can leave neither way.";
      return result;
    };
    if (stallCheck && iter > 0 && worst > 2 * thinTolMm && worst > 0.75 * prevWorst) return fail("the gap does not shrink with the cell size, so it is an undercut, not a thin column");
    prevWorst = worst;
    if (iter >= maxLevel) {  // the finest cell is as close as the grid gets: a residual up to twice the target is accepted (and reported), anything more is not
      if (worst <= 2 * thinTolMm) break;
      return fail("the finest level is reached");
    }
    // split the leaves around the unsatisfiable vertices
    std::vector<std::uint64_t> split;
    for (const std::uint32_t v : badList)
      for (int dxu = -1; dxu <= 1; dxu += 2)
        for (int dyu = -1; dyu <= 1; dyu += 2) {
          const I64 qx = VX[v] + dxu, qy = VY[v] + dyu;
          if (qx < 0 || qy < 0 || qx >= maxX || qy >= maxY) continue;
          const auto [k, lv] = leafAt(qx, qy);
          if (lv >= 0 && lv < maxLevel) split.push_back(k);
        }
    std::sort(split.begin(), split.end());
    split.erase(std::unique(split.begin(), split.end()), split.end());
    if (split.empty()) return fail("no leaf left to split");
    const auto splitLeaf = [&](std::uint64_t k) {
      const auto it = leaf.find(k);
      if (it == leaf.end() || it->second >= maxLevel) return false;
      const int lv = it->second;
      const I64 x = static_cast<I64>(k >> 32), y = static_cast<I64>(k & 0xFFFFFFFFu), h = sizeOf(lv) / 2;
      leaf.erase(it);
      for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b) leaf[key(x + a * h, y + b * h)] = lv + 1;
      return true;
    };
    for (const std::uint64_t k : split) splitLeaf(k);
    for (bool changed = true; changed;) {  // 2:1 balance: no leaf has a neighbour more than one level coarser
      changed = false;
      std::vector<std::pair<std::uint64_t, int>> now(leaf.begin(), leaf.end());
      for (const auto& [k, lv] : now) {
        if (leaf.find(k) == leaf.end() || leaf.at(k) != lv) continue;  // split meanwhile
        const I64 x = static_cast<I64>(k >> 32), y = static_cast<I64>(k & 0xFFFFFFFFu), s = sizeOf(lv);
        const I64 probes[4][2] = {{x - 1, y + s / 2}, {x + s, y + s / 2}, {x + s / 2, y - 1}, {x + s / 2, y + s}};
        for (const auto& pr : probes) {
          if (pr[0] < 0 || pr[1] < 0 || pr[0] >= maxX || pr[1] >= maxY) continue;
          const auto [nk, nl] = leafAt(pr[0], pr[1]);
          if (nl >= 0 && nl < lv - 1 && splitLeaf(nk)) changed = true;
        }
      }
    }
    if (leaf.size() > kMaxLeaves) return fail("the leaf budget is spent");
  }

  // The seam: as flat as the bounds allow, relaxed toward the neighbours' mean over the triangulation and clamped.
  const std::size_t nv = VX.size();
  const double kMargin = 0.2;
  std::vector<double> lo(nv), hi(nv), h(nv);
  double sum = 0;
  int finite = 0;
  for (std::size_t v = 0; v < nv; ++v) {
    const double L = lower[v], U = upper[v];
    const double m = std::isfinite(L) && std::isfinite(U) ? std::min(kMargin, 0.1 * std::max(0.0, U - L)) : kMargin;
    lo[v] = std::isfinite(L) ? L + m : -kInf;
    hi[v] = std::isfinite(U) ? U - m : kInf;
    if (lo[v] > hi[v]) lo[v] = hi[v] = 0.5 * (L + U);
    if (std::isfinite(lo[v]) && std::isfinite(hi[v])) { sum += 0.5 * (lo[v] + hi[v]); ++finite; }
    else if (std::isfinite(lo[v])) { sum += lo[v]; ++finite; }
    else if (std::isfinite(hi[v])) { sum += hi[v]; ++finite; }
  }
  const double seedValue = finite > 0 ? sum / finite : 0.5 * (tris.bounds.min.z + tris.bounds.max.z);
  for (std::size_t v = 0; v < nv; ++v) h[v] = std::clamp(seedValue, lo[v], hi[v]);
  const auto adaptiveRelaxStart = TraceClock::now();
  std::vector<std::vector<std::uint32_t>> adj(nv);
  for (std::size_t t = 0; t + 2 < triIdx.size(); t += 3)
    for (int e = 0; e < 3; ++e) {
      const std::uint32_t a = triIdx[t + static_cast<std::size_t>(e)], b = triIdx[t + static_cast<std::size_t>((e + 1) % 3)];
      adj[a].push_back(b);
      adj[b].push_back(a);
    }
  for (auto& a : adj) { std::sort(a.begin(), a.end()); a.erase(std::unique(a.begin(), a.end()), a.end()); }
  for (int sweep = 0; sweep < 400; ++sweep) {
    if ((sweep & 15) == 0) throwIfCancelled(hooks);
    ++trSweeps;
    double change = 0;
    for (std::size_t v = 0; v < nv; ++v) {
      double s = 0;
      for (const std::uint32_t u : adj[v]) s += h[u];
      const double next = std::clamp(s / static_cast<double>(adj[v].size()), lo[v], hi[v]);
      change = std::max(change, std::fabs(next - h[v]));
      h[v] = next;
    }
    if (change < 1e-7) break;
  }
  trRelax = secondsSince(adaptiveRelaxStart);

  f->vx.resize(nv);
  f->vy.resize(nv);
  for (std::size_t v = 0; v < nv; ++v) {
    f->vx[v] = f->x0 + static_cast<double>(VX[v]) * ux;
    f->vy[v] = f->y0 + static_cast<double>(VY[v]) * uy;
  }
  f->tri = triIdx;
  std::vector<std::uint32_t> bottomE, rightE, topE, leftE;  // the domain boundary, counter-clockwise from the lower-left corner
  for (std::size_t v = 0; v < nv; ++v) {
    const std::uint32_t id = static_cast<std::uint32_t>(v);
    if (VY[v] == 0 && VX[v] < maxX) bottomE.push_back(id);
    else if (VX[v] == maxX && VY[v] < maxY) rightE.push_back(id);
    else if (VY[v] == maxY && VX[v] > 0) topE.push_back(id);
    else if (VX[v] == 0 && VY[v] > 0 && VY[v] <= maxY) leftE.push_back(id);
  }
  std::sort(bottomE.begin(), bottomE.end(), [&](std::uint32_t a, std::uint32_t b) { return VX[a] < VX[b]; });
  std::sort(rightE.begin(), rightE.end(), [&](std::uint32_t a, std::uint32_t b) { return VY[a] < VY[b]; });
  std::sort(topE.begin(), topE.end(), [&](std::uint32_t a, std::uint32_t b) { return VX[a] > VX[b]; });
  std::sort(leftE.begin(), leftE.end(), [&](std::uint32_t a, std::uint32_t b) { return VY[a] > VY[b]; });
  for (const auto* e : {&bottomE, &rightE, &topE, &leftE}) f->ring.insert(f->ring.end(), e->begin(), e->end());
  double residual = 0;
  I64 smallest = sizeOf(0);
  for (const auto& [k, lv] : leaf) smallest = std::min(smallest, sizeOf(lv));
  for (std::size_t v = 0; v < nv; ++v) {
    double clearance = kInf;
    if (std::isfinite(lower[v])) clearance = std::min(clearance, h[v] - lower[v]);
    if (std::isfinite(upper[v])) clearance = std::min(clearance, upper[v] - h[v]);
    f->minClearanceMm = std::min(f->minClearanceMm, clearance);
    if (clearance < 1e-6) ++f->touchingVertices;
    if (std::isfinite(lower[v]) && std::isfinite(upper[v]) && lower[v] > upper[v]) {
      residual = std::max(residual, lower[v] - upper[v]);
      ++f->residualVertices;
    }
  }
  f->residualGapMm = residual;
  f->leafCount = static_cast<int>(leaf.size());
  f->finestCellMm = std::max(static_cast<double>(smallest) * ux, static_cast<double>(smallest) * uy);
  f->vh = h;
  f->hMin = *std::min_element(h.begin(), h.end());
  f->hMax = *std::max_element(h.begin(), h.end());
  f->hMean = std::accumulate(h.begin(), h.end(), 0.0) / static_cast<double>(nv);
  result.field = std::move(f);
  return result;
}

/// The range of h under a disc (for the registration keys, which stand vertically across the seam).
std::pair<double, double> heightRange(const HeightField& f, double x, double y, double radius) {
  double lo = kInf, hi = -kInf;
  if (f.adaptive) {  // every vertex whose own box could touch the disc; the leaf size bounds how far a triangle reaches, so widen by the base cell
    const double reach = radius + std::max(f.dx, f.dy);
    for (std::size_t v = 0; v < f.vh.size(); ++v)
      if (std::fabs(f.vx[v] - x) <= reach && std::fabs(f.vy[v] - y) <= reach) {
        lo = std::min(lo, f.vh[v]);
        hi = std::max(hi, f.vh[v]);
      }
    return {lo, hi};
  }
  const int i0 = std::clamp(static_cast<int>(std::floor((x - radius - f.x0) / f.dx)), 0, f.nx), i1 = std::clamp(static_cast<int>(std::ceil((x + radius - f.x0) / f.dx)), 0, f.nx);
  const int j0 = std::clamp(static_cast<int>(std::floor((y - radius - f.y0) / f.dy)), 0, f.ny), j1 = std::clamp(static_cast<int>(std::ceil((y + radius - f.y0) / f.dy)), 0, f.ny);
  for (int j = j0; j <= j1; ++j)
    for (int i = i0; i <= i1; ++i) {
      lo = std::min(lo, f.at(i, j));
      hi = std::max(hi, f.at(i, j));
    }
  return {lo, hi};
}

/// The closed solid under the seam: its top is the height field, its sides stand on the field's footprint and it ends at `zBottom`.
MeshPayload heightFieldBody(const HeightField& f, double zBottom) {
  MeshPayload m;
  const int W = f.nx + 1;
  std::vector<std::uint32_t> ring;  // counter-clockwise seen from above
  if (f.adaptive) {
    for (std::size_t v = 0; v < f.vh.size(); ++v) m.positions.insert(m.positions.end(), {f.vx[v], f.vy[v], f.vh[v]});
    m.indices = f.tri;
    ring = f.ring;
  } else {
    for (int j = 0; j <= f.ny; ++j)
      for (int i = 0; i <= f.nx; ++i) m.positions.insert(m.positions.end(), {f.xAt(i), f.yAt(j), f.at(i, j)});
    const auto top = [&](int i, int j) { return static_cast<std::uint32_t>(j * W + i); };
    for (int j = 0; j < f.ny; ++j)
      for (int i = 0; i < f.nx; ++i) {
        m.indices.insert(m.indices.end(), {top(i, j), top(i + 1, j), top(i + 1, j + 1)});
        m.indices.insert(m.indices.end(), {top(i, j), top(i + 1, j + 1), top(i, j + 1)});
      }
    for (int i = 0; i < f.nx; ++i) ring.push_back(top(i, 0));
    for (int j = 0; j < f.ny; ++j) ring.push_back(top(f.nx, j));
    for (int i = f.nx; i > 0; --i) ring.push_back(top(i, f.ny));
    for (int j = f.ny; j > 0; --j) ring.push_back(top(0, j));
  }
  const std::uint32_t firstBottom = static_cast<std::uint32_t>(m.vertexCount());
  for (const std::uint32_t t : ring) m.positions.insert(m.positions.end(), {m.positions[3 * t], m.positions[3 * t + 1], zBottom});
  const std::uint32_t centre = static_cast<std::uint32_t>(m.vertexCount());
  m.positions.insert(m.positions.end(), {f.x0 + f.dx * f.nx / 2, f.y0 + f.dy * f.ny / 2, zBottom});
  for (std::size_t k = 0; k < ring.size(); ++k) {
    const std::size_t q = (k + 1) % ring.size();
    const std::uint32_t tp = ring[k], tq = ring[q], bp = firstBottom + static_cast<std::uint32_t>(k), bq = firstBottom + static_cast<std::uint32_t>(q);
    m.indices.insert(m.indices.end(), {tp, bp, bq});
    m.indices.insert(m.indices.end(), {tp, bq, tq});
    m.indices.insert(m.indices.end(), {centre, bq, bp});
  }
  return m;
}

}  // namespace craft::planner
