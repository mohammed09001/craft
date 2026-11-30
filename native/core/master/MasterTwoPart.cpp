#include "master/MasterTwoPart.h"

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

#include "geometry/BoxTree.h"
#include "geometry/GeometryTolerance.h"
#include "geometry/MeshAnalysis.h"
#include "geometry/SignedDistance.h"
#include "master/MasterCoverage.h"
#include "master/MasterGuard.h"
#include "master/MasterPlanning.h"
#include "master/MasterSplit.h"
#include "master/MeshRepair.h"

namespace craft {

namespace {

using V3 = std::array<double, 3>;

constexpr double kPi = 3.14159265358979323846;
constexpr double kInf = std::numeric_limits<double>::infinity();

std::string fmt(double v);
double meshArea(const MeshPayload& m);
MeshPayload exportMesh(IMeshGeometryEngine& engine, const SolidPtr& solid, const char* operation);
std::string bodyVolumes(const MeshPayload& m);  // defined below: the bodies of a mesh with their volumes, largest first
std::string pinchEdges(const MeshPayload& m);   // defined below: edges shared by more than two triangles, with where they are
MeshPayload withoutSlivers(const MeshPayload& m, double minVolumeMm3, int& dropped, double& droppedVolumeMm3);  // defined below: drops edge-connected bodies smaller than the volume

V3 sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 cross(const V3& a, const V3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
double dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double norm(const V3& a) { return std::sqrt(dot(a, a)); }
V3 scaled(const V3& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
V3 unit(const V3& a) {
  const double n = norm(a);
  return n > 0 ? scaled(a, 1.0 / n) : V3{0, 0, 1};
}
V3 toV3(const Point3& p) { return {p.x, p.y, p.z}; }
Point3 toPoint(const V3& v) { return {v[0], v[1], v[2]}; }

// --- rigid frames ----------------------------------------------------------------------------------------------------------------------------

/// Proper rotation whose rows are (e1, e2, u): it maps the release axis u onto +Z.
struct Frame {
  V3 row[3];
  V3 apply(const V3& p) const { return {dot(row[0], p), dot(row[1], p), dot(row[2], p)}; }
  V3 inverse(const V3& p) const {
    return {row[0][0] * p[0] + row[1][0] * p[1] + row[2][0] * p[2], row[0][1] * p[0] + row[1][1] * p[1] + row[2][1] * p[2],
            row[0][2] * p[0] + row[1][2] * p[1] + row[2][2] * p[2]};
  }
};

Frame frameForAxis(const V3& axis) {
  const V3 u = unit(axis);
  const V3 helper = std::fabs(u[0]) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
  const V3 e1 = unit(sub(helper, scaled(u, dot(helper, u))));
  const V3 e2 = cross(u, e1);
  return {{e1, e2, u}};
}

/// Column-major 3x4 affine matrix: three linear columns, then the translation.
struct Affine {
  std::array<double, 12> m{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
  V3 apply(const V3& p) const {
    return {m[0] * p[0] + m[3] * p[1] + m[6] * p[2] + m[9], m[1] * p[0] + m[4] * p[1] + m[7] * p[2] + m[10], m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11]};
  }
};

Affine fromFrame(const Frame& f) {
  Affine a;
  for (int col = 0; col < 3; ++col)
    for (int r = 0; r < 3; ++r) a.m[static_cast<std::size_t>(col * 3 + r)] = f.row[r][col];
  return a;
}

/// outer o inner (inner applied first).
Affine compose(const Affine& outer, const Affine& inner) {
  Affine out;
  for (int col = 0; col < 3; ++col) {
    const V3 c{inner.m[static_cast<std::size_t>(col * 3)], inner.m[static_cast<std::size_t>(col * 3 + 1)], inner.m[static_cast<std::size_t>(col * 3 + 2)]};
    for (int r = 0; r < 3; ++r) out.m[static_cast<std::size_t>(col * 3 + r)] = outer.m[static_cast<std::size_t>(r)] * c[0] + outer.m[static_cast<std::size_t>(3 + r)] * c[1] + outer.m[static_cast<std::size_t>(6 + r)] * c[2];
  }
  const V3 t = outer.apply({inner.m[9], inner.m[10], inner.m[11]});
  out.m[9] = t[0];
  out.m[10] = t[1];
  out.m[11] = t[2];
  return out;
}

std::array<double, 16> toColumnMajor4(const Affine& a) {
  return {a.m[0], a.m[1], a.m[2], 0, a.m[3], a.m[4], a.m[5], 0, a.m[6], a.m[7], a.m[8], 0, a.m[9], a.m[10], a.m[11], 1};
}

// --- triangle data -----------------------------------------------------------------------------------------------------------------------------

struct TriSet {
  std::vector<double> v;  // 9 per triangle
  std::vector<double> n;  // 3 per triangle, unit; (0,0,0) for a degenerate triangle
  std::size_t count() const { return n.size() / 3; }
};

TriSet buildTriSet(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices) {
  TriSet t;
  const std::size_t tc = indices.size() / 3;
  t.v.resize(tc * 9);
  t.n.assign(tc * 3, 0.0);
  for (std::size_t i = 0; i < tc; ++i) {
    V3 p[3];
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = indices[3 * i + static_cast<std::size_t>(k)];
      p[k] = {positions[3 * vi], positions[3 * vi + 1], positions[3 * vi + 2]};
      for (int a = 0; a < 3; ++a) t.v[i * 9 + static_cast<std::size_t>(3 * k + a)] = p[k][static_cast<std::size_t>(a)];
    }
    const V3 c = cross(sub(p[1], p[0]), sub(p[2], p[0]));
    const double len = norm(c);
    if (len > 0 && std::isfinite(len)) {
      t.n[3 * i] = c[0] / len;
      t.n[3 * i + 1] = c[1] / len;
      t.n[3 * i + 2] = c[2] / len;
    }
  }
  return t;
}

/// Resolution of the input itself: STL vertices are float32, so a face plane is known only to about one part in 1.7e7 of its coordinate magnitude, and
/// rotating into another frame spreads that over a few operations. 2e-7 of the largest coordinate (about 12x the observed spread) is the finest
/// distance at which two faces can be told apart; it is not a clearance and it never hides an overlap larger than the input's own rounding.
double inputResolution(const TriSet& t) {
  double maxAbs = 0;
  for (const double c : t.v) maxAbs = std::max(maxAbs, std::fabs(c));
  return 2e-7 * std::max(maxAbs, 1e-3);
}

struct AxisScan {
  double minProj = kInf, maxProj = -kInf;
  double lower = -kInf;  // highest projection of any face opposing half A's pull (facing -u)
  double upper = kInf;   // lowest projection of any face opposing half B's pull (facing +u)
};

AxisScan scanAxis(const TriSet& t, const V3& u, double sine) {
  AxisScan s;
  const std::size_t tc = t.count();
  for (std::size_t i = 0; i < tc; ++i) {
    const double p0 = t.v[i * 9] * u[0] + t.v[i * 9 + 1] * u[1] + t.v[i * 9 + 2] * u[2];
    const double p1 = t.v[i * 9 + 3] * u[0] + t.v[i * 9 + 4] * u[1] + t.v[i * 9 + 5] * u[2];
    const double p2 = t.v[i * 9 + 6] * u[0] + t.v[i * 9 + 7] * u[1] + t.v[i * 9 + 8] * u[2];
    const double lo = std::min({p0, p1, p2}), hi = std::max({p0, p1, p2});
    s.minProj = std::min(s.minProj, lo);
    s.maxProj = std::max(s.maxProj, hi);
    const double nu = t.n[3 * i] * u[0] + t.n[3 * i + 1] * u[1] + t.n[3 * i + 2] * u[2];
    if (nu < -sine) s.lower = std::max(s.lower, hi);
    else if (nu > sine) s.upper = std::min(s.upper, lo);
  }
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

struct AxisCandidate {
  V3 u;
  PlanarAxisEvaluation e;
  int order = 0;
};

void addAxis(std::vector<V3>& axes, const V3& raw) {
  if (norm(raw) < 1e-12 || !std::isfinite(norm(raw))) return;
  const V3 u = unit(raw);
  for (const V3& a : axes)
    if (std::fabs(dot(a, u)) > 0.99966) return;  // within 1.5 degrees of an axis already listed (either sense)
  axes.push_back(u);
}

std::vector<V3> candidateAxes(const TriSet& t, const std::vector<float>& positions) {
  std::vector<V3> axes;
  addAxis(axes, {0, 0, 1});
  addAxis(axes, {0, 1, 0});
  addAxis(axes, {1, 0, 0});

  // Principal axes of the vertex cloud.
  const std::size_t vc = positions.size() / 3;
  if (vc > 0) {
    V3 mean{0, 0, 0};
    for (std::size_t i = 0; i < vc; ++i)
      for (int a = 0; a < 3; ++a) mean[static_cast<std::size_t>(a)] += positions[3 * i + static_cast<std::size_t>(a)] / static_cast<double>(vc);
    std::array<double, 9> cov{};
    for (std::size_t i = 0; i < vc; ++i) {
      const V3 d{positions[3 * i] - mean[0], positions[3 * i + 1] - mean[1], positions[3 * i + 2] - mean[2]};
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) cov[static_cast<std::size_t>(r * 3 + c)] += d[static_cast<std::size_t>(r)] * d[static_cast<std::size_t>(c)] / static_cast<double>(vc);
    }
    for (const Point3& p : principalAxesOfCovariance(cov)) addAxis(axes, toV3(p));
  }

  // Dominant face normals (area-weighted, 3 degree cells): flat faces are the natural seam-parallel directions.
  std::map<std::tuple<int, int, int>, std::pair<double, V3>> cells;
  for (std::size_t i = 0; i < t.count(); ++i) {
    V3 n{t.n[3 * i], t.n[3 * i + 1], t.n[3 * i + 2]};
    if (norm(n) == 0) continue;
    const V3 a{t.v[i * 9], t.v[i * 9 + 1], t.v[i * 9 + 2]}, b{t.v[i * 9 + 3], t.v[i * 9 + 4], t.v[i * 9 + 5]}, c{t.v[i * 9 + 6], t.v[i * 9 + 7], t.v[i * 9 + 8]};
    const double area = 0.5 * norm(cross(sub(b, a), sub(c, a)));
    if (n[2] < 0 || (n[2] == 0 && (n[1] < 0 || (n[1] == 0 && n[0] < 0)))) n = scaled(n, -1);
    const auto key = std::make_tuple(static_cast<int>(std::lround(n[0] * 30)), static_cast<int>(std::lround(n[1] * 30)), static_cast<int>(std::lround(n[2] * 30)));
    auto& cell = cells[key];
    cell.first += area;
    for (int k = 0; k < 3; ++k) cell.second[static_cast<std::size_t>(k)] += n[static_cast<std::size_t>(k)] * area;
  }
  std::vector<std::pair<double, V3>> ranked;
  for (const auto& [key, cell] : cells) ranked.push_back(cell);
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (std::size_t i = 0; i < ranked.size() && i < 8; ++i) addAxis(axes, ranked[i].second);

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
      const PlanarAxisEvaluation e = evaluateFromScan(scanAxis(t, cand, sine), cand, planeTol);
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

// --- sweep verification ---------------------------------------------------------------------------------------------------------------------

struct SweepOutcome {
  MasterVerification verification = MasterVerification::Verified;
  int opposingFaces = 0;
  double slidingAreaMm2 = 0;
  double overlapMm3 = 0;
  int skippedFaces = 0;           // opposing faces too small for the kernel to hold (longest edge within twice the tolerance), left out of the sweep
  double skippedBoundMm3 = 0;     // the most swept volume those faces can hide: sum of area x prism length
  double skippedAreaMm2 = 0;      // their total area: a hidden obstruction needs a footprint
  double filmContactMm3 = 0;  // overlap that is only a film no thicker than filmLimitMm: counted as contact, and written on the release check
  double filmLimitMm = 0;
  double elapsedMs = 0;
  bool kernelStalled = false;  // a kernel call outlived the time limit and its thread is still running: nothing more may be built in this process
  std::string note;
};

MeshPayload prismMesh(const V3& a, const V3& b, const V3& c, const V3& shift) {
  MeshPayload m;
  const V3 pts[6] = {a, b, c, {a[0] + shift[0], a[1] + shift[1], a[2] + shift[2]}, {b[0] + shift[0], b[1] + shift[1], b[2] + shift[2]},
                     {c[0] + shift[0], c[1] + shift[1], c[2] + shift[2]}};
  for (const V3& p : pts) m.positions.insert(m.positions.end(), p.begin(), p.end());
  m.indices = {0, 1, 2, 3, 5, 4, 0, 3, 4, 0, 4, 1, 1, 4, 5, 1, 5, 2, 2, 5, 3, 2, 3, 0};
  if (analyzeSolidBody(m).volumeMm3 < 0)
    for (std::size_t i = 0; i < m.indices.size(); i += 3) std::swap(m.indices[i + 1], m.indices[i + 2]);
  return m;
}

/// Continuous collision test of `moving` translating along dz * (0,0,1) (dz = +1 or -1) until it is clear of everything, against fixed obstacle
/// meshes. A body S sliding by d can only run into an obstacle through an obstacle face whose outward normal opposes d: the point of S that meets
/// it travels along d through the open side of that face. So the swept volume reaching that face is S intersected with the face extruded back
/// along -d. Faces that do not oppose the motion cannot be run into, and faces parallel to it only slide (zero-draft contact, reported).
SweepOutcome verifySweepCore(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm = 0) {
  SweepOutcome out;
  const Bounds3 mb = moving->bounds();
  const double sMin = dz > 0 ? mb.min.z : -mb.max.z;
  const double sMax = dz > 0 ? mb.max.z : -mb.min.z;
  struct Face { V3 a, b, c; double tMax; double nd; };
  std::vector<Face> faces;

  // Column map of the moving body: for each footprint cell, the lowest (trailing) point of its material along the motion. An obstacle face can only be
  // reached if some column under its footprint holds material behind it; this discards the many faces that merely sit inside the body's bounding box.
  constexpr int kCells = 256;
  const double cellW = std::max(1e-9, (mb.max.x - mb.min.x) / kCells), cellH = std::max(1e-9, (mb.max.y - mb.min.y) / kCells);
  std::vector<double> colMin(static_cast<std::size_t>(kCells) * kCells, kInf);
  const auto cellRange = [&](double lo0, double hi0, double lo1, double hi1, int& i0, int& i1, int& j0, int& j1) {
    i0 = std::clamp(static_cast<int>(std::floor((lo0 - mb.min.x) / cellW)), 0, kCells - 1);
    i1 = std::clamp(static_cast<int>(std::floor((hi0 - mb.min.x) / cellW)), 0, kCells - 1);
    j0 = std::clamp(static_cast<int>(std::floor((lo1 - mb.min.y) / cellH)), 0, kCells - 1);
    j1 = std::clamp(static_cast<int>(std::floor((hi1 - mb.min.y) / cellH)), 0, kCells - 1);
  };
  for (std::size_t i = 0; i < movingMesh.triangleCount(); ++i) {
    double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf}, tLow = kInf;
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = movingMesh.indices[3 * i + static_cast<std::size_t>(k)];
      tLow = std::min(tLow, dz * movingMesh.positions[3 * vi + 2]);
      for (int a = 0; a < 2; ++a) {
        lo[a] = std::min(lo[a], movingMesh.positions[3 * vi + static_cast<std::size_t>(a)]);
        hi[a] = std::max(hi[a], movingMesh.positions[3 * vi + static_cast<std::size_t>(a)]);
      }
    }
    int i0, i1, j0, j1;
    cellRange(lo[0], hi[0], lo[1], hi[1], i0, i1, j0, j1);
    for (int a = i0; a <= i1; ++a)
      for (int b = j0; b <= j1; ++b) colMin[static_cast<std::size_t>(a * kCells + b)] = std::min(colMin[static_cast<std::size_t>(a * kCells + b)], tLow);
  }
  for (const MeshPayload* mesh : obstacles) {
    const std::size_t tc = mesh->triangleCount();
    for (std::size_t i = 0; i < tc; ++i) {
      V3 p[3];
      double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf};
      double tMax = -kInf, tMin = kInf;
      for (int k = 0; k < 3; ++k) {
        const std::size_t vi = mesh->indices[3 * i + static_cast<std::size_t>(k)];
        p[k] = {mesh->positions[3 * vi], mesh->positions[3 * vi + 1], mesh->positions[3 * vi + 2]};
        tMax = std::max(tMax, dz * p[k][2]);
        tMin = std::min(tMin, dz * p[k][2]);
        for (int a = 0; a < 2; ++a) {
          lo[a] = std::min(lo[a], p[k][static_cast<std::size_t>(a)]);
          hi[a] = std::max(hi[a], p[k][static_cast<std::size_t>(a)]);
        }
      }
      const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
      const double len = norm(cr);
      if (!(len > 0) || !std::isfinite(len)) continue;
      if (tMax <= sMin + reachMm) continue;                    // lies entirely behind the moving body's trailing end: can never be reached
      if (lo[0] > mb.max.x || hi[0] < mb.min.x || lo[1] > mb.max.y || hi[1] < mb.min.y) continue;  // outside its footprint
      const double nd = dz * cr[2] / len;
      if (nd < -profile.slidingSine) {
        int i0, i1, j0, j1;
        cellRange(lo[0], hi[0], lo[1], hi[1], i0, i1, j0, j1);
        bool reachable = false;
        for (int a = i0; a <= i1 && !reachable; ++a)
          for (int b = j0; b <= j1; ++b)
            if (colMin[static_cast<std::size_t>(a * kCells + b)] < tMax - reachMm) { reachable = true; break; }
        if (!reachable) continue;
        faces.push_back({p[0], p[1], p[2], tMax, nd});
      } else if (std::fabs(nd) <= profile.slidingSine && tMin < sMax) {
        out.slidingAreaMm2 += 0.5 * len;
      }
    }
  }
  // Faces the kernel cannot hold as a prism are left out of the sweep, counted, and bounded. It reads float32 coordinates and merges vertices closer than the
  // tolerance, so a face whose longest edge is within twice the tolerance collapses to a point, and a long sliver (width, twice the area over the longest edge,
  // within eight float32 spacings at its position) collapses to a line when its coordinates are rounded; a boolean on such a degenerate prism crashed the process
  // (an access violation) on a seam whose smallest triangles were 1e-9 mm^2. Sweeping a sliver as a wider strip was tried and removed: the strip covers the
  // triangle but is far wider than it, and its surplus alone came to 7e-5 mm^3 of "overlap" on an ordinary plan, enough to fail its first sweep. What is left out
  // can hide at most its area times the prism length (kept on the outcome and written on the release check); the overlap such a needle can make is no thicker
  // than the face is wide.
  {
    const double minEdge = 2 * toleranceMm;
    std::vector<Face> kept;
    kept.reserve(faces.size());
    for (const Face& f : faces) {
      const double longest = std::max({norm(sub(f.b, f.a)), norm(sub(f.c, f.b)), norm(sub(f.a, f.c))});
      double reach = 0;
      for (const V3* v : {&f.a, &f.b, &f.c})
        for (int k = 0; k < 3; ++k) reach = std::max(reach, std::fabs((*v)[static_cast<std::size_t>(k)]));
      const double area = 0.5 * norm(cross(sub(f.b, f.a), sub(f.c, f.a)));
      if (longest > minEdge && 2 * area / longest > 8 * 1.2e-7 * reach) {
        kept.push_back(f);
        continue;
      }
      ++out.skippedFaces;
      out.skippedAreaMm2 += area;
      out.skippedBoundMm3 += area * ((f.tMax - sMin) + 1.0);
    }
    faces = std::move(kept);
  }
  out.opposingFaces = static_cast<int>(faces.size());
  if (faces.empty()) return out;
  if (static_cast<int>(faces.size()) > profile.maxSweepPrisms) {
    out.verification = MasterVerification::Unverified;
    double lowReach = kInf, highReach = -kInf;
    for (const Face& f : faces) {
      lowReach = std::min(lowReach, f.tMax - sMin);
      highReach = std::max(highReach, f.tMax - sMin);
    }
    out.note = std::to_string(faces.size()) + " opposing faces exceed the sweep budget of " + std::to_string(profile.maxSweepPrisms) +
               " (they reach " + fmt(lowReach) + " to " + fmt(highReach) + " mm past the moving body's trailing end); the release is not certified.";
    return out;
  }
  try {
    // The faces go in chunks of 256 prisms; each chunk is unioned and cut against the moving body on its own (moving ∩ (∪ chunks) = ∪ (moving ∩ chunk)), so the
    // chunks are independent and run on worker threads: the kernel is single-threaded and this is where nearly all of a release check's time goes. The moving body
    // is evaluated once first, so the workers only read it.
    constexpr std::size_t kChunk = 256;
    (void)moving->volume();
    // The threads are joined before this function returns, with one exception: a kernel call cannot be interrupted, and one that loops on degenerate geometry has
    // been seen (a thin-column fixture: a thread at full CPU for hours). After the time limit such a thread is given up, the outcome says `kernelStalled`, and the
    // plan ends there; only ending the process (the geometry worker's job) frees it. So everything the threads touch is owned jointly with them.
    struct ChunkJob {
      std::vector<Face> faces;
      SolidPtr moving;
      MeshPayload movingMesh;
      IMeshGeometryEngine* engine = nullptr;
      double dz = 1, sMin = 0, toleranceMm = 0;
      std::size_t chunkCount = 0;
      std::vector<SolidPtr> pieces;
      std::vector<std::exception_ptr> errors;
      std::atomic<std::size_t> nextChunk{0}, done{0};
      std::atomic<bool> stop{false};  // cancelled or given up: no further chunk is started
      std::size_t exited = 0;         // threads that have returned (guarded by mutex)
      std::mutex mutex, sharedSolid;  // sharedSolid: the kernel is not trusted with two threads evaluating against one solid
      std::condition_variable finished;
    };
    const auto job = std::make_shared<ChunkJob>();
    job->faces = faces;
    job->moving = moving;
    job->movingMesh = movingMesh;
    job->engine = &engine;
    job->dz = dz;
    job->sMin = sMin;
    job->toleranceMm = toleranceMm;
    job->chunkCount = (faces.size() + kChunk - 1) / kChunk;
    job->pieces.resize(job->chunkCount);
    job->errors.resize(job->chunkCount);
    const auto worker = [job] {
      IMeshGeometryEngine& eng = *job->engine;
      SolidPtr ownMoving;
      while (!job->stop.load()) {
        const std::size_t c = job->nextChunk.fetch_add(1);
        if (c >= job->chunkCount) break;
        try {
          unsigned long fault = 0;  // a hardware fault in the kernel on this thread becomes an error of this chunk, not the end of the process
          const bool ok = runGuarded([&] {
            std::vector<SolidPtr> prisms;
            const std::size_t end = std::min(job->faces.size(), (c + 1) * kChunk);
            for (std::size_t i = c * kChunk; i < end; ++i) {
              const Face& f = job->faces[i];
              const double length = (f.tMax - job->sMin) + 1.0;
              prisms.push_back(eng.solidFromMesh(prismMesh(f.a, f.b, f.c, {0, 0, -job->dz * length}), job->toleranceMm, "Sweep prism"));
            }
            const SolidPtr swept = prisms.size() == 1 ? prisms[0] : eng.unionOf(prisms);
            if (!ownMoving) {  // one private copy of the moving body per worker, so no two threads evaluate against the same solid
              try {
                ownMoving = eng.solidFromMesh(job->movingMesh, job->toleranceMm, "Sweep moving copy");
                (void)ownMoving->volume();
              } catch (const CodedError&) {
                ownMoving = job->moving;  // the exported mesh is not accepted as a solid again (it was rounded to float32): use the solid itself
              }
            }
            std::unique_lock<std::mutex> shared(job->sharedSolid, std::defer_lock);
            if (ownMoving == job->moving) shared.lock();  // one thread at a time on the one solid they would otherwise share
            job->pieces[c] = eng.intersect(ownMoving, swept);
            (void)job->pieces[c]->volume();  // the kernel evaluates lazily: force the work here, on this thread, not later on the caller's
          }, &fault);
          if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while sweeping a chunk of faces");
        } catch (...) {
          job->errors[c] = std::current_exception();
        }
        job->done.fetch_add(1);
      }
      {
        std::lock_guard<std::mutex> lock(job->mutex);
        ++job->exited;
      }
      job->finished.notify_all();
    };
    const bool serialSweeps = std::getenv("CRAFT_SWEEP_SERIAL") != nullptr;  // a switch for finding a crash: no worker threads
    std::size_t workers = serialSweeps ? 1 : std::min<std::size_t>(job->chunkCount, std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 8));
    if (hooks.maxThreads > 0) workers = std::min<std::size_t>(workers, static_cast<std::size_t>(hooks.maxThreads));
    if (hooks.memoryLimitBytes != 0) {  // fewer threads when memory is short; the figure per thread is a rough allowance, not a measurement
      constexpr std::uint64_t kBytesPerSweepThread = 150ull << 20;
      const std::uint64_t held = processPrivateBytes();
      const std::uint64_t room = hooks.memoryLimitBytes > held ? hooks.memoryLimitBytes - held : 0;
      workers = std::min<std::size_t>(workers, static_cast<std::size_t>(std::max<std::uint64_t>(1, room / kBytesPerSweepThread)));
    }
    // Joins every thread on the way out, however that happens (also if starting one throws).
    struct Threads {
      std::shared_ptr<ChunkJob> job;
      std::vector<std::thread> running;
      ~Threads() {
        if (!running.empty()) job->stop = true;
        for (std::thread& t : running) t.join();
      }
    } threads{job, {}};
    threads.running.reserve(workers);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(static_cast<long long>(profile.sweepTimeoutMs * 1000));
    for (std::size_t w = 0; w < workers; ++w) threads.running.emplace_back(worker);
    {
      std::unique_lock<std::mutex> lock(job->mutex);
      while (!job->finished.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(50)), [&] { return job->exited >= workers; })) {
        if (jobStopCode(hooks)) job->stop = true;  // the chunks in flight finish (or run into the time limit), no new one starts
        if (std::chrono::steady_clock::now() < deadline) continue;
        job->stop = true;
        for (std::thread& t : threads.running) t.detach();
        threads.running.clear();
        out.kernelStalled = true;
        out.verification = MasterVerification::Unverified;
        out.note = "the geometry kernel did not finish this sweep within " + fmt(profile.sweepTimeoutMs / 1000) + " s (" + std::to_string(job->done.load()) + " of " + std::to_string(job->chunkCount) +
                   " chunks of faces done); it may be looping on degenerate geometry, so the release is not certified.";
        return out;
      }
    }
    throwIfCancelled(hooks);  // a stopped sweep is incomplete and must not be judged
    std::vector<SolidPtr>& pieces = job->pieces;
    for (const std::exception_ptr& e : job->errors)
      if (e) std::rethrow_exception(e);
    std::vector<SolidPtr> nonEmpty;
    for (const SolidPtr& piece : pieces)
      if (piece && !piece->isEmpty()) nonEmpty.push_back(piece);
    if (nonEmpty.empty()) return out;
    const SolidPtr overlap = nonEmpty.size() == 1 ? nonEmpty[0] : engine.unionOf(nonEmpty);
    out.overlapMm3 = overlap->isEmpty() ? 0.0 : overlap->volume();
    if (out.overlapMm3 <= profile.clearVolumeMm3) return out;
    // An overlap that is only a film no thicker than the kernel's own resolution laid over a face (a peg standing in a pit of the same radius, a wall sliding
    // along a wall) is contact, not interference. A real hook or lip is a lump, and is judged by its own thickness however small its volume (isContactFilm).
    out.filmLimitMm = std::max(2 * toleranceMm, thinFilmMm);  // thinFilmMm: the declared thin-column tolerance of an adaptive seam
    if (isContactFilm(exportMesh(engine, overlap, "Sweep overlap"), out.overlapMm3, out.filmLimitMm)) {
      out.filmContactMm3 = out.overlapMm3;
      out.overlapMm3 = 0;
      return out;
    }
    const Bounds3 ob = overlap->bounds();
    // The opposing face closest to the motion direction is the likeliest culprit of a sliver-sized overlap: say where it is and how steep.
    const Face* flattest = &faces.front();
    for (const Face& f : faces) if (f.nd > flattest->nd) flattest = &f;
    char buf[420];
    std::snprintf(buf, sizeof buf, "swept overlap %.6g mm^3 near (%.3f, %.3f, %.3f) from %d opposing face(s); the most nearly parallel one has sin(angle) %.3g at (%.3f, %.3f, %.3f).", out.overlapMm3, 0.5 * (ob.min.x + ob.max.x),
                  0.5 * (ob.min.y + ob.max.y), 0.5 * (ob.min.z + ob.max.z), out.opposingFaces, flattest->nd, (flattest->a[0] + flattest->b[0] + flattest->c[0]) / 3, (flattest->a[1] + flattest->b[1] + flattest->c[1]) / 3, (flattest->a[2] + flattest->b[2] + flattest->c[2]) / 3);
    out.note = buf;
    out.verification = out.overlapMm3 >= profile.blockedVolumeMm3 ? MasterVerification::Blocked : MasterVerification::Unverified;
  } catch (const CodedError& error) {
    if (isJobStop(error)) throw;
    out.verification = MasterVerification::Unverified;
    out.note = std::string("the sweep could not be evaluated by the kernel: ") + error.what();
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& error) {
    out.verification = MasterVerification::Unverified;
    out.note = std::string("the sweep could not be evaluated by the kernel: ") + error.what();
  }
  return out;
}

/// verifySweepCore plus the account of what it left out. A face whose every edge is within twice the kernel tolerance cannot be held as a prism; the overlap it
/// could produce is a needle no thicker than twice the tolerance, which the contact rule already treats as contact, so leaving it out does not change what a sweep
/// certifies and it is only reported. (A first version downgraded any sweep that left out more than the clear volume to "not certified": that made ordinary curved
/// seams fail their first sweep and fall through to the expensive refinement pass, a 5 to 10 times slowdown on fixtures that had nothing to do with slivers.)
SweepOutcome verifySweep(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm = 0) {
  const auto sweepStarted = std::chrono::steady_clock::now();
  SweepOutcome out = verifySweepCore(engine, moving, movingMesh, dz, obstacles, profile, toleranceMm, reachMm, hooks, thinFilmMm);
  out.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sweepStarted).count();
  if (out.skippedFaces == 0) return out;
  const std::string left = std::to_string(out.skippedFaces) + " opposing face(s) below the kernel's resolution left out (" + fmt(out.skippedAreaMm2) + " mm^2 in all; at most " + fmt(out.skippedBoundMm3) + " mm^3 of swept volume if every prism were filled)";
  out.note = out.note.empty() ? left : out.note + "; " + left;
  return out;
}

// --- helpers ------------------------------------------------------------------------------------------------------------------------------------

double meshArea(const MeshPayload& m) {
  double area = 0;
  for (std::size_t i = 0; i < m.triangleCount(); ++i) {
    V3 p[3];
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = m.indices[3 * i + static_cast<std::size_t>(k)];
      p[k] = {m.positions[3 * vi], m.positions[3 * vi + 1], m.positions[3 * vi + 2]};
    }
    area += 0.5 * norm(cross(sub(p[1], p[0]), sub(p[2], p[0])));
  }
  return area;
}

/// Strict local maxima of the cavity ceiling: places where trapped air could collect other than at the inlet.
std::vector<V3> localCeilingMaxima(const MeshPayload& m, const V3& inletXY, double inletRadius) {
  std::map<std::tuple<double, double, double>, std::uint32_t> ids;
  std::vector<V3> pos;
  std::vector<std::uint32_t> canon(m.vertexCount());
  for (std::size_t v = 0; v < m.vertexCount(); ++v) {
    const auto key = std::make_tuple(m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]);
    const auto it = ids.find(key);
    if (it == ids.end()) {
      ids.emplace(key, static_cast<std::uint32_t>(pos.size()));
      canon[v] = static_cast<std::uint32_t>(pos.size());
      pos.push_back({m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]});
    } else {
      canon[v] = it->second;
    }
  }
  std::vector<char> isMax(pos.size(), 1), hasNeighbour(pos.size(), 0);
  for (std::size_t t = 0; t < m.triangleCount(); ++t) {
    for (int k = 0; k < 3; ++k) {
      const std::uint32_t a = canon[m.indices[3 * t + static_cast<std::size_t>(k)]], b = canon[m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
      if (a == b) continue;
      hasNeighbour[a] = hasNeighbour[b] = 1;
      if (pos[b][2] >= pos[a][2]) isMax[a] = 0;
      if (pos[a][2] >= pos[b][2]) isMax[b] = 0;
    }
  }
  std::vector<V3> out;
  for (std::size_t i = 0; i < pos.size(); ++i) {
    if (!isMax[i] || !hasNeighbour[i]) continue;
    if (std::hypot(pos[i][0] - inletXY[0], pos[i][1] - inletXY[1]) <= inletRadius) continue;
    out.push_back(pos[i]);
  }
  return out;
}

// --- curved seam: a height field z = h(x, y) in the pull frame ----------------------------------------------------------------------------------------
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

PullTriangles pullTriangles(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Frame& frame) {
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

struct HeightFieldAttempt {
  std::shared_ptr<const HeightField> field;
  std::string why;          // when there is none: the worst unsatisfiable vertex
  double worstGapMm = 0;    // lower bound minus upper bound at that vertex
  int badVertices = 0;
};

HeightFieldAttempt solveHeightField(const PullTriangles& tris, const Bounds3& domain, int cells, double sine, double tolMm, const MasterMoldEngineHooks& hooks) {
  HeightFieldAttempt result;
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
  std::vector<double> lower(nv, -kInf), upper(nv, kInf);
  const auto idx = [&](int i, int j) { return static_cast<std::size_t>(j) * static_cast<std::size_t>(f->nx + 1) + static_cast<std::size_t>(i); };

  ClipPoly poly;
  for (std::size_t t = 0; t < tris.count(); ++t) {
    if ((t & 0x3FFF) == 0) throwIfCancelled(hooks);
    const double nx = tris.n[3 * t], ny = tris.n[3 * t + 1], nz = tris.n[3 * t + 2];
    if (std::fabs(nz) <= sine) continue;  // a vertical face is never the top or the bottom of a column interval
    const double* p = &tris.v[t * 9];
    const double minx = std::min({p[0], p[3], p[6]}), maxx = std::max({p[0], p[3], p[6]});
    const double miny = std::min({p[1], p[4], p[7]}), maxy = std::max({p[1], p[4], p[7]});
    const int iLo = std::max(0, static_cast<int>(std::ceil((minx - f->x0) / f->dx)) - 1), iHi = std::min(f->nx, static_cast<int>(std::floor((maxx - f->x0) / f->dx)) + 1);
    const int jLo = std::max(0, static_cast<int>(std::ceil((miny - f->y0) / f->dy)) - 1), jHi = std::min(f->ny, static_cast<int>(std::floor((maxy - f->y0) / f->dy)) + 1);
    const bool bottom = nz < 0;
    for (int j = jLo; j <= jHi; ++j)
      for (int i = iLo; i <= iHi; ++i) {
        poly.assignTriangle(p);
        clipEdge(poly, 0, f->xAt(i) - f->dx, true);
        clipEdge(poly, 0, f->xAt(i) + f->dx, false);
        if (poly.size() < 3) continue;
        clipEdge(poly, 1, f->yAt(j) - f->dy, true);
        clipEdge(poly, 1, f->yAt(j) + f->dy, false);
        if (poly.size() < 3 || polygonArea(poly) < 1e-9 * f->dx * f->dy) continue;  // a touch along an edge constrains no column
        double zExtreme = bottom ? -kInf : kInf;
        for (const P2& q : poly) {
          const double z = p[2] - (nx * (q[0] - p[0]) + ny * (q[1] - p[1])) / nz;
          zExtreme = bottom ? std::max(zExtreme, z) : std::min(zExtreme, z);
        }
        if (bottom) lower[idx(i, j)] = std::max(lower[idx(i, j)], zExtreme);
        else upper[idx(i, j)] = std::min(upper[idx(i, j)], zExtreme);
      }
  }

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
  for (int sweep = 0; sweep < 400; ++sweep) {
    if ((sweep & 15) == 0) throwIfCancelled(hooks);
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
HeightFieldAttempt solveAdaptiveHeightField(const PullTriangles& tris, const Bounds3& domain, int baseCells, int maxLevel, double sine, double thinTolMm, const MasterMoldEngineHooks& hooks, bool stallCheck = true) {
  HeightFieldAttempt result;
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

    // bounds of every column
    const std::size_t nv = VX.size();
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
            const double* p = &tris.v[static_cast<std::size_t>(t) * 9];
            if (std::max({p[0], p[3], p[6]}) < px - hx || std::min({p[0], p[3], p[6]}) > px + hx || std::max({p[1], p[4], p[7]}) < py - hy || std::min({p[1], p[4], p[7]}) > py + hy) continue;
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

struct Candidate {
  V3 axis;       // model-frame release axis, half A pulls toward +axis
  double seamMm; // flat seam: its offset along `axis` in the model frame
  double widthMm;
  std::shared_ptr<const HeightField> field;  // curved seam: h(x, y) in the frame of `axis`; null for a flat seam
  std::optional<V3> pairB;                   // two release directions: half B leaves along this model-frame direction after half A left along `axis`
};

struct BuildResult {
  std::optional<MasterMoldPlan> plan;
  std::optional<MasterFailure> failure;
};

MasterFailure failureOf(MasterOutcomeCode code, MasterReleaseStage stage, std::string message, std::vector<std::string> diagnostics = {}, std::string subcode = {}) {
  MasterFailure f;
  f.code = code;
  f.subcode = std::move(subcode);
  f.stage = stage;
  f.message = std::move(message);
  f.diagnostics = std::move(diagnostics);
  return f;
}

std::string fmt(double v) {
  char buf[48];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return buf;
}

/// Kernel mesh with exact-position duplicates welded and zero-area slivers dropped. A Boolean can leave two vertices at one position where a cutting
/// circle meets an edge of the other solid; they carry no volume but would show up as degenerate triangles in the printable body.
MeshPayload cleanMesh(const MeshPayload& in) {
  MeshPayload out;
  std::map<std::tuple<double, double, double>, std::uint32_t> ids;
  std::vector<std::uint32_t> remap(in.vertexCount());
  for (std::size_t v = 0; v < in.vertexCount(); ++v) {
    const auto key = std::make_tuple(in.positions[3 * v], in.positions[3 * v + 1], in.positions[3 * v + 2]);
    const auto it = ids.find(key);
    if (it != ids.end()) {
      remap[v] = it->second;
    } else {
      remap[v] = static_cast<std::uint32_t>(out.vertexCount());
      ids.emplace(key, remap[v]);
      out.positions.insert(out.positions.end(), {in.positions[3 * v], in.positions[3 * v + 1], in.positions[3 * v + 2]});
    }
  }
  for (std::size_t t = 0; t < in.triangleCount(); ++t) {
    const std::uint32_t a = remap[in.indices[3 * t]], b = remap[in.indices[3 * t + 1]], c = remap[in.indices[3 * t + 2]];
    if (a != b && b != c && a != c) out.indices.insert(out.indices.end(), {a, b, c});
  }
  return out;
}

MeshPayload exportMesh(IMeshGeometryEngine& engine, const SolidPtr& solid, const char* operation) { return cleanMesh(engine.meshFromSolid(solid, {}, operation)); }

std::string factsText(const MeshPayload& m) {
  MasterBodyDefects d;
  const MasterBodyFacts f = analyzeSolidBody(m, &d);
  return std::to_string(f.componentCount) + " body(ies), watertight " + (f.watertight ? "yes" : "no") + ", manifold " + (f.manifold ? "yes" : "no") + ", volume " + fmt(f.volumeMm3) +
         " mm^3, " + std::to_string(d.degenerateTriangles) + " degenerate triangle(s), " + std::to_string(d.openEdges) + " open edge(s), " + std::to_string(d.nonManifoldEdges) + " non-manifold edge(s)";
}

std::string axisText(const V3& u) { return "(" + fmt(u[0]) + ", " + fmt(u[1]) + ", " + fmt(u[2]) + ")"; }

MeshPayload rotatedMesh(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Frame& frame) {
  MeshPayload m;
  m.positions.resize(positions.size());
  for (std::size_t i = 0; i < positions.size() / 3; ++i) {
    const V3 p = frame.apply({positions[3 * i], positions[3 * i + 1], positions[3 * i + 2]});
    m.positions[3 * i] = p[0];
    m.positions[3 * i + 1] = p[1];
    m.positions[3 * i + 2] = p[2];
  }
  m.indices = indices;
  return m;
}

MeshPayload mapMesh(const MeshPayload& in, const std::function<V3(const V3&)>& f) {
  MeshPayload out = in;
  for (std::size_t i = 0; i < in.positions.size() / 3; ++i) {
    const V3 p = f({in.positions[3 * i], in.positions[3 * i + 1], in.positions[3 * i + 2]});
    out.positions[3 * i] = p[0];
    out.positions[3 * i + 1] = p[1];
    out.positions[3 * i + 2] = p[2];
  }
  return out;
}

Bounds3 boundsFromCorners(double x0, double y0, double z0, double x1, double y1, double z1) { return {{x0, y0, z0}, {x1, y1, z1}}; }

struct Geometry {
  std::string label;
  SolidPtr solid;
  MeshPayload mesh;
  MasterBodyFacts facts;
};

}  // namespace

PlanarAxisEvaluation evaluatePlanarAxis(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis, double slidingSine) {
  const TriSet t = buildTriSet(positions, indices);
  const V3 u = unit(toV3(axis));
  return evaluateFromScan(scanAxis(t, u, slidingSine), u, inputResolution(t));
}

namespace {

/// Whether a box standing on the print bed fits the build volume, as it is or turned a quarter turn about the vertical.
bool fitsPrintBed(double width, double depth, double height, const Point3& build) {
  return height <= build.z && ((width <= build.x && depth <= build.y) || (depth <= build.x && width <= build.y));
}

double workingWallFor(const MasterProcessProfile& profile, const Bounds3& b) {
  const double extent = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z});
  return profile.workingWallMm.value_or(std::clamp(0.15 * extent, 10.0, 25.0));
}

/// A point near the top of the product and a radius such that the final-cast inlet channel's base disc lies wholly inside the product (see the comment where it is used).
struct Inlet { double x = 0, y = 0, baseZ = 0, radius = 0; };

std::optional<Inlet> findInlet(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, double apexZ, double extent, double sprueR, const MasterMoldEngineHooks& hooks) {
  std::optional<Inlet> inlet;
  // A cheap test before the Boolean: a disc wholly inside the product has its centre and rim inside it. Vertical rays over a tree of the triangles' footprints
  // answer that; a ray that grazes an edge proves nothing and lets the Boolean decide. This only ever skips positions the Boolean would refuse.
  std::vector<AlignedBox> boxes(partMesh.triangleCount());
  for (std::size_t t = 0; t < boxes.size(); ++t)
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t v = partMesh.indices[3 * t + k];
      for (std::size_t a = 0; a < 3; ++a) {
        const double x = partMesh.positions[3 * v + a];
        boxes[t].lo[a] = k == 0 ? x : std::min(boxes[t].lo[a], x);
        boxes[t].hi[a] = k == 0 ? x : std::max(boxes[t].hi[a], x);
      }
    }
  const BoxTree tree(boxes);
  const auto surelyOutside = [&](double x, double y, double z) {
    int above = 0;
    bool unsure = false;
    tree.query({{x, y, z}, {x, y, kInf}}, [&](std::uint32_t t) {
      const double* a = &partMesh.positions[3 * partMesh.indices[3 * t]];
      const double* b = &partMesh.positions[3 * partMesh.indices[3 * t + 1]];
      const double* c = &partMesh.positions[3 * partMesh.indices[3 * t + 2]];
      const double turn = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
      const double* corner[3] = {a, b, c};
      double weight[3];
      for (int e = 0; e < 3; ++e) {
        const double *p = corner[(e + 1) % 3], *q = corner[(e + 2) % 3];
        weight[e] = turn != 0 ? ((q[0] - p[0]) * (y - p[1]) - (q[1] - p[1]) * (x - p[0])) / turn : -1.0;
      }
      if (turn == 0 || std::min({weight[0], weight[1], weight[2]}) < -1e-9) return true;  // beside the footprint
      const double hit = weight[0] * a[2] + weight[1] * b[2] + weight[2] * c[2];
      if (std::min({weight[0], weight[1], weight[2]}) < 1e-9 || std::fabs(hit - z) < 1e-9 * std::max(1.0, extent)) unsure = true;
      else if (hit > z) ++above;
      return true;
    });
    return !unsure && above % 2 == 0;
  };
  const auto discCouldFit = [&](double x, double y, double z, double r) {
    if (surelyOutside(x, y, z)) return false;
    for (int k = 0; k < 8; ++k) {
      const double angle = kPi / 4 * k + 0.1;
      if (surelyOutside(x + 0.97 * r * std::cos(angle), y + 0.97 * r * std::sin(angle), z)) return false;
    }
    return true;
  };
    {
      std::vector<std::pair<double, double>> spots;
      const double topBand = apexZ - 1e-6 * extent;
      double cx = 0, cy = 0;
      int n = 0;
      for (std::size_t i = 0; i < partMesh.vertexCount(); ++i)
        if (partMesh.positions[3 * i + 2] >= topBand) {
          cx += partMesh.positions[3 * i];
          cy += partMesh.positions[3 * i + 1];
          ++n;
        }
      spots.push_back({cx / n, cy / n});
      for (std::size_t i = 0; i < partMesh.vertexCount() && spots.size() < 12; ++i)
        if (partMesh.positions[3 * i + 2] >= topBand) spots.push_back({partMesh.positions[3 * i], partMesh.positions[3 * i + 1]});
      // The faces near the top, spread over the whole top: a flat top with a bore or teeth has room only in some places, and the first faces of a mesh are
      // all in one corner of it.
      {
        std::vector<std::pair<double, double>> nearTop;
        for (std::size_t t = 0; t < partMesh.triangleCount(); ++t) {
          double x = 0, y = 0, zMin = kInf;
          for (int k = 0; k < 3; ++k) {
            const std::size_t vi = partMesh.indices[3 * t + static_cast<std::size_t>(k)];
            x += partMesh.positions[3 * vi] / 3;
            y += partMesh.positions[3 * vi + 1] / 3;
            zMin = std::min(zMin, partMesh.positions[3 * vi + 2]);
          }
          if (zMin >= apexZ - 0.05 * extent) nearTop.push_back({x, y});
        }
        const std::size_t want = 48;
        const std::size_t stride = std::max<std::size_t>(1, nearTop.size() / want);
        for (std::size_t i = 0; i < nearTop.size() && spots.size() < 12 + want; i += stride) spots.push_back(nearTop[i]);
      }
      for (const double scaleR : {1.0, 0.6, 0.35}) {
        const double r = std::max(1.2, sprueR * scaleR);
        for (const double depthR : {0.5, 1.0, 2.0}) {
          for (const auto& [x, y] : spots) {
            throwIfCancelled(hooks);
            const double baseZ = apexZ - depthR * r;
            if (!discCouldFit(x, y, baseZ - 0.1, r)) continue;
            const SolidPtr slab = engine.cylinder(r, 0.2, 32, {0, 0, 1}, {x, y, baseZ - 0.2});
            const SolidPtr inside = engine.intersect(slab, part);
            if (!inside->isEmpty() && inside->volume() >= 0.999 * slab->volume()) {
              inlet = Inlet{x, y, baseZ - 0.2, r};
              break;
            }
          }
          if (inlet) break;
        }
        if (inlet) break;
      }
    }
  return inlet;
}

/// Builds, inverts and verifies one candidate. Never throws except for cancellation.
BuildResult buildCandidateUnguarded(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const Candidate& cand, double toleranceMm, double reachMm,
                                    const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult result;
  try {
    const Frame frame = frameForAxis(cand.axis);
    MeshPayload pullMesh = rotatedMesh(seed.sourceMesh.positions, seed.sourceMesh.indices, frame);
    // A face that lies on the seam only to within the input's own float32 resolution is put exactly on it, so the Boolean construction meets coplanar faces
    // instead of microscopic slivers that would leave pin-holes in the halves. This moves a vertex by at most `reachMm` (the input resolution).
    int snapped = 0;
    for (std::size_t i = 0; i < pullMesh.vertexCount(); ++i) {
      double& z = pullMesh.positions[3 * i + 2];
      if (!cand.field && z != cand.seamMm && std::fabs(z - cand.seamMm) <= reachMm) {
        z = cand.seamMm;
        ++snapped;
      }
    }
    const SolidPtr part = engine.solidFromMesh(pullMesh, toleranceMm, "Mesh preparation");
    const Bounds3 pb = part->bounds();
    const double extent = std::max({pb.max.x - pb.min.x, pb.max.y - pb.min.y, pb.max.z - pb.min.z});
    const bool curved = cand.field != nullptr;
    const double c = curved ? cand.field->hMean : cand.seamMm;
    const double hLo = curved ? cand.field->hMin : c, hHi = curved ? cand.field->hMax : c;
    const double wall = workingWallFor(profile, pb);
    const double sprueR = profile.sprueRadiusMm.value_or(std::clamp(0.04 * extent, 3.0, 8.0));
    const double keyR = profile.keyRadiusMm, keyH = profile.keyHeightMm, clr = profile.keyClearanceMm;
    if (wall < 2 * (keyR + clr) + 2) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the working-mold margin is too small for the registration keys.", {}, "registration_keys")};

    // ---- working halves, pull frame (+Z is half A's pull) ----
    throwIfCancelled(hooks);
    emit("building_working_halves", "building the two working-mold halves");
    const Bounds3 env = boundsFromCorners(pb.min.x - wall, pb.min.y - wall, pb.min.z - wall, pb.max.x + wall, pb.max.y + wall, pb.max.z + wall);
    const SolidPtr envBox = engine.box(env);
    // Does the master fit the printer? Known from the envelope alone, long before the Booleans: each master is the envelope plus the master wall on every side,
    // standing on its base, filled up to the far end of its half plus the freeboard. Refusing here lets a model whose masters are too big be cut into pieces
    // that fit, instead of building two giant masters first.
    if (seed.printerBuildVolume) {
      const Point3& bv = *seed.printerBuildVolume;
      const double mw = profile.masterWallMm, baseT = std::max(profile.masterBaseMm, keyH + clr + 3.0), free = profile.freeboardMm;
      const double width = env.max.x - env.min.x + 2 * mw, depth = env.max.y - env.min.y + 2 * mw;
      const double heightA = baseT + (env.max.z - hLo) + free, heightB = baseT + (hHi - env.min.z) + free;
      for (const auto& [name, height] : {std::pair<const char*, double>{"Master A", heightA}, std::pair<const char*, double>{"Master B", heightB}})
        if (!fitsPrintBed(width, depth, height, bv))
          return {std::nullopt, failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None, std::string(name) + " does not fit the printer build volume (" + fmt(width) + " x " + fmt(depth) + " x " + fmt(height) + " mm against " + fmt(bv.x) + " x " + fmt(bv.y) + " x " + fmt(bv.z) + " mm).", {}, "printer_volume")};
    }

    SolidPtr wa, wb;
    if (!curved) {
      const SolidPtr halfBoxA = engine.box(boundsFromCorners(env.min.x, env.min.y, c, env.max.x, env.max.y, env.max.z));
      const SolidPtr halfBoxB = engine.box(boundsFromCorners(env.min.x, env.min.y, env.min.z, env.max.x, env.max.y, c));
      // A face of the product that lies ON the seam plane (the end face of a tapered body, the flat bottom of a cup) is the one case where the Boolean kernel
      // cannot open the cavity: a half box minus a part whose end face is tangent to the box's own face leaves a zero-thickness sealed membrane over the
      // footprint (the half then has an enclosed void, and its master comes out as two bodies). The faces on the plane are therefore extended through it,
      // away from the part, by one wall: the solid that is subtracted from the half box then crosses the box's face transversally, which the kernel resolves
      // exactly. A part above the plane (faces on it look down) is extended downward for the upper half box, one below it (faces look up) upward for the lower.
      std::vector<SolidPtr> downward, upward;
      for (std::size_t t = 0; t < pullMesh.triangleCount(); ++t) {
        V3 p[3];
        bool onPlane = true;
        for (int k = 0; k < 3; ++k) {
          const std::size_t vi = pullMesh.indices[3 * t + static_cast<std::size_t>(k)];
          p[k] = {pullMesh.positions[3 * vi], pullMesh.positions[3 * vi + 1], pullMesh.positions[3 * vi + 2]};
          onPlane = onPlane && p[k][2] == c;
        }
        if (!onPlane) continue;
        const double nz = cross(sub(p[1], p[0]), sub(p[2], p[0]))[2];
        if (nz == 0) continue;
        (nz < 0 ? downward : upward).push_back(engine.solidFromMesh(prismMesh(p[0], p[1], p[2], {0, 0, nz < 0 ? -wall : wall}), toleranceMm, "Seam extension"));
      }
      const auto extended = [&](std::vector<SolidPtr>& extension) {
        if (extension.empty()) return part;
        extension.push_back(part);
        return engine.unionOf(extension);
      };
      wa = engine.subtract(halfBoxA, extended(downward));
      wb = engine.subtract(halfBoxB, extended(upward));
    } else {
      // Everything under the height field, one millimetre wider and deeper than the envelope so no face of it lies on a face of the envelope.
      const HeightField& field = *cand.field;
      if (field.x0 > env.min.x - 0.5 || field.y0 > env.min.y - 0.5 || field.xAt(field.nx) < env.max.x + 0.5 || field.yAt(field.ny) < env.max.y + 0.5)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the seam height field does not cover the working-mold envelope.", {}, "seam_field")};
      const SolidPtr below = engine.solidFromMesh(heightFieldBody(field, env.min.z - 1.0), toleranceMm, "Seam body");
      const SolidPtr underSeam = engine.intersect(below, envBox);
      wb = engine.subtract(underSeam, part);
      wa = engine.subtract(engine.subtract(envBox, underSeam), part);
    }


    // Final-cast inlet: a vertical channel from just under the highest level of the part up through the top of half A.
    const MeshPayload partMesh = exportMesh(engine, part, "Mesh export");
    double apexZ = -kInf;
    for (std::size_t i = 0; i < partMesh.vertexCount(); ++i) apexZ = std::max(apexZ, partMesh.positions[3 * i + 2]);
    // The channel's base disc must lie wholly inside the product. Then everything directly below any point of the channel is product or channel, so the
    // channel can never form a blind pocket that catches half A as it lifts (the master's inlet post would otherwise have an underside).
    std::optional<Inlet> inlet = findInlet(engine, part, partMesh, apexZ, extent, sprueR, hooks);
    if (!inlet) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "no point near the top of the product can hold a final-cast inlet channel whose base lies wholly inside the product.", {}, "no_inlet")};
    const double ax = inlet->x, ay = inlet->y, sprueRActual = inlet->radius;
    const SolidPtr sprue = engine.cylinder(sprueRActual, env.max.z - inlet->baseZ + 1.0, 32, {0, 0, 1}, {ax, ay, inlet->baseZ});

    // Registration keys in the flange: A carries male keys 1 and 2 and the socket for 3; B carries the complements. Keys and sockets taper toward the tip
    // by the draft angle, with the same radial clearance at every depth.
    const double inset = wall / 2;
    const V3 keyXY[3] = {{env.min.x + inset, env.min.y + inset, 0}, {env.max.x - inset, env.min.y + inset, 0}, {env.min.x + inset, env.max.y - inset, 0}};
    const double taper = std::tan(std::clamp(profile.keyDraftDeg, 0.0, 15.0) * kPi / 180.0);
    if (!(keyR - (keyH + clr) * taper > 0.5))
      return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the registration keys are too tall for their draft angle and radius.", {}, "registration_keys")};
    // A round body about a vertical axis through the (height, radius) rings, lowest first.
    const auto turned = [&](const std::vector<std::pair<double, double>>& rings, const V3& xy) {
      constexpr std::uint32_t n = 32;
      MeshPayload m;
      std::vector<std::pair<double, double>> distinct;
      for (const auto& r : rings)
        if (distinct.empty() || r.first > distinct.back().first + 1e-9) distinct.push_back(r);
      for (const auto& [z, r] : distinct)
        for (std::uint32_t i = 0; i < n; ++i) m.positions.insert(m.positions.end(), {xy[0] + r * std::cos(2 * kPi * i / n), xy[1] + r * std::sin(2 * kPi * i / n), z});
      const std::uint32_t levels = static_cast<std::uint32_t>(distinct.size());
      for (std::uint32_t i = 1; i + 1 < n; ++i)  // the two caps as fans from a rim point: no more triangles than the shape needs
        m.indices.insert(m.indices.end(), {0u, i + 1, i, (levels - 1) * n, (levels - 1) * n + i, (levels - 1) * n + i + 1});
      for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint32_t j = (i + 1) % n;
        for (std::uint32_t l = 0; l + 1 < levels; ++l)
          m.indices.insert(m.indices.end(), {l * n + i, l * n + j, (l + 1) * n + j, l * n + i, (l + 1) * n + j, (l + 1) * n + i});
      }
      return engine.solidFromMesh(m, toleranceMm, "Registration key");
    };
    wa = engine.subtract(wa, sprue);
    // Under each key the seam may slope a little: the key stands from its lowest to its highest point (a flat seam is one value).
    std::pair<double, double> keyZ[3];
    for (int k = 0; k < 3; ++k) keyZ[k] = curved ? heightRange(*cand.field, keyXY[k][0], keyXY[k][1], keyR + clr + 0.5) : std::pair<double, double>{c, c};
    const auto pinDown = [&](int k) {  // A's pins 1 and 2 reach down into B
      return turned({{keyZ[k].first - keyH, keyR - keyH * taper}, {keyZ[k].first, keyR}, {keyZ[k].second + 0.5, keyR}}, keyXY[k]);
    };
    const auto socketDown = [&](int k) {
      return turned({{keyZ[k].first - keyH - clr, keyR + clr - (keyH + clr) * taper}, {keyZ[k].first, keyR + clr}, {keyZ[k].second + 0.1, keyR + clr}}, keyXY[k]);
    };
    // B's pin 3 reaches up into A.
    const SolidPtr socketUp = turned({{keyZ[2].first - 0.1, keyR + clr}, {keyZ[2].second, keyR + clr}, {keyZ[2].second + keyH + clr, keyR + clr - (keyH + clr) * taper}}, keyXY[2]);
    const SolidPtr pinUp = turned({{keyZ[2].first - 0.5, keyR}, {keyZ[2].second, keyR}, {keyZ[2].second + keyH, keyR - keyH * taper}}, keyXY[2]);
    wa = engine.subtract(wa, socketUp);
    wa = engine.unionOf({wa, pinDown(0), pinDown(1)});
    wb = engine.subtract(wb, socketDown(0));
    wb = engine.subtract(wb, socketDown(1));
    wb = engine.unionOf({wb, pinUp});
    if (wa->isEmpty() || wb->isEmpty() || !wa->isValid() || !wb->isValid())
      return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the working-mold Boolean construction produced an empty or invalid half.", {}, "kernel")};

    int slivers = 0;
    double sliverVolume = 0;
    if (curved && cand.field->adaptive) {
      // Where the seam passes within the thin-column tolerance of a knife edge the Boolean leaves disconnected specks (down to 1e-9 mm^3) of mold on the wrong side
      // of it. They are not mold anyone could fill, so they are dropped, counted and reported; anything that is not a speck still fails the single-solid check.
      for (SolidPtr* half : {&wa, &wb}) {
        const MeshPayload before = exportMesh(engine, *half, "Working half");
        int dropped = 0;
        double droppedVolume = 0;
        const MeshPayload cleaned = withoutSlivers(before, 1e-3, dropped, droppedVolume);
        if (dropped == 0) continue;
        slivers += dropped;
        sliverVolume += droppedVolume;
        *half = engine.solidFromMesh(cleaned, toleranceMm, "Working half without specks");
      }
    }
    Geometry A{"Working half A", wa, exportMesh(engine, wa, "Working half A"), {}}, B{"Working half B", wb, exportMesh(engine, wb, "Working half B"), {}};
    A.facts = analyzeSolidBody(A.mesh);
    B.facts = analyzeSolidBody(B.mesh);
    for (const Geometry* g : {&A, &B}) {
      if (g->facts.componentCount != 1 || !g->facts.watertight || !g->facts.manifold || !(g->facts.volumeMm3 > 0))
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                        g->label + " is not a single closed solid for this seam (" + factsText(g->mesh) + "); " + bodyVolumes(g->mesh) + (pinchEdges(g->mesh).find("0 pinched") == 0 ? "" : "; " + pinchEdges(g->mesh)) + ".", {}, "not_single_closed_solid")};
    }

    // ---- masters ----
    throwIfCancelled(hooks);
    emit("inverting_masters", "inverting each half into its own master");
    const double baseT = std::max(profile.masterBaseMm, keyH + clr + 3.0);
    const double mw = profile.masterWallMm, free = profile.freeboardMm;
    Affine tA;
    tA.m = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, baseT - hLo};  // the lowest point of the seam sits on the base
    Affine tB;
    tB.m = {1, 0, 0, 0, -1, 0, 0, 0, -1, 0, 0, hHi + baseT};  // half-turn about X: parting face down, impression up; a proper rotation
    struct MasterBuild {
      SolidPtr pourHalf, solid;
      MeshPayload mesh, pourHalfMesh;
      MasterBodyFacts facts;
      double fillTop = 0, fillVolume = 0, headVolume = 0;
      Bounds3 envelope;
    };
    const auto invert = [&](const SolidPtr& half, const Affine& t, const char* name) {
      MasterBuild m;
      m.pourHalf = engine.transform(half, t.m);
      m.pourHalfMesh = exportMesh(engine, m.pourHalf, name);
      // The headspace box sits on the pour half's top face and shares its four side faces. Its extents are taken from the transformed half itself, not
      // recomputed from the envelope and the lift (the same numbers reached by a different sum of doubles can differ in the last bit), so that its faces are
      // exactly the half's faces: a union of two boxes whose faces only almost coincide leaves a zero-thickness sheet between them, which the master then
      // carries as a pair of coincident triangles (pinched edges at the fill level; found on a curved-seam wavy plate).
      const Bounds3 pour = m.pourHalf->bounds();
      m.fillTop = pour.max.z;
      const Bounds3 tool = boundsFromCorners(pour.min.x - mw, pour.min.y - mw, 0, pour.max.x + mw, pour.max.y + mw, m.fillTop + free);
      m.envelope = tool;
      const SolidPtr head = engine.box(boundsFromCorners(pour.min.x, pour.min.y, m.fillTop, pour.max.x, pour.max.y, m.fillTop + free));
      m.headVolume = head->volume();
      const SolidPtr fill = engine.unionOf({m.pourHalf, head});
      m.solid = engine.subtract(engine.box(tool), fill);
      m.mesh = exportMesh(engine, m.solid, name);
      m.facts = analyzeSolidBody(m.mesh);
      m.fillVolume = engine.box(tool)->volume() - m.facts.volumeMm3 - m.headVolume;
      return m;
    };
    MasterBuild mA = invert(wa, tA, "Master A");
    MasterBuild mB = invert(wb, tB, "Master B");

    MasterMoldPlan plan;
    plan.sourceGeometryVersion = seed.sourceGeometryVersion;
    plan.seam.pullAxis = toPoint(cand.axis);
    plan.seam.planeOffsetMm = c;
    if (curved) {
      plan.seam.kind = "height-field";
      plan.seam.description = "curved parting surface z = h(x, y) along " + axisText(cand.axis) + ", " + std::to_string(cand.field->nx) + " x " + std::to_string(cand.field->ny) +
                              " cells, spanning " + fmt(hLo) + " to " + fmt(hHi) + " mm (mean " + fmt(c) + "); the seam keeps at least " + (std::isfinite(cand.field->minClearanceMm) ? fmt(cand.field->minClearanceMm) : std::string("(unbounded)")) + " mm from the faces that bound its columns, " + std::to_string(cand.field->touchingVertices) + " grid vertices within 1e-6 mm of one";
    } else {
      plan.seam.kind = "planar";
      plan.seam.description = "flat parting plane at " + fmt(c) + " mm along " + axisText(cand.axis) + "; seam interval width " + fmt(cand.widthMm) + " mm";
    }
    MasterBuild* builds[2] = {&mA, &mB};
    Geometry* halves[2] = {&A, &B};
    for (int i = 0; i < 2; ++i) {
      MasterBuild& m = *builds[i];
      const std::string tool = masterToolName(static_cast<MasterToolId>(i));
      if (m.facts.componentCount != 1 || !m.facts.watertight || !m.facts.manifold || !(m.facts.volumeMm3 > 0))
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, tool + " is not a single closed printable solid (" + factsText(m.mesh) + "); " + bodyVolumes(m.mesh) + (pinchEdges(m.mesh).find("0 pinched") == 0 ? "" : "; " + pinchEdges(m.mesh)) + ".", {}, "not_single_closed_solid")};
      const double expected = halves[i]->facts.volumeMm3;
      if (std::fabs(m.fillVolume - expected) > 1e-6 * expected + 1e-6)
        return {std::nullopt, failureOf(MasterOutcomeCode::InternalError, MasterReleaseStage::None,
                                        tool + ": the fill domain reconstructed from the master (" + fmt(m.fillVolume) + " mm^3) does not match its working half (" + fmt(expected) + " mm^3).")};
      if (seed.printerBuildVolume) {
        const Point3& bv = *seed.printerBuildVolume;
        if (!fitsPrintBed(m.facts.bounds.max.x - m.facts.bounds.min.x, m.facts.bounds.max.y - m.facts.bounds.min.y, m.facts.bounds.max.z - m.facts.bounds.min.z, bv))
          return {std::nullopt, failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None, tool + " does not fit the printer build volume.", {}, "printer_volume")};
      }
    }

    // ---- containment, measured on the finished masters: one open space to pour into, inside walls and floor of at least what was declared ----
    double measuredWall[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
      throwIfCancelled(hooks);
      const MasterContainment held = inspectMasterContainment(engine, builds[i]->solid);
      const std::string tool = masterToolName(static_cast<MasterToolId>(i));
      if (held.fillBodies != 1 || !held.openAtTop || held.wallMm < mw - 0.01 || held.floorMm < baseT - keyH - clr - 0.01)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                        tool + " would not hold the mold-making material: " + std::to_string(held.fillBodies) + " separate fill space(s), " + (held.openAtTop ? "open" : "closed") +
                                            " at the top, walls " + fmt(held.wallMm) + " mm, floor " + fmt(held.floorMm) + " mm.",
                                        {}, "containment")};
      measuredWall[i] = std::min(held.wallMm, held.floorMm);
    }

    // ---- release verification on the final solids ----
    throwIfCancelled(hooks);
    emit("verifying_release", "sweeping each release motion over the final solids");
    double sliding = 0;
    const Point3 up = toPoint(cand.axis), down = toPoint(scaled(cand.axis, -1));
    const auto record = [&](MasterReleaseStage stage, MasterToolId subject, const Point3& dir, const SweepOutcome& s, const std::string& what) -> std::optional<MasterFailure> {
      MasterReleaseCheck chk;
      chk.stage = stage;
      chk.subject = subject;
      chk.verification = s.verification;
      chk.direction = dir;
      chk.marginMm = 0;
      chk.method = "translation-sweep (opposing faces extruded back over the moving solid, exact intersection)";
      chk.note = what + ": " + std::to_string(s.opposingFaces) + " opposing face(s)" + (s.slidingAreaMm2 > 0 ? ", " + fmt(s.slidingAreaMm2) + " mm^2 zero-draft sliding contact" : "") +
                 (s.filmContactMm3 > 0 ? "; " + fmt(s.filmContactMm3) + " mm^3 of overlap counted as contact (films up to " + fmt(s.filmLimitMm) + " mm)" : "") +
                 (s.note.empty() ? "" : "; " + s.note);
      emit("verifying_release", chk.note + " [" + fmt(s.elapsedMs) + " ms]");
      sliding += s.slidingAreaMm2;
      plan.releaseChecks.push_back(chk);
      if (s.verification == MasterVerification::Blocked) return failureOf(MasterOutcomeCode::BlockedRelease, stage, what + " is blocked: " + s.note, {}, "swept_overlap");
      if (s.verification == MasterVerification::Unverified) return failureOf(MasterOutcomeCode::UnresolvedVerification, stage, what + " could not be certified: " + s.note, {}, s.kernelStalled ? "kernel_stalled" : "sweep_interval");
      return std::nullopt;
    };
    const double thinFilm = (curved && cand.field->adaptive) ? 2 * profile.thinColumnToleranceMm : 0.0;  // an adaptive seam's declared residual counts as contact, not as interference
    // The six release checks are independent but run one after another, each on its own worker threads (see verifySweep). Running the six at the same time was
    // tried and removed: on a thin-column holdout fixture (a knife-edge lens, seed b64283d5...) it crashed the process with an access violation in the kernel on
    // every run (3 of 3 and 1 more with chunk threads off), while the same fixture ran cleanly with the sweeps in sequence (chunk threads on, 1 run; all threads off, 2 runs), even with each worker holding a private
    // copy of the moving solid. The kernel is evidently not safe for that much concurrency on solids shared between the sweeps (the product moves in two of them).
    // A check that fails ends the plan at its own record() call, so the later ones are not run (deferred futures are evaluated only when asked for).
    const auto launchSweep = [&](auto&& body) { return std::async(std::launch::deferred, std::forward<decltype(body)>(body)); };
    auto sweepAOutOfMasterA = launchSweep([&] { return verifySweep(engine, mA.pourHalf, mA.pourHalfMesh, 1, {&mA.mesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    auto sweepBOutOfMasterB = launchSweep([&] { return verifySweep(engine, mB.pourHalf, mB.pourHalfMesh, 1, {&mB.mesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    auto sweepHalfA = launchSweep([&] { return verifySweep(engine, wa, A.mesh, 1, {&B.mesh, &partMesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    auto sweepHalfB = launchSweep([&] { return verifySweep(engine, wb, B.mesh, -1, {&A.mesh, &partMesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    auto sweepProductUp = launchSweep([&] { return verifySweep(engine, part, partMesh, 1, {&B.mesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    auto sweepProductDown = launchSweep([&] { return verifySweep(engine, part, partMesh, -1, {&A.mesh}, profile, toleranceMm, reachMm, hooks, thinFilm); });
    if (auto f = record(MasterReleaseStage::MasterToWorkingMold, MasterToolId::A, up, sweepAOutOfMasterA.get(), "working half A out of Master A")) return {std::nullopt, *f};
    if (auto f = record(MasterReleaseStage::MasterToWorkingMold, MasterToolId::B, down, sweepBOutOfMasterB.get(), "working half B out of Master B")) return {std::nullopt, *f};
    // Mating halves must not overlap each other or the product, and the assembled halves must come apart. An overlap that is a film no thicker than the
    // kernel's resolution laid over a face is contact (the halves and the product share faces by construction), not interference.
    double matingContact = 0;  // overlap of the assembled bodies counted as contact
    const auto interference = [&](const SolidPtr& s) {
      if (s->isEmpty() || s->volume() <= profile.clearVolumeMm3) return 0.0;
      if (!isContactFilm(exportMesh(engine, s, "Mating overlap"), s->volume(), std::max(2 * toleranceMm, thinFilm))) return s->volume();
      matingContact += s->volume();
      return 0.0;
    };
    const double overlap = interference(engine.intersect(wa, wb)) + interference(engine.intersect(wa, part)) + interference(engine.intersect(wb, part));
    if (overlap > 0)
      return {std::nullopt, failureOf(MasterOutcomeCode::BlockedRelease, MasterReleaseStage::WorkingMoldAssembly, "the assembled halves and the product overlap by " + fmt(overlap) + " mm^3.", {}, "assembly_overlap")};
    if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, MasterToolId::A, up, sweepHalfA.get(), "working half A off half B and the product")) return {std::nullopt, *f};
    if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, MasterToolId::B, down, sweepHalfB.get(), "working half B off half A and the product")) return {std::nullopt, *f};
    if (auto f = record(MasterReleaseStage::ProductRelease, MasterToolId::A, up, sweepProductUp.get(), "product out of half B")) return {std::nullopt, *f};
    if (auto f = record(MasterReleaseStage::ProductRelease, MasterToolId::B, down, sweepProductDown.get(), "product out of half A")) return {std::nullopt, *f};

    // ---- reproduction fidelity: the assembled halves must leave exactly the product plus the inlet ----
    throwIfCancelled(hooks);
    emit("finalizing", "measuring reproduction fidelity");
    const Bounds3 region = boundsFromCorners(pb.min.x - 1, pb.min.y - 1, pb.min.z - 1, pb.max.x + 1, pb.max.y + 1, pb.max.z + 1);
    const SolidPtr regionBox = engine.box(region);
    const SolidPtr recon = engine.intersect(engine.subtract(envBox, engine.unionOf({wa, wb})), regionBox);
    const SolidPtr reference = engine.intersect(engine.unionOf({part, sprue}), regionBox);
    const SolidPtr reconOnly = engine.subtract(recon, reference), referenceOnly = engine.subtract(reference, recon);
    const double xorVolume = (reconOnly->isEmpty() ? 0 : reconOnly->volume()) + (referenceOnly->isEmpty() ? 0 : referenceOnly->volume());
    plan.fidelity.toleranceMm = profile.fidelityToleranceMm;
    plan.fidelity.meanDeviationMm = xorVolume / std::max(meshArea(partMesh), 1e-12);
    if (!recon->isEmpty() && !reference->isEmpty())
      plan.fidelity.sampledMaxDeviationMm = sampledSurfaceDeviationMm(exportMesh(engine, recon, "Fidelity reproduction"), exportMesh(engine, reference, "Fidelity reference"), kFidelitySamples);
    plan.fidelity.measured = true;
    plan.fidelity.method = "xor-volume-per-product-area (assembled halves vs product + inlet, excluding the flange keys)";

    // ---- assemble the contract ----
    const Affine fromModel = fromFrame(frame);
    const auto toModel = [&](const V3& p) { return frame.inverse(p); };
    for (int i = 0; i < 2; ++i) {
      const MasterBuild& m = *builds[i];
      const auto id = static_cast<MasterToolId>(i);
      MasterTool& tool = plan.masters[static_cast<std::size_t>(i)];
      tool.id = id;
      tool.name = masterToolName(id);
      tool.mesh = m.mesh;
      tool.facts = m.facts;
      tool.printFromModel = toColumnMajor4(compose(i == 0 ? tA : tB, fromModel));
      tool.pourDirection = {0, 0, 1};
      tool.fillVolumeMm3 = m.fillVolume;
      tool.minimumWallMm = measuredWall[i];
      tool.registrationFeatureIds = i == 0 ? std::vector<std::string>{"A:pit-key-1", "A:pit-key-2", "A:pin-key-3"} : std::vector<std::string>{"B:pin-key-1", "B:pin-key-2", "B:pit-key-3"};
      tool.ventFeatureIds = {i == 0 ? "A:inlet-post" : "B:none"};
      if (i == 1) tool.ventFeatureIds.clear();
      VirtualWorkingHalf& half = plan.halves[static_cast<std::size_t>(i)];
      half.id = id;
      half.name = halves[i]->label;
      half.mesh = mapMesh(halves[i]->mesh, toModel);
      half.facts = analyzeSolidBody(half.mesh);
      half.releaseDirection = i == 0 ? up : down;
      plan.materials[static_cast<std::size_t>(i)] = estimateMasterMaterial(id, m.fillVolume, profile.wasteMargin, profile.workingMoldDensityGPerCm3);
      // A master that fits the printer only with its footprint turned is handed over already turned (a quarter turn about the vertical through its middle,
      // after the release checks, which a rotation of the whole tool and its half together does not change).
      if (seed.printerBuildVolume) {
        const double width = m.facts.bounds.max.x - m.facts.bounds.min.x, depth = m.facts.bounds.max.y - m.facts.bounds.min.y;
        if (width > seed.printerBuildVolume->x || depth > seed.printerBuildVolume->y) {
          const double cx = 0.5 * (m.facts.bounds.min.x + m.facts.bounds.max.x), cy = 0.5 * (m.facts.bounds.min.y + m.facts.bounds.max.y);
          Affine turn;
          turn.m = {0, 1, 0, -1, 0, 0, 0, 0, 1, cx + cy, cy - cx, 0};
          for (std::size_t v = 0; v < tool.mesh.vertexCount(); ++v) {
            const V3 p = turn.apply({tool.mesh.positions[3 * v], tool.mesh.positions[3 * v + 1], tool.mesh.positions[3 * v + 2]});
            for (std::size_t a = 0; a < 3; ++a) tool.mesh.positions[3 * v + a] = p[a];
          }
          tool.facts = analyzeSolidBody(tool.mesh);
          tool.printFromModel = toColumnMajor4(compose(turn, compose(i == 0 ? tA : tB, fromModel)));
          plan.warnings.push_back(tool.name + " is turned a quarter turn about the vertical to fit the print bed.");
        }
      }
    }

    // Printed base down, a face turned down more than 45 degrees from vertical above the bed needs support.
    for (int i = 0; i < 2; ++i) {
      const MeshPayload& m = plan.masters[static_cast<std::size_t>(i)].mesh;
      double steep = 0;
      for (std::size_t t = 0; t < m.triangleCount(); ++t) {
        V3 p[3];
        for (std::size_t k = 0; k < 3; ++k) {
          const std::size_t v = m.indices[3 * t + k];
          p[k] = {m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]};
        }
        const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
        const double len = norm(cr);
        if (len > 0 && cr[2] / len < -0.7072 && std::max({p[0][2], p[1][2], p[2][2]}) > 0.01) steep += 0.5 * len;
      }
      if (steep > 1.0) plan.warnings.push_back(plan.masters[static_cast<std::size_t>(i)].name + ": " + fmt(steep) + " mm^2 of overhang steeper than 45 degrees needs print support.");
    }

    // The fill domain of each master is open to the air and nothing in it faces down: no overhang to trap air while the mold-making material is poured.
    for (int i = 0; i < 2; ++i) {
      const MasterBuild& m = *builds[i];
      double downArea = 0;
      for (std::size_t t = 0; t < m.mesh.triangleCount(); ++t) {
        V3 p[3];
        for (int k = 0; k < 3; ++k) {
          const std::size_t vi = m.mesh.indices[3 * t + static_cast<std::size_t>(k)];
          p[k] = {m.mesh.positions[3 * vi], m.mesh.positions[3 * vi + 1], m.mesh.positions[3 * vi + 2]};
        }
        const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
        const double len = norm(cr);
        if (len > 0 && cr[2] / len < -profile.slidingSine && std::max({p[0][2], p[1][2], p[2][2]}) > 1e-9) downArea += 0.5 * len;
      }
      if (downArea > 1e-9) plan.warnings.push_back(std::string(masterToolName(static_cast<MasterToolId>(i))) + ": " + fmt(downArea) + " mm^2 of downward-facing surface above the print bed could trap air while filling.");
    }
    const std::vector<V3> maxima = localCeilingMaxima(partMesh, {ax, ay, 0}, sprueRActual);
    if (!maxima.empty())
      plan.warnings.push_back(std::to_string(maxima.size()) + " local high point(s) of the product cavity are not served by the inlet; air could be trapped there during the final cast (add a vent).");
    if (snapped > 0) plan.warnings.push_back(std::to_string(snapped) + " vertex(es) within " + fmt(reachMm) + " mm of the seam (the input's own float32 resolution) were placed exactly on it.");
    if (sliding > 0)
      plan.warnings.push_back(fmt(sliding) + " mm^2 of faces are parallel to the release motion (zero draft). They slide without interference in the digital model, but friction, adhesion and shrinkage can bind them in practice.");
    plan.residualUncertainty = {
        "Digital validation only: shrinkage, adhesion, print quality, release-agent behaviour and material properties are not modelled.",
        "Release is verified for translation along one axis per half; other release motions were not searched.",
        "Air entrapment is assessed geometrically (no fluid simulation); working-mold vents beyond the inlet are not generated.",
        "The working-mold material, the master print material and the final cast material are three separate roles; none is assumed flexible."};
    if (matingContact > 0)
      plan.residualUncertainty.push_back(fmt(matingContact) + " mm^3 of overlap between the assembled halves and the product was counted as contact (films up to " + fmt(std::max(2 * toleranceMm, thinFilm)) + " mm).");
    if (plan.fidelity.sampledMaxDeviationMm >= 0)
      plan.residualUncertainty.push_back("Farthest sampled point between the reproduced and source surfaces: " + fmt(plan.fidelity.sampledMaxDeviationMm) + " mm (finite samples, not a bound).");
    if (curved) plan.residualUncertainty.push_back("The parting surface is a piecewise-linear height field on a " + std::to_string(cand.field->nx) + " x " + std::to_string(cand.field->ny) + " grid; its release was verified on the built solids, but the seam leaves a faceted line on the cast product.");
    if (curved && cand.field->adaptive)
      plan.residualUncertainty.push_back("The seam grid is refined (" + std::to_string(cand.field->leafCount) + " cells, the smallest " + fmt(cand.field->finestCellMm) + " mm) where the product's columns are thinner than the base grid resolves. In " +
                                         std::to_string(cand.field->residualVertices) + " grid vertices the seam cannot clear the product's surface on both sides, by up to " + fmt(cand.field->residualGapMm) + " mm (target " +
                                         fmt(profile.thinColumnToleranceMm) + " mm, accepted up to " + fmt(2 * profile.thinColumnToleranceMm) + " mm at the finest cell): there it cuts through the surface by up to half of that. " + std::to_string(slivers) + " disconnected speck(s) of mold, " + fmt(sliverVolume) +
                                         " mm^3 in all, were removed from the working halves.");
    plan.fingerprint = "master-plan:" + finishHash(hashText(seed.seedId + "|" + seed.sourceGeometryVersion + "|" + axisText(cand.axis) + "|" + fmt(c) + "|" + fmt(mA.fillVolume) + "|" + fmt(mB.fillVolume)));
    result.plan = std::move(plan);
  } catch (const CodedError& error) {
    if (isJobStop(error)) throw;
    result.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, std::string("geometry kernel failure: ") + error.what(), {}, "kernel");
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& error) {
    result.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, std::string("geometry kernel failure: ") + error.what(), {}, "kernel");
  }
  return result;
}

/// buildCandidate with a guard against a hardware fault in the geometry kernel: the faulting candidate is reported as a construction failure ("kernel_fault") and the
/// search goes on with the next one, instead of the process ending (see MasterGuard.h).
BuildResult buildCandidate(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const Candidate& cand, double toleranceMm, double reachMm,
                           const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult built;
  unsigned long fault = 0;
  if (runGuarded([&] { built = buildCandidateUnguarded(engine, seed, profile, cand, toleranceMm, reachMm, hooks, emit); }, &fault)) return built;
  char code[24];
  std::snprintf(code, sizeof code, "0x%08lX", fault);
  BuildResult failed;
  failed.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                             std::string("the geometry kernel faulted (exception code ") + code + ") while building and verifying this candidate; the candidate was abandoned and nothing from it was used.", {}, "kernel_fault");
  return failed;
}

/// The edge-connected bodies of a mesh: which body each triangle is in, and each body's signed volume and bounding-box diagonal.
struct BodySplit {
  std::vector<std::size_t> bodyOfTriangle;
  std::vector<double> volume, diagonal;
  std::vector<Bounds3> bounds;
};

BodySplit splitBodies(const MeshPayload& m) {
  std::map<std::tuple<float, float, float>, std::uint32_t> ids;
  std::vector<std::uint32_t> canon(m.vertexCount());
  for (std::size_t v = 0; v < m.vertexCount(); ++v) canon[v] = ids.emplace(std::make_tuple(m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]), static_cast<std::uint32_t>(ids.size())).first->second;
  const std::size_t tc = m.triangleCount();
  std::vector<std::size_t> parent(tc);
  std::iota(parent.begin(), parent.end(), 0);
  const std::function<std::size_t(std::size_t)> find = [&](std::size_t x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> edge;
  for (std::size_t t = 0; t < tc; ++t)
    for (int k = 0; k < 3; ++k) {
      std::uint32_t a = canon[m.indices[3 * t + static_cast<std::size_t>(k)]], b = canon[m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
      if (a > b) std::swap(a, b);
      const auto it = edge.emplace(std::make_pair(a, b), t);
      if (!it.second) parent[find(t)] = find(it.first->second);
    }
  BodySplit s;
  s.bodyOfTriangle.resize(tc);
  std::map<std::size_t, std::size_t> numbered;
  std::vector<Bounds3> box;
  for (std::size_t t = 0; t < tc; ++t) {
    const std::size_t root = find(t);
    auto it = numbered.emplace(root, numbered.size());
    if (it.second) { s.volume.push_back(0); box.push_back({{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}}); }
    const std::size_t b = it.first->second;
    s.bodyOfTriangle[t] = b;
    V3 p[3];
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = m.indices[3 * t + static_cast<std::size_t>(k)];
      p[k] = {m.positions[3 * vi], m.positions[3 * vi + 1], m.positions[3 * vi + 2]};
      for (int a = 0; a < 3; ++a) { box[b].min[a] = std::min(box[b].min[a], p[k][static_cast<std::size_t>(a)]); box[b].max[a] = std::max(box[b].max[a], p[k][static_cast<std::size_t>(a)]); }
    }
    s.volume[b] += dot(p[0], cross(p[1], p[2])) / 6.0;
  }
  s.bounds = box;
  for (const Bounds3& b : box) s.diagonal.push_back(std::sqrt((b.max.x - b.min.x) * (b.max.x - b.min.x) + (b.max.y - b.min.y) * (b.max.y - b.min.y) + (b.max.z - b.min.z) * (b.max.z - b.min.z)));
  return s;
}

/// Diagnostic: where the edges used by more than two triangles are (welded by exact position): a few midpoints and the bounds of all of them.
std::string pinchEdges(const MeshPayload& m) {
  std::map<std::tuple<float, float, float>, std::uint32_t> ids;
  std::vector<std::uint32_t> canon(m.vertexCount());
  for (std::size_t v = 0; v < m.vertexCount(); ++v) canon[v] = ids.emplace(std::make_tuple(m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]), static_cast<std::uint32_t>(ids.size())).first->second;
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<int, std::array<std::size_t, 2>>> uses;
  for (std::size_t t = 0; t < m.triangleCount(); ++t)
    for (int k = 0; k < 3; ++k) {
      const std::size_t i0 = m.indices[3 * t + static_cast<std::size_t>(k)], i1 = m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)];
      std::uint32_t a = canon[i0], b = canon[i1];
      if (a > b) std::swap(a, b);
      auto& u = uses[{a, b}];
      u.first++;
      u.second = {i0, i1};
    }
  Bounds3 box = {{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}};
  std::string s;
  int shown = 0, count = 0;
  for (const auto& kv : uses) {
    if (kv.second.first <= 2) continue;
    ++count;
    const std::size_t i0 = kv.second.second[0], i1 = kv.second.second[1];
    V3 mid;
    for (std::size_t a = 0; a < 3; ++a) {
      mid[a] = 0.5 * (m.positions[3 * i0 + a] + m.positions[3 * i1 + a]);
      box.min[static_cast<int>(a)] = std::min(box.min[static_cast<int>(a)], mid[a]);
      box.max[static_cast<int>(a)] = std::max(box.max[static_cast<int>(a)], mid[a]);
    }
    if (shown < 4 && count % 97 == 1) { s += " (" + fmt(mid[0]) + ", " + fmt(mid[1]) + ", " + fmt(mid[2]) + ")x" + std::to_string(kv.second.first); ++shown; }
  }
  return std::to_string(count) + " pinched edge(s) in x " + fmt(box.min.x) + ".." + fmt(box.max.x) + ", y " + fmt(box.min.y) + ".." + fmt(box.max.y) + ", z " + fmt(box.min.z) + ".." + fmt(box.max.z) + "; e.g." + s;
}

/// Diagnostic: the bodies of a mesh with their volumes, largest first.
MeshPayload withoutSlivers(const MeshPayload& m, double minVolumeMm3, int& dropped, double& droppedVolumeMm3) {
  const BodySplit s = splitBodies(m);
  MeshPayload out;
  out.positions = m.positions;
  std::vector<bool> keep(s.volume.size());
  for (std::size_t b = 0; b < s.volume.size(); ++b) {
    keep[b] = std::fabs(s.volume[b]) >= minVolumeMm3;
    if (!keep[b]) { ++dropped; droppedVolumeMm3 += std::fabs(s.volume[b]); }
  }
  for (std::size_t t = 0; t < m.triangleCount(); ++t)
    if (keep[s.bodyOfTriangle[t]]) out.indices.insert(out.indices.end(), {m.indices[3 * t], m.indices[3 * t + 1], m.indices[3 * t + 2]});
  std::vector<std::uint32_t> remap(m.vertexCount(), 0xFFFFFFFFu);  // only the vertices that are still used
  MeshPayload packed;
  for (std::uint32_t& i : out.indices) {
    if (remap[i] == 0xFFFFFFFFu) {
      remap[i] = static_cast<std::uint32_t>(packed.vertexCount());
      packed.positions.insert(packed.positions.end(), {m.positions[3 * i], m.positions[3 * i + 1], m.positions[3 * i + 2]});
    }
    i = remap[i];
  }
  packed.indices = std::move(out.indices);
  return packed;
}

std::string bodyVolumes(const MeshPayload& m) {
  const BodySplit s = splitBodies(m);
  std::vector<std::size_t> order(s.volume.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return std::fabs(s.volume[a]) > std::fabs(s.volume[b]); });
  std::string out = std::to_string(order.size()) + " edge-connected body(ies), largest first (volume mm^3, bounding box):";
  for (std::size_t k = 0; k < order.size() && k < 8; ++k) {
    const Bounds3& b = s.bounds[order[k]];
    out += " " + fmt(s.volume[order[k]]) + " [x " + fmt(b.min.x) + ".." + fmt(b.max.x) + ", y " + fmt(b.min.y) + ".." + fmt(b.max.y) + ", z " + fmt(b.min.z) + ".." + fmt(b.max.z) + "]";
  }
  return out;
}

}  // namespace

bool isContactFilm(const MeshPayload& overlap, double volumeMm3, double maxThicknessMm) {
  const double area = meshArea(overlap);
  if (!(area > 0)) return true;  // no surface, no body
  if (!(2 * volumeMm3 / area <= maxThicknessMm)) return false;
  // ... and every body of the overlap on its own: a lump elsewhere must not be averaged away by a large film.
  const BodySplit bodies = splitBodies(overlap);
  std::vector<double> bodyArea(bodies.volume.size(), 0.0);
  for (std::size_t t = 0; t < overlap.triangleCount(); ++t) {
    V3 p[3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t vi = overlap.indices[3 * t + k];
      p[k] = {overlap.positions[3 * vi], overlap.positions[3 * vi + 1], overlap.positions[3 * vi + 2]};
    }
    bodyArea[bodies.bodyOfTriangle[t]] += 0.5 * norm(cross(sub(p[1], p[0]), sub(p[2], p[0])));
  }
  const double local = std::max(maxThicknessMm, kContactLumpFloorMm);
  for (std::size_t b = 0; b < bodyArea.size(); ++b)
    if (bodyArea[b] > 0 && 2 * std::fabs(bodies.volume[b]) / bodyArea[b] > local) return false;
  return true;
}

namespace {
MasterSeedSnapshot withMesh(const MasterSeedSnapshot& seed, const MeshPayload& out) {
  MasterSeedSnapshot repaired = seed;
  repaired.sourceMesh.positions.assign(out.positions.begin(), out.positions.end());
  repaired.sourceMesh.indices = out.indices;
  return repaired;
}

MeshPayload payloadOf(const MasterSeedSnapshot& seed) {
  MeshPayload payload;
  payload.positions.assign(seed.sourceMesh.positions.begin(), seed.sourceMesh.positions.end());
  payload.indices = seed.sourceMesh.indices;
  return payload;
}

// A model built from several closed bodies that overlap each other fails the self-intersection preflight even though it is a good solid once the bodies
// are merged. Merge them with a Boolean union; nullopt when the mesh is one connected body (a union cannot change that) or the kernel fails.
std::optional<MasterSeedSnapshot> mergeOverlappingBodies(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed) {
  try {
    const std::size_t vertexCount = seed.sourceMesh.positions.size() / 3;
    const SolidPtr solid = engine.solidFromMesh(payloadOf(seed), weldToleranceMmFor(boundsOfPositions(seed.sourceMesh.positions, vertexCount)), "master-merge-overlapping-bodies");
    if (!solid || !solid->isValid() || solid->isEmpty()) return std::nullopt;
    const std::vector<SolidPtr> bodies = engine.decompose(solid);
    if (bodies.size() < 2) return std::nullopt;
    const SolidPtr merged = engine.unionOf(bodies);
    if (!merged || !merged->isValid() || merged->isEmpty()) return std::nullopt;
    const MeshPayload out = engine.meshFromSolid(merged, {}, "master-merge-overlapping-bodies");
    if (out.empty()) return std::nullopt;
    return withMesh(seed, out);
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

// A surface that crosses itself inside one connected body (a boat hull with a deck or fittings pushed through it) cannot be merged by a union. Rebuild its
// outer skin instead: sample the inside/outside field of the surface (a ray vote, which does not care that triangles cross) on a fine lattice and extract
// the boundary as one clean, non-self-intersecting solid. Features thinner than about 1/200 of the model's longest side are rounded off.
std::optional<MasterSeedSnapshot> remeshSkin(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks, double divisor) {
  try {
    const MeshPayload payload = payloadOf(seed);
    Bounds3 b;
    const std::size_t vertexCount = seed.sourceMesh.positions.size() / 3;
    b = boundsOfPositions(seed.sourceMesh.positions, vertexCount);
    const double longest = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z});
    if (!(longest > 0) || !std::isfinite(longest)) return std::nullopt;
    // Resolution follows the longest side, but a squat or cubic model would then need a lattice of tens of millions of samples: cap it near 1.5 million.
    const double edge = std::max({longest / divisor, std::cbrt(std::max(1e-12, (b.max.x - b.min.x) * (b.max.y - b.min.y) * (b.max.z - b.min.z)) / 1.5e6), 0.3});  // never finer than 0.3 mm: a small piece would otherwise get a mesh of hundreds of thousands of triangles
    const SignedDistanceField field(payload, 1e-7);
    const double band = 4 * edge, level = -0.6 * edge, margin = 0.08 * edge;
    Bounds3 grid = b;
    grid.min = {b.min.x - 2 * edge, b.min.y - 2 * edge, b.min.z - 2 * edge};
    grid.max = {b.max.x + 2 * edge, b.max.y + 2 * edge, b.max.z + 2 * edge};
    const double samples = std::ceil((grid.max.x - grid.min.x) / edge + 1) * std::ceil((grid.max.y - grid.min.y) / edge + 1) * std::ceil((grid.max.z - grid.min.z) / edge + 1);
    throwIfCancelled(hooks, static_cast<std::uint64_t>(samples * 2 * sizeof(double)));  // the lattice holds about two values per cell
    std::atomic<std::size_t> evaluations{0};
    const auto sdf = [&](const Point3& p) {
      if (((evaluations.fetch_add(1, std::memory_order_relaxed) + 1) & 0x3FF) == 0) throwIfCancelled(hooks);
      // Keep every sample at least `margin` from the level, so the surface never crosses a lattice edge within a hair of its end: the sliver triangles that
      // would give coincide once the mesh is stored as float32 and pinch the surface.
      const double d = field.signedDistanceBanded(p, band) - level;
      return level + (std::fabs(d) < margin ? (d >= 0 ? margin : -margin) : d);
    };
    const SolidPtr raw = engine.levelSet(sdf, grid, edge, level, edge * 0.05);
    if (!raw || !raw->isValid() || raw->isEmpty()) return std::nullopt;
    SolidPtr skin = raw;
    if (!skin || !skin->isValid() || skin->isEmpty()) return std::nullopt;
    MeshPayload out = engine.meshFromSolid(skin, {}, "master-remesh-source");
    if (out.empty()) return std::nullopt;
    // Where two sheets of the thin rebuilt surface come within the preflight's weld distance, the welded mesh has an edge used by four triangles. Fuse each
    // such place with a small ball of material and look again (twice at most).
    for (int round = 0; round < 2; ++round) {
      const MasterSeedSnapshot probe = withMesh(seed, out);
      const std::size_t vc = probe.sourceMesh.positions.size() / 3;
      const std::vector<std::int32_t> weld = weldedVertexIds(probe.sourceMesh.positions, vc, weldToleranceMmFor(boundsOfPositions(probe.sourceMesh.positions, vc)));
      std::map<std::pair<std::int32_t, std::int32_t>, int> uses;
      std::map<std::pair<std::int32_t, std::int32_t>, std::array<std::uint32_t, 2>> ends;
      for (std::size_t t = 0; t < probe.sourceMesh.indices.size() / 3; ++t)
        for (std::size_t k = 0; k < 3; ++k) {
          const std::uint32_t i0 = probe.sourceMesh.indices[3 * t + k], i1 = probe.sourceMesh.indices[3 * t + (k + 1) % 3];
          std::int32_t a = weld[i0], c = weld[i1];
          if (a == c) continue;
          if (a > c) std::swap(a, c);
          ++uses[{a, c}];
          ends[{a, c}] = {i0, i1};
        }
      std::vector<SolidPtr> parts{skin};
      for (const auto& [key, count] : uses) {
        if (count <= 2 || parts.size() > 301) continue;
        const auto& e = ends[key];
        const Point3 mid{0.5 * (out.positions[3 * e[0]] + out.positions[3 * e[1]]), 0.5 * (out.positions[3 * e[0] + 1] + out.positions[3 * e[1] + 1]), 0.5 * (out.positions[3 * e[0] + 2] + out.positions[3 * e[1] + 2])};
        parts.push_back(engine.sphere(0.5 * edge, 10, mid));
      }
      if (parts.size() == 1 || parts.size() > 301) break;  // none to fuse, or so many that the surface is too thin for this resolution (fusing them all would cost more than it fixes)
      const SolidPtr fused = engine.unionOf(parts);
      if (!fused || !fused->isValid() || fused->isEmpty()) break;
      const MeshPayload next = engine.meshFromSolid(fused, {}, "master-remesh-source");
      if (next.empty()) break;
      skin = fused;
      out = next;
    }
    return withMesh(seed, out);
  } catch (const CodedError& error) {
    if (isJobStop(error)) throw;
    return std::nullopt;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}
}  // namespace


MasterContainment inspectMasterContainment(IMeshGeometryEngine& engine, const SolidPtr& master) {
  MasterContainment held;
  const Bounds3 tool = master->bounds();
  const SolidPtr empty = engine.subtract(engine.box(tool), master);
  const SolidPtr* largest = nullptr;
  const std::vector<SolidPtr> bodies = engine.decompose(empty);
  for (const SolidPtr& body : bodies) {
    if (body->volume() < 1e-3) continue;  // a speck of the kernel's rounding, not a space
    ++held.fillBodies;
    if (!largest || body->volume() > (*largest)->volume()) largest = &body;
  }
  if (!largest) return held;
  const Bounds3 fill = (*largest)->bounds();
  held.openAtTop = fill.max.z >= tool.max.z - 1e-3;
  held.wallMm = std::min({fill.min.x - tool.min.x, tool.max.x - fill.max.x, fill.min.y - tool.min.y, tool.max.y - fill.max.y});
  held.floorMm = fill.min.z - tool.min.z;
  return held;
}

ThinFeatures findThinFeatures(const MeshPayload& part, double limitMm) {
  ThinFeatures out;
  const std::size_t count = part.triangleCount();
  std::vector<AlignedBox> boxes(count);
  std::vector<V3> normals(count);
  const auto corner = [&](std::size_t t, std::size_t k) {
    const std::size_t v = part.indices[3 * t + k];
    return V3{part.positions[3 * v], part.positions[3 * v + 1], part.positions[3 * v + 2]};
  };
  for (std::size_t t = 0; t < count; ++t) {
    const V3 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
    for (std::size_t d = 0; d < 3; ++d) {
      boxes[t].lo[d] = std::min({a[d], b[d], c[d]});
      boxes[t].hi[d] = std::max({a[d], b[d], c[d]});
    }
    const V3 n = cross(sub(b, a), sub(c, a));
    normals[t] = norm(n) > 0 ? unit(n) : V3{0, 0, 0};
  }
  const BoxTree tree(boxes);
  const std::size_t stride = std::max<std::size_t>(1, count / 20000);
  for (std::size_t t = 0; t < count; t += stride) {
    if (norm(normals[t]) == 0) continue;
    V3 from{0, 0, 0};
    for (std::size_t k = 0; k < 3; ++k)
      for (std::size_t d = 0; d < 3; ++d) from[d] += corner(t, k)[d] / 3;
    for (const double sense : {-1.0, 1.0}) {
      const V3 dir = scaled(normals[t], sense);
      AlignedBox reach;
      for (std::size_t d = 0; d < 3; ++d) {
        reach.lo[d] = std::min(from[d], from[d] + limitMm * dir[d]);
        reach.hi[d] = std::max(from[d], from[d] + limitMm * dir[d]);
      }
      double nearest = limitMm;
      tree.query(reach, [&](std::uint32_t other) {
        if (other == t || dot(normals[other], normals[t]) > -0.7) return true;  // only a surface that faces back
        const V3 a = corner(other, 0), e1 = sub(corner(other, 1), a), e2 = sub(corner(other, 2), a), p = cross(dir, e2);
        const double det = dot(e1, p);
        if (det == 0) return true;
        const V3 s = sub(from, a);
        const double u = dot(s, p) / det;
        const V3 q = cross(s, e1);
        const double v = dot(dir, q) / det, along = dot(e2, q) / det;
        if (u >= 0 && v >= 0 && u + v <= 1 && along > 1e-3 && along < nearest) nearest = along;
        return true;
      });
      if (nearest >= limitMm) continue;
      int& found = sense < 0 ? out.walls : out.gaps;
      double& least = sense < 0 ? out.thinnestWallMm : out.narrowestGapMm;
      least = found == 0 ? nearest : std::min(least, nearest);
      ++found;
    }
  }
  return out;
}

double sampledSurfaceDeviationMm(const MeshPayload& a, const MeshPayload& b, std::size_t samples) {
  const SignedDistanceField fa(a, 1e-7), fb(b, 1e-7);
  double worst = 0;
  const auto sample = [&](const MeshPayload& from, const SignedDistanceField& to) {
    const std::size_t stride = std::max<std::size_t>(1, from.vertexCount() / samples);
    for (std::size_t i = 0; i < from.vertexCount(); i += stride)
      worst = std::max(worst, to.distanceToSurface({from.positions[3 * i], from.positions[3 * i + 1], from.positions[3 * i + 2]}));
    for (std::size_t t = 0; t < from.triangleCount(); t += std::max<std::size_t>(1, from.triangleCount() / samples)) {  // and the middle of a face
      double c[3] = {0, 0, 0};
      for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t d = 0; d < 3; ++d) c[d] += from.positions[3 * from.indices[3 * t + k] + d] / 3;
      worst = std::max(worst, to.distanceToSurface({c[0], c[1], c[2]}));
    }
  };
  sample(a, fb);
  sample(b, fa);
  return worst;
}

// --- flat seam search: where along each feasible axis ---------------------------------------------------------------------------------------------------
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
      coarse.push_back(std::clamp(dot(centroid, cand.u), lo, hi));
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

static MasterMoldOutcome planWithinBudget(IMeshGeometryEngine& engine, const MasterSeedSnapshot& inputSeed, const MasterProcessProfile& profile, const MasterMoldEngineHooks& hooks) {
  const auto started = std::chrono::steady_clock::now();
  const auto elapsed = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); };
  // CRAFT_MASTER_TRACE: stage by stage with the elapsed time, to see where a plan spends its time. "1" writes to stderr, anything else is a file to append to
  // (the application plans in a worker process whose stderr is not the caller's).
  const char* traceEnv = std::getenv("CRAFT_MASTER_TRACE");
  FILE* traceOut = !traceEnv ? nullptr : std::string(traceEnv) == "1" ? stderr : std::fopen(traceEnv, "a");
  const bool traceStages = traceOut != nullptr;
  struct TraceClose {
    FILE* f;
    ~TraceClose() {
      if (f && f != stderr) std::fclose(f);
    }
  } traceClose{traceOut};
  const auto emit = [&](const char* stage, const std::string& detail) {
    if (traceStages) {
      std::fprintf(traceOut, "[%8.0f ms] %s %s\n", elapsed(), stage, detail.c_str());
      std::fflush(traceOut);
    }
    if (!hooks.onStage) return;
    int index = 0;
    for (std::size_t i = 0; i < kMasterProgressStages.size(); ++i)
      if (std::string(kMasterProgressStages[i]) == stage) index = static_cast<int>(i);
    hooks.onStage({stage, index, 7, detail, elapsed()});
  };

  throwIfCancelled(hooks);
  emit("analyzing_geometry", "checking the source mesh");
  std::string repairNote, repairRefusal;  // what was repaired (carried into the plan as a warning) and why a repair was refused
  std::vector<std::string> searchLog;  // what the search explored, kept on the plan or on the failure
  struct LogDump {  // with CRAFT_MASTER_TRACE the whole search log is written to the trace however the plan ends
    const std::vector<std::string>& lines;
    FILE* out;
    ~LogDump() {
      if (!out) return;
      for (const std::string& l : lines) std::fprintf(out, "  log: %s\n", l.c_str());
      std::fflush(out);
    }
  } logDump{searchLog, traceOut};
  const auto noted = [&](MasterMoldOutcome o) {
    if (o.plan) o.plan->searchLog = searchLog;
    if (o.plan) {
      const ThinFeatures thin = findThinFeatures(payloadOf(inputSeed), kThinFeatureLimitMm);
      if (thin.walls > 0)
        o.plan->warnings.push_back("The product has walls thinner than " + fmt(kThinFeatureLimitMm) + " mm (as thin as " + fmt(thin.thinnestWallMm) + " mm where sampled): the matching features of the printed masters will be fragile.");
      if (thin.gaps > 0)
        o.plan->warnings.push_back("The product has gaps narrower than " + fmt(kThinFeatureLimitMm) + " mm (as narrow as " + fmt(thin.narrowestGapMm) + " mm where sampled): the mold material will have thin fins there that can break.");
    }
    if (!repairNote.empty() && o.plan) o.plan->warnings.insert(o.plan->warnings.begin(), repairNote);
    return o;
  };
  MasterSeedSnapshot seed = inputSeed;
  MeshPreflightResult preflight = runMeshPreflight(seed.sourceMesh.positions, seed.sourceMesh.indices);
  // Defects whose repair changes no point of the shape (a face listed twice, a few faces turned inward) are repaired on this private copy first.
  if (std::any_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.code == "duplicate_face" || i.code == "inconsistent_winding"; })) {
    if (const auto fix = repairUnambiguousDefects(seed.sourceMesh.positions, seed.sourceMesh.indices)) {
      MasterSeedSnapshot repaired = seed;
      repaired.sourceMesh.indices = fix->indices;
      const MeshPreflightResult again = runMeshPreflight(repaired.sourceMesh.positions, repaired.sourceMesh.indices);
      const bool clean = std::none_of(again.issues.begin(), again.issues.end(), [](const MeshPreflightIssue& i) {
        return i.code == "duplicate_face" || i.code == "inconsistent_winding" || (i.severity == "error" && i.code != "self_intersection");
      });
      if (clean) {
        repairNote = "The source mesh was repaired without moving any point: " + std::to_string(fix->duplicatesRemoved) + " duplicate face(s) removed, " + std::to_string(fix->facesReversed) +
                     " face(s) turned inward (" + fmt(fix->reversedAreaMm2) + " mm^2) reversed.";
        seed = std::move(repaired);
        preflight = again;
      }
    }
  }
  if (preflight.status == "invalid-for-master-mold") {
    // Overlapping bodies (and the non-manifold edges where they touch) are the only errors that can be repaired here; every other error (open surface, flipped faces, ...) stays a failure.
    const bool onlySelfIntersection = std::all_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.severity != "error" || i.code == "self_intersection" || i.code == "non_manifold_edge"; });
    if (onlySelfIntersection) {
      for (int attempt = 0; attempt < 4 && preflight.status == "invalid-for-master-mold"; ++attempt) {
        throwIfCancelled(hooks);
        emit("analyzing_geometry", attempt == 0 ? "merging overlapping bodies of the source mesh" : "rebuilding the self-intersecting surface of the source mesh");
        std::optional<MasterSeedSnapshot> repaired = attempt == 0 ? mergeOverlappingBodies(engine, seed) : remeshSkin(engine, seed, hooks, attempt == 1 ? 320.0 : attempt == 2 ? 240.0 : 420.0);
        if (!repaired) continue;
        const MeshPreflightResult again = runMeshPreflight(repaired->sourceMesh.positions, repaired->sourceMesh.indices);
        if (again.status == "invalid-for-master-mold") continue;
        if (attempt == 0) {
          repairNote += (repairNote.empty() ? "" : " ") + std::string("The source mesh was several closed bodies overlapping; they were merged by a Boolean union (exact, nothing was rebuilt).");
        } else {
          // A rebuilt surface is accepted only if it stays within a fidelity budget of the original in BOTH directions: 0.5 % of the longest side, never less than
          // 0.2 mm. Otherwise the repair would be changing the model, and the source is refused instead, with the reason. The deviation is SAMPLED (not a bound).
          // Original points far from the rebuilt skin are not all buried overlap: on the measured boat three quarters lay on its true outer surface (gaps
          // narrower than the lattice filled in), so they count.
          const Bounds3 sb = boundsOfPositions(seed.sourceMesh.positions, seed.sourceMesh.positions.size() / 3);
          const double budget = std::max(0.2, 0.005 * std::max({sb.max.x - sb.min.x, sb.max.y - sb.min.y, sb.max.z - sb.min.z}));
          const double deviation = sampledSurfaceDeviationMm(payloadOf(seed), payloadOf(*repaired));
          searchLog.push_back("surface rebuild " + std::to_string(attempt) + " on a lattice of " + fmt(attempt == 1 ? 320.0 : attempt == 2 ? 240.0 : 420.0) + " cells along the longest side deviates " + fmt(deviation) + " mm (budget " + fmt(budget) + " mm), after " + fmt(elapsed() / 1000) + " s");
          if (deviation > budget) {
            repairRefusal = "the surface of the source crosses itself and a rebuilt surface deviates from it by " + fmt(deviation) + " mm (budget " + fmt(budget) + " mm), so it was not used";
            // More than twice the budget is the model's own crossing, not the lattice pitch: on the one body measured (MBK-161) lattices of 240, 320 and 420 cells gave
            // 2.08, 1.83 and 1.70 mm against a 0.85 mm budget, a pitch that would reach the budget costs many times the 25 to 45 s an attempt takes, and the other
            // lattices were only ever tried one after another to the same refusal. Stop here.
            if (deviation > 2 * budget) {
              repairRefusal += "; at more than twice the budget it is the surface's own crossing, so no other lattice was tried";
              break;
            }
            continue;
          }
          repairNote = "The source mesh crossed itself and its surface was rebuilt on a lattice; the rebuilt surface is within " + fmt(deviation) + " mm of the original in both directions (sampled, budget " + fmt(budget) + " mm). Details thinner than the lattice were rounded.";
        }
        seed = std::move(*repaired);
        preflight = again;
      }
    }
  }
  if (preflight.status == "invalid-for-master-mold") {
    std::string message;
    for (const auto& issue : preflight.issues) message += (message.empty() ? "" : " ") + issue.message;
    if (!repairRefusal.empty()) message += " (" + repairRefusal + ")";
    // Why it is not usable, in a fixed vocabulary: "unrepairable" (open boundary, flipped faces, non-manifold edges that are not crossings, no volume),
    // "repair_refused" (the surface crosses itself and the rebuild was tried but deviates beyond the fidelity budget), "ambiguous" (the surface crosses itself and
    // no rebuild could be made: which solid was meant is not clear), with the box around the crossing triangles.
    // An unfinished check with nothing wrong found is a limit of this application, not a defect of the model.
    if (std::all_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.severity != "error" || i.code == "self_intersection_check_limited"; }))
      return makeMasterFailure(failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None, "the source mesh could not be checked: " + message, {}, "preflight_incomplete"), elapsed());
    bool onlyCrossing = true;
    std::optional<Bounds3> region;
    for (const MeshPreflightIssue& issue : preflight.issues) {
      if (issue.severity != "error") continue;
      if (issue.code == "self_intersection") region = issue.region;
      else if (issue.code != "non_manifold_edge") onlyCrossing = false;
    }
    MasterFailure failure = failureOf(MasterOutcomeCode::InvalidInput, MasterReleaseStage::None, "the source mesh is not usable as a manufacturing solid: " + message, {},
                                      !onlyCrossing ? "unrepairable" : !repairRefusal.empty() ? "repair_refused" : "ambiguous");
    failure.region = region;
    return makeMasterFailure(std::move(failure), elapsed());
  }

  const GeometryTolerancePolicy policy = buildGeometryTolerancePolicy(seed.sourceBounds, 0);
  const TriSet tris = buildTriSet(seed.sourceMesh.positions, seed.sourceMesh.indices);
  const double planeTol = inputResolution(tris);

  throwIfCancelled(hooks);
  emit("searching_release_axes", "judging every candidate release axis on every triangle");
  std::vector<AxisCandidate> candidates;
  {
    const std::vector<V3> axes = candidateAxes(tris, seed.sourceMesh.positions);
    int order = 0;
    for (const V3& u : axes) {
      throwIfCancelled(hooks);
      candidates.push_back({u, evaluateFromScan(scanAxis(tris, u, profile.slidingSine), u, planeTol), order++});
    }
  }
  const auto rank = [](const AxisCandidate& a, const AxisCandidate& b) {
    const double ea = std::max(1e-12, a.e.maxProjectionMm - a.e.minProjectionMm), eb = std::max(1e-12, b.e.maxProjectionMm - b.e.minProjectionMm);
    const double na = std::round(a.e.widthMm / ea * 1e6) / 1e6, nb = std::round(b.e.widthMm / eb * 1e6) / 1e6;
    if (na != nb) return na > nb;
    return a.order < b.order;
  };
  std::stable_sort(candidates.begin(), candidates.end(), rank);
  const std::size_t axesEvaluated = candidates.size();
  for (std::size_t i = 0; i < std::min<std::size_t>(4, candidates.size()); ++i) {
    throwIfCancelled(hooks);
    candidates[i] = refineAxis(tris, candidates[i], profile.slidingSine, planeTol);
  }
  std::stable_sort(candidates.begin(), candidates.end(), rank);

  std::vector<AxisCandidate> feasible;
  for (const AxisCandidate& c : candidates)
    if (c.e.feasible) feasible.push_back(c);
  std::vector<std::string> flatDiagnostics;
  for (std::size_t i = 0; i < std::min<std::size_t>(3, candidates.size()); ++i) {
    const AxisCandidate& c = candidates[i];
    if (!c.e.feasible)
      flatDiagnostics.push_back("axis " + axisText(c.u) + ": a face opposing half A's pull reaches " + fmt(c.e.lowerMm) + " mm while a face opposing half B's pull starts at " + fmt(c.e.upperMm) +
                                " mm (gap " + fmt(c.e.widthMm) + " mm); no flat seam separates them.");
  }

  // Centroid projection is one of the offsets tried (the one that balances the halves by mass); the rest are spread across the feasible interval.
  V3 centroid{0, 0, 0};
  {
    const std::size_t vc = seed.sourceMesh.positions.size() / 3;
    for (std::size_t i = 0; i < vc; ++i)
      for (int a = 0; a < 3; ++a) centroid[static_cast<std::size_t>(a)] += seed.sourceMesh.positions[3 * i + static_cast<std::size_t>(a)] / static_cast<double>(vc);
  }

  throwIfCancelled(hooks);
  emit("choosing_seam", "scoring seam offsets along each feasible axis");
  const std::vector<SeamAxis> seamAxes = rankFlatSeams(tris, feasible, centroid, 12, hooks);
  searchLog.push_back("orientations: " + std::to_string(axesEvaluated) + " candidate release axes judged on every triangle (world axes, principal axes, dominant face normals, a hemisphere sample, local refinement of the best four); " + std::to_string(feasible.size()) +
                      " have a feasible flat seam interval, " + std::to_string(seamAxes.size()) + " kept for offset search.");
  for (const SeamAxis& a : seamAxes) {
    std::string line = "axis " + axisText(a.axis) + ": seam interval " + fmt(a.lo) + ".." + fmt(a.hi) + " mm of " + fmt(a.mn) + ".." + fmt(a.mx) + "; offsets (score = 0.45 clearance + 0.35 seam + 0.20 balance):";
    for (std::size_t k = 0; k < a.offsets.size() && k < 4; ++k)
      line += " " + fmt(a.offsets[k].offset) + " (" + fmt(a.offsets[k].score) + ": clearance " + fmt(a.offsets[k].clearance) + ", parting line " + fmt(a.offsets[k].seamLength) + " mm, balance " + fmt(a.offsets[k].balance) + ")";
    searchLog.push_back(std::move(line));
  }
  // Build order: the best offset of the best axis first; an axis's second-best offset ranks like the axis two places further down, so a construction that
  // fails at one offset (a key with no room, an inlet with no disc, a half in two bodies) is retried elsewhere on the axis as well as on other axes.
  struct Pick { const SeamAxis* axis; std::size_t axisIndex, rank; };
  std::vector<Pick> order;
  for (std::size_t ai = 0; ai < seamAxes.size(); ++ai)
    for (std::size_t r = 0; r < seamAxes[ai].offsets.size() && r < 3; ++r) order.push_back({&seamAxes[ai], ai, r});
  std::stable_sort(order.begin(), order.end(), [](const Pick& x, const Pick& y) {
    const std::size_t kx = x.axisIndex + 2 * x.rank, ky = y.axisIndex + 2 * y.rank;
    return kx != ky ? kx < ky : x.axisIndex < y.axisIndex;
  });

  emit("choosing_seam", "choosing the seam");
  std::optional<MasterFailure> lastFailure;
  int constructed = 0;
  for (const Pick& pick : order) {
    if (constructed >= profile.maxConstructedCandidates) break;
    ++constructed;
    const SeamAxis& cand = *pick.axis;
    V3 axis = cand.axis;
    double lo = cand.lo, hi = cand.hi, mn = cand.mn, mx = cand.mx;
    double seam = cand.offsets[pick.rank].offset;
    if (mx - seam < seam - mn) {  // put the taller half on the inlet side
      axis = scaled(axis, -1);
      seam = -seam;
      const double nlo = -hi, nhi = -lo, nmn = -mx, nmx = -mn;
      lo = nlo; hi = nhi; mn = nmn; mx = nmx;
    }
    BuildResult built = buildCandidate(engine, seed, profile, {axis, seam, std::max(0.0, hi - lo)}, policy.booleanToleranceMm, planeTol, hooks, emit);
    searchLog.push_back("built candidate " + std::to_string(constructed) + ": axis " + axisText(axis) + ", offset " + fmt(seam) + " mm, score " + fmt(cand.offsets[pick.rank].score) + " -> " +
                        (built.plan ? std::string("success") : built.failure ? std::string(masterOutcomeCodeName(built.failure->code)) + (built.failure->subcode.empty() ? "" : "/" + built.failure->subcode) + ": " + built.failure->message.substr(0, 110) : std::string("no result")));
    if (built.plan) {
      emit("finalizing", "publishing both masters");
      return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
    }
    if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());  // its thread still runs: build nothing beside it
    // A witnessed block is more informative than "no plan", an unverified interval more than a kernel error.
    const auto weight = [](const MasterFailure& f) {
      switch (f.code) {
        case MasterOutcomeCode::BlockedRelease: return 3;
        case MasterOutcomeCode::UnresolvedVerification: return 2;
        case MasterOutcomeCode::NoFeasiblePlan: return 1;
        default: return 0;
      }
    };
    if (built.failure && (!lastFailure || weight(*built.failure) >= weight(*lastFailure))) lastFailure = built.failure;
  }

  // No flat seam worked. A curved seam z = h(x, y) lets both halves still slide along +-u whenever no column of the product holds mold that is trapped
  // between two of its intervals; try the axes that came closest.
  std::vector<std::string> curvedDiagnostics;
  int curvedConstructed = 0;
  int curvedAxes = 0;
  int curvedRefinements = 0;
  constexpr int kMaxCurvedRefinements = 4, kCurvedRefineEvaluations = 80;
  // The axes to try: first those where a coarse voxel census says the least mold is trapped between the product and itself (best evidence a seam exists),
  // then the ones whose flat seam came closest.
  CoverageAnalysis coverage;
  std::vector<V3> axesToTry;
  std::vector<double> exactFractionOf;  // parallel to axesToTry: the exact trapped-mold fraction of the axis when it was measured (1e9 when not)
  {
    emit("choosing_seam", "counting the mold each release axis would trap");
    double margin = 0;
    {
      const PullTriangles all = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis({0, 0, 1}));
      margin = workingWallFor(profile, all.bounds);
    }
    coverage = analyzeTwoDirectionCoverage(seed.sourceMesh.positions, seed.sourceMesh.indices, margin, profile.coverageResolution, profile.coverageDirections, hooks);
    const auto add = [&](const V3& u, double exact = 1e9) {
      for (const V3& a : axesToTry) if (std::fabs(dot(a, u)) > 0.99966) return;
      axesToTry.push_back(u);
      exactFractionOf.push_back(exact);
    };
    for (const DirectionPairCoverage& p : coverage.opposing) {
      if (static_cast<int>(axesToTry.size()) >= profile.maxCurvedAxes) break;
      add(unit({p.first.x, p.first.y, p.first.z}));
    }
    for (std::size_t i = 0; i < candidates.size() && static_cast<int>(axesToTry.size()) < profile.maxCurvedAxes + 2; ++i) add(candidates[i].u);
  }
  // Pass 0 tries each census axis with the uniform seam grid. Only if none of them yields a plan does pass 1 return to the axes whose column gaps came closest,
  // refine the axis and, where columns are thinner than the grid resolves, the grid itself: that work is costly and changes nothing for a body pass 0 solves.
  // (A pass that tried the axes ranked best by the exact trapped-mold test, between these two, was tried and removed: it never produced a plan, and its time pushed
  // plans past the limit after which no refinement starts, so a thin-column holdout fixture that had succeeded failed. The exact ranking is used as evidence below.)
  std::vector<std::tuple<double, V3, double>> deferred;  // (priority, axis, exact trapped fraction)
  for (int pass = 0; pass < 2; ++pass) {
  std::vector<V3> passAxes = axesToTry;
  std::vector<double> passExact = exactFractionOf;
  if (pass == 1) {
    // Axes the exact test found free of trapped mold come first (a seam exists along them by construction: only the grid stands in the way), then by the gap.
    std::stable_sort(deferred.begin(), deferred.end(), [](const auto& a, const auto& b) { return std::get<0>(a) < std::get<0>(b); });
    passAxes.clear();
    passExact.clear();
    for (const auto& d : deferred)
      if (static_cast<int>(passAxes.size()) < kMaxCurvedRefinements) {
        passAxes.push_back(std::get<1>(d));
        passExact.push_back(std::get<2>(d));
      }
  }
  for (std::size_t ci = 0; ci < passAxes.size(); ++ci) {
    throwIfCancelled(hooks);
    if (pass == 1 && elapsed() > profile.refinementStartLimitMs) {  // refining an axis and building on it can take over a minute: do not start one that would run past the limit
      searchLog.push_back("curved seam, axis refinement stopped before " + axisText(passAxes[ci]) + ": " + fmt(elapsed() / 1000) + " s spent, no new refinement starts after " + fmt(profile.refinementStartLimitMs / 1000) + " s");
      break;
    }
    V3 axis = passAxes[ci];
    {
      const AxisScan scan = scanAxis(tris, axis, profile.slidingSine);
      const double c = dot(centroid, axis);
      if (c - scan.minProj < scan.maxProj - c) axis = scaled(axis, -1);  // the taller half on the inlet side
    }
    emit("choosing_seam", (pass == 0 ? "searching a curved seam along " : "refining the curved seam search along ") + axisText(axis));
    if (pass == 0) ++curvedAxes;
    const PullTriangles tris = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(axis));
    const double wall = workingWallFor(profile, tris.bounds);
    const double margin = wall + 2.0;  // the field covers the working-mold envelope with a millimetre to spare
    const Bounds3 domain = boundsFromCorners(tris.bounds.min.x - margin, tris.bounds.min.y - margin, 0, tris.bounds.max.x + margin, tris.bounds.max.y + margin, 0);
    HeightFieldAttempt attempt;
    for (const int cells : profile.curvedSeamResolutions) {
      attempt = solveHeightField(tris, domain, cells, profile.slidingSine, planeTol, hooks);
      if (attempt.field) break;
    }
    if (pass == 0)
      searchLog.push_back("curved seam along " + axisText(axis) + ": " + (attempt.field ? "a height-field seam exists (" + std::to_string(attempt.field->nx) + " x " + std::to_string(attempt.field->ny) + " cells)"
                                                                                       : "no seam at the uniform grids: " + std::to_string(attempt.badVertices) + " vertices, worst gap " + fmt(attempt.worstGapMm) + " mm"));
    if (pass == 0 && !attempt.field && attempt.worstGapMm > 0 && profile.curvedSeamRefinementLevels > 0) {
      deferred.emplace_back(passExact[ci] < 1e8 ? passExact[ci] : 1.0 + attempt.worstGapMm, axis, passExact[ci]);
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + attempt.why);
      continue;
    }
    if (pass == 1 && !attempt.field && attempt.worstGapMm > 0 && curvedRefinements < kMaxCurvedRefinements) {
      // The axes come from a coarse census, so the true release axis of a body whose seam must stay inside thin columns can lie a few degrees from them.
      // Pattern search around the axis for one where the worst unsatisfiable column gap shrinks (evaluated at the coarsest resolution; cheap), then give the
      // best axis the full resolution ladder. Bounded per axis and per plan.
      ++curvedRefinements;
      const auto fieldAt = [&](const V3& u, int cells) {
        const PullTriangles pt = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(u));
        const double m2 = workingWallFor(profile, pt.bounds) + 2.0;
        const Bounds3 dom = boundsFromCorners(pt.bounds.min.x - m2, pt.bounds.min.y - m2, 0, pt.bounds.max.x + m2, pt.bounds.max.y + m2, 0);
        return solveHeightField(pt, dom, cells, profile.slidingSine, planeTol, hooks);
      };
      const bool provablyFree = passExact[ci] <= profile.provablyFreeFraction;  // (only known for axes of a ranking; the axes tried here have none)  // no mold is trapped along this axis on the real surface: a seam exists, only the grid is in the way
      const double coarseCell = std::max(domain.max.x - domain.min.x, domain.max.y - domain.min.y) / profile.curvedSeamResolutions.front();  // the thin-column gap scales with this
      V3 best = axis;
      double bestGap = attempt.worstGapMm;
      double step = 4.0 * kPi / 180.0;
      int evals = 0;
      std::string trajectory = fmt(bestGap);  // the best gap after every 8 evaluations, for the log
      std::vector<double> checkpoints{bestGap};
      bool abandoned = false;
      while (!provablyFree && step > 0.2 * kPi / 180.0 && evals < kCurvedRefineEvaluations && bestGap > 0) {
        throwIfCancelled(hooks);
        const Frame f = frameForAxis(best);
        bool improved = false;
        for (int k = 0; k < 4 && evals < kCurvedRefineEvaluations; ++k) {
          const double dx = (k == 0 ? step : k == 1 ? -step : 0), dy = (k == 2 ? step : k == 3 ? -step : 0);
          const V3 cand = unit({best[0] + f.row[0][0] * std::tan(dx) + f.row[1][0] * std::tan(dy), best[1] + f.row[0][1] * std::tan(dx) + f.row[1][1] * std::tan(dy),
                                best[2] + f.row[0][2] * std::tan(dx) + f.row[1][2] * std::tan(dy)});
          ++evals;
          const HeightFieldAttempt trial = fieldAt(cand, profile.curvedSeamResolutions.front());
          const double gap = trial.field ? 0.0 : trial.worstGapMm;
          if (gap < bestGap - 1e-9) { best = cand; bestGap = gap; improved = true; }
          if (evals % 8 == 0) {
            trajectory += " " + fmt(bestGap);
            checkpoints.push_back(bestGap);
            // Hopeless: still more than `thinColumnMaxGapCells` cells from satisfiable (a thin column leaves at most about three) and no longer closing in: under 2 %
            // over the last 8 trials and under 25 % over all of them. Such a gap is an undercut; the rest of the search would only confirm it.
            if (evals >= 16 && bestGap > profile.thinColumnMaxGapCells * coarseCell && bestGap > 0.98 * checkpoints[checkpoints.size() - 2] && bestGap > 0.75 * checkpoints.front()) abandoned = true;
            // Far beyond the limit (twice it) the first 8 trials are enough: under 10 % closed.
            if (evals == 8 && bestGap > 2 * profile.thinColumnMaxGapCells * coarseCell && bestGap > 0.9 * checkpoints.front()) abandoned = true;
          }
          if (improved || abandoned) break;
        }
        if (abandoned) break;
        if (!improved) step *= 0.5;
      }
      const bool farFromThin = !provablyFree && bestGap > profile.thinColumnMaxGapCells * coarseCell;
      std::string ladder;
      HeightFieldAttempt refined;
      if (farFromThin) {  // no finer grid and no adaptive refinement
        ladder = std::string(" skipped, ") + fmt(bestGap / coarseCell) + " cells from satisfiable (more than " + fmt(profile.thinColumnMaxGapCells) + ")" + (abandoned ? ", search abandoned: no longer closing in" : "");
        refined.worstGapMm = bestGap;
      } else {
        for (const int cells : profile.curvedSeamResolutions) {
          refined = fieldAt(best, cells);
          ladder += " " + std::to_string(cells) + ":" + (refined.field ? std::string("ok") : fmt(refined.worstGapMm));
          if (refined.field) break;
        }
      }
      if (!farFromThin && !refined.field && refined.worstGapMm > 0 && profile.curvedSeamRefinementLevels > 0) {  // columns thinner than the uniform grid resolves: refine only where they are
        const PullTriangles pt = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(best));
        const double m2 = workingWallFor(profile, pt.bounds) + 2.0;
        const Bounds3 dom = boundsFromCorners(pt.bounds.min.x - m2, pt.bounds.min.y - m2, 0, pt.bounds.max.x + m2, pt.bounds.max.y + m2, 0);
        const HeightFieldAttempt adaptiveTry = solveAdaptiveHeightField(pt, dom, profile.curvedSeamResolutions.front(), profile.curvedSeamRefinementLevels, profile.slidingSine, profile.thinColumnToleranceMm, hooks, !provablyFree);
        ladder += adaptiveTry.field ? " adaptive:ok (" + std::to_string(adaptiveTry.field->leafCount) + " leaves, finest cell " + fmt(adaptiveTry.field->finestCellMm) + " mm, residual gap " + fmt(adaptiveTry.field->residualGapMm) + " mm)"
                                    : " adaptive:" + adaptiveTry.why;
        if (adaptiveTry.field) refined = adaptiveTry;
      }
      searchLog.push_back("curved seam, axis refinement from " + axisText(axis) + ": " + std::to_string(evals) + " trial axes, worst unsatisfiable column gap " + fmt(attempt.worstGapMm) +
                          " -> " + fmt(bestGap) + " mm at the coarse grid, cell " + fmt(coarseCell) + " mm (best gap every 8 trials: " + trajectory + "); along " + axisText(best) + " per grid (cells:gap mm)" + ladder);
      if (refined.field) { axis = best; attempt = std::move(refined); }
    }
    if (!attempt.field) {
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + attempt.why);
      continue;
    }
    ++curvedConstructed;
    emit("choosing_seam", "building the halves around a curved seam");
    BuildResult built = buildCandidate(engine, seed, profile, {axis, 0, 0, attempt.field}, policy.booleanToleranceMm, planeTol, hooks, emit);
    if (built.plan) {
      emit("finalizing", "publishing both masters");
      return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
    }
    if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());
    if (built.failure) {
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + built.failure->message);
      searchLog.push_back("curved seam along " + axisText(axis) + ": construction ended in " + std::string(masterOutcomeCodeName(built.failure->code)) + (built.failure->subcode.empty() ? "" : "/" + built.failure->subcode) + " (" +
                          built.failure->message.substr(0, 260) + ")");
      if (!lastFailure || (built.failure->code == MasterOutcomeCode::BlockedRelease) || (built.failure->code == MasterOutcomeCode::UnresolvedVerification && lastFailure->code != MasterOutcomeCode::BlockedRelease)) lastFailure = built.failure;
    }
  }
  }

  // The exact evidence, once nothing else worked: the mold trapped along each of many axes measured on the real surface (a few seconds; skipped late in the budget).
  // It does not change the outcome code. The voxel census below leaks diagonally through thin walls (on the duck it said 5 mm^3 where this finds 216 mm^3 at best), so
  // this figure is the one to believe about whether any axis could work at all.
  if (!lastFailure && elapsed() < profile.refinementStartLimitMs + 40000) {
    try {
      const std::vector<AxisTrap> exact = rankAxesByTrappedMold(seed.sourceMesh.positions, seed.sourceMesh.indices, sampleHemisphere(profile.exactAxisSamples), profile.exactAxisColumns, hooks);
      if (!exact.empty()) {
        const std::string text = "Measured on the real surface along " + std::to_string(exact.size()) + " sampled axes, the least mold trapped between two parts of the product is " + fmt(exact.front().trappedMm3) +
                                 " mm^3 (" + fmt(100 * exact.front().trappedFraction) + " % of its volume) along " + axisText(unit({exact.front().axis.x, exact.front().axis.y, exact.front().axis.z})) +
                                 (exact.front().trappedFraction > profile.provablyFreeFraction ? "; any trapped mold rules out a parting surface along that axis, so no single release axis works for this product whole."
                                                                                              : "; that is within measurement noise, so a seam may exist along it that the grid could not represent.");
        searchLog.push_back(text);
        curvedDiagnostics.insert(curvedDiagnostics.begin(), text);
      }
    } catch (const CodedError& error) {
      if (std::string(error.code()) == "cancelled") throw;
    }
  }
  // What the census says about the part as a whole, whatever the seam search found: it separates a witnessed obstruction from a search that was too narrow.
  if (coverage.ran) {
    char buf[1100];
    std::snprintf(buf, sizeof buf,
                  "census (%d directions, %.2f mm voxels, mold %.0f mm^3, leaning toward 'free'): the best pair of OPPOSITE directions (%.2f, %.2f, %.2f) still traps %.1f mm^3 (%.4f %% of the mold); the best "
                  "pair of ANY two directions (%.2f, %.2f, %.2f then %.2f, %.2f, %.2f) traps %.1f mm^3 in %d pocket(s)%s.",
                  coverage.directions, coverage.voxelMm, coverage.moldVolumeMm3, coverage.bestOpposing.first.x, coverage.bestOpposing.first.y, coverage.bestOpposing.first.z,
                  coverage.bestOpposing.trappedMm3, 100 * coverage.bestOpposing.trappedFraction, coverage.best.first.x, coverage.best.first.y, coverage.best.first.z, coverage.best.second.x,
                  coverage.best.second.y, coverage.best.second.z, coverage.best.trappedMm3, coverage.trappedComponents,
                  coverage.best.trappedMm3 <= 0.0001 * coverage.moldVolumeMm3
                      ? ": nothing is trapped for two halves released in those two directions, so a two-part split probably exists"
                      : ": mold is trapped for every pair of directions sampled, which is evidence that no two-part split by translation exists");
    curvedDiagnostics.insert(curvedDiagnostics.begin(), buf);  // first: it is what the panel shows
    if (coverage.best.trappedMm3 <= 0.0001 * coverage.moldVolumeMm3) curvedDiagnostics.insert(curvedDiagnostics.begin() + 1, "This planner releases both halves along one axis (opposite directions); halves that leave in two different directions, the first and then the second, are not built. The failure is therefore a limit of the search, not a witnessed obstruction of this part.");
  }

  if (!lastFailure) {  // nothing was ever constructed: no flat seam and no curved seam in the resolutions tried
    std::vector<std::string> diagnostics = curvedDiagnostics;
    diagnostics.insert(diagnostics.end(), flatDiagnostics.begin(), flatDiagnostics.end());
    // The census decides what the failure means: mold trapped for every pair of directions sampled is a witnessed obstruction under translation release
    // (evidence at the census resolution, which leans toward "free"); anything else is a search that ran out.
    const bool witnessed = coverage.ran && coverage.best.trappedMm3 > 0.0001 * coverage.moldVolumeMm3;
    MasterFailure none = failureOf(witnessed ? MasterOutcomeCode::WitnessedObstruction : MasterOutcomeCode::NoFeasiblePlan, MasterReleaseStage::None,
                                       "neither a flat parting plane along any of " + std::to_string(axesEvaluated) + " candidate release axes nor a curved parting surface along the " + std::to_string(curvedAxes) +
                                           " most promising lets both halves be pulled apart along one axis. This is a limit of the bounded search (opposing translation, a seam that is a height field), not proof that no rigid two-part solution exists.",
                                       diagnostics, witnessed ? "census_trapped" : "search_exhausted");
    if (witnessed) {
      none.message = "mold is trapped for every pair of release directions sampled by the census: a witnessed obstruction under translation release (evidence at the census resolution, which leans toward 'free'; not a proof for every motion). " + none.message;
      if (std::isfinite(coverage.trappedBounds.min.x)) none.region = coverage.trappedBounds;
    }
    for (const std::string& line : searchLog) none.diagnostics.push_back("search: " + line);
    return makeMasterFailure(std::move(none), elapsed());
  }
  MasterFailure f = *lastFailure;
  f.diagnostics.insert(f.diagnostics.end(), curvedDiagnostics.begin(), curvedDiagnostics.end());
  for (const std::string& line : searchLog) f.diagnostics.push_back("search: " + line);
  f.diagnostics.push_back("constructed " + std::to_string(constructed) + " flat and " + std::to_string(curvedConstructed) + " curved candidate(s).");
  return makeMasterFailure(std::move(f), elapsed());
}

namespace {

/// A model farther from the origin than any print volume is planned in a frame at its own centre: the kernel holds single-precision coordinates, which at
/// 10,000 mm are about 1 um apart and made releasable parts unverifiable. The shift is by whole millimetres, so subtracting it is exact.
constexpr double kLocalFrameBeyondMm = 500;

std::array<double, 3> localFrameOrigin(const MasterSeedSnapshot& seed) {
  const std::size_t vc = seed.sourceMesh.positions.size() / 3;
  if (vc == 0) return {0, 0, 0};
  const Bounds3 b = boundsOfPositions(seed.sourceMesh.positions, vc);
  std::array<double, 3> c{std::round(0.5 * (b.min.x + b.max.x)), std::round(0.5 * (b.min.y + b.max.y)), std::round(0.5 * (b.min.z + b.max.z))};
  if (!(std::max({std::fabs(c[0]), std::fabs(c[1]), std::fabs(c[2])}) > kLocalFrameBeyondMm) || !std::isfinite(c[0] + c[1] + c[2])) return {0, 0, 0};
  return c;
}

void shiftBounds(Bounds3& b, const std::array<double, 3>& by) {
  b.min = {b.min.x + by[0], b.min.y + by[1], b.min.z + by[2]};
  b.max = {b.max.x + by[0], b.max.y + by[1], b.max.z + by[2]};
}

/// Puts everything that is expressed in the model's frame back where the model is. The masters themselves are in their print frames and do not move.
void returnToModelFrame(MasterMoldOutcome& outcome, const std::array<double, 3>& c) {
  if (outcome.failure && outcome.failure->region) shiftBounds(*outcome.failure->region, c);
  if (!outcome.plan) return;
  for (VirtualWorkingHalf& half : outcome.plan->halves) {
    for (std::size_t i = 0; i < half.mesh.positions.size(); ++i) half.mesh.positions[i] += c[i % 3];
    shiftBounds(half.facts.bounds, c);
  }
  for (MasterTool& tool : outcome.plan->masters)  // column-major 4x4: print = A (model - c) + t, so the translation becomes t - A c
    for (std::size_t r = 0; r < 3; ++r) tool.printFromModel[12 + r] -= tool.printFromModel[r] * c[0] + tool.printFromModel[4 + r] * c[1] + tool.printFromModel[8 + r] * c[2];
  MasterSeam& seam = outcome.plan->seam;
  if (seam.kind != "height-field") seam.planeOffsetMm += seam.pullAxis.x * c[0] + seam.pullAxis.y * c[1] + seam.pullAxis.z * c[2];
  const std::string shift = "(" + fmt(c[0]) + ", " + fmt(c[1]) + ", " + fmt(c[2]) + ")";
  outcome.plan->searchLog.insert(outcome.plan->searchLog.begin(), "planned in a frame at the model's centre; coordinates in this log and in the notes are the model's minus " + shift + " mm");
}

}  // namespace

MasterMoldOutcome planTwoPartMasters(IMeshGeometryEngine& engine, const MasterSeedSnapshot& input, const MasterProcessProfile& profile, const MasterMoldEngineHooks& hooks) {
  const auto started = std::chrono::steady_clock::now();
  const std::array<double, 3> origin = localFrameOrigin(input);
  const bool shifted = origin != std::array<double, 3>{0, 0, 0};
  MasterSeedSnapshot local;
  if (shifted) {
    local = input;
    for (std::size_t i = 0; i < local.sourceMesh.positions.size(); ++i) local.sourceMesh.positions[i] = static_cast<float>(static_cast<double>(local.sourceMesh.positions[i]) - origin[i % 3]);
    shiftBounds(local.sourceBounds, {-origin[0], -origin[1], -origin[2]});
    shiftBounds(local.sourceMesh.bounds, {-origin[0], -origin[1], -origin[2]});
  }
  const MasterSeedSnapshot& seed = shifted ? local : input;
  std::string stage = "analyzing_geometry";
  MasterMoldEngineHooks tracked = hooks;
  tracked.onStage = [&](const MasterMoldProgressStage& s) {
    stage = s.detail ? s.stage + " (" + *s.detail + ")" : s.stage;
    if (hooks.onStage) hooks.onStage(s);
  };
  const auto limited = [&](const std::string& what, const char* subcode) {
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return makeMasterFailure(failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None,
                                       what + " after " + fmt(ms / 1000) + " s while " + stage +
                                           ". The search was not finished: this says nothing about whether the product can be molded.",
                                       {}, subcode),
                             ms);
  };
  try {
    MasterMoldOutcome outcome = planWithinBudget(engine, seed, profile, tracked);
    if (shifted) returnToModelFrame(outcome, origin);
    return outcome;
  } catch (const CodedError& error) {
    if (error.code() == "deadline") return limited("the time budget ran out", "deadline");
    if (error.code() == "memory") return limited("the memory budget ran out", "memory");
    throw;
  } catch (const std::bad_alloc&) {
    return limited("memory ran out", "memory");
  }
}
}  // namespace craft
