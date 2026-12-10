#include "master/PlannerCommon.h"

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

Frame frameForAxis(const V3& axis) {
  const V3 u = unit(axis);
  const V3 helper = std::fabs(u[0]) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
  const V3 e1 = unit(sub(helper, scaled(u, dot(helper, u))));
  const V3 e2 = cross(u, e1);
  return {{e1, e2, u}};
}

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

std::vector<MeshPayload> patchPrismMeshes(const std::vector<std::array<V3, 3>>& faces, const V3& shift) {
  std::vector<MeshPayload> out;
  if (faces.empty()) return out;
  using Key = std::tuple<double, double, double>;
  std::map<Key, std::uint32_t> ids;
  std::vector<V3> points;
  const auto idOf = [&](const V3& p) {
    const auto [it, inserted] = ids.emplace(Key{p[0], p[1], p[2]}, static_cast<std::uint32_t>(points.size()));
    if (inserted) points.push_back(p);
    return it->second;
  };
  std::vector<std::array<std::uint32_t, 3>> tri(faces.size());
  for (std::size_t f = 0; f < faces.size(); ++f) tri[f] = {idOf(faces[f][0]), idOf(faces[f][1]), idOf(faces[f][2])};
  // patches: faces joined across a shared edge
  std::vector<std::size_t> parent(faces.size());
  for (std::size_t f = 0; f < parent.size(); ++f) parent[f] = f;
  const std::function<std::size_t(std::size_t)> find = [&](std::size_t x) { return parent[x] == x ? x : parent[x] = find(parent[x]); };
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> firstOnEdge;
  for (std::size_t f = 0; f < tri.size(); ++f)
    for (int e = 0; e < 3; ++e) {
      const std::uint32_t u = tri[f][static_cast<std::size_t>(e)], v = tri[f][static_cast<std::size_t>((e + 1) % 3)];
      const auto [it, inserted] = firstOnEdge.emplace(std::make_pair(std::min(u, v), std::max(u, v)), f);
      if (!inserted) parent[find(f)] = find(it->second);
    }
  std::map<std::size_t, std::vector<std::size_t>> patches;
  for (std::size_t f = 0; f < tri.size(); ++f) patches[find(f)].push_back(f);
  for (const auto& [root, members] : patches) {
    // the directed edges of the patch: an edge used twice the same way or by more than two faces is not a patch of one orientation
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> directed;
    bool ok = true;
    for (const std::size_t f : members)
      for (int e = 0; e < 3; ++e) {
        const std::uint32_t u = tri[f][static_cast<std::size_t>(e)], v = tri[f][static_cast<std::size_t>((e + 1) % 3)];
        if (++directed[{u, v}] > 1) ok = false;
      }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> boundary;
    std::map<std::uint32_t, int> boundaryDegree;
    if (ok)
      for (const auto& [edge, count] : directed)
        if (directed.find({edge.second, edge.first}) == directed.end()) {
          boundary.push_back(edge);
          ++boundaryDegree[edge.first];
          ++boundaryDegree[edge.second];
        }
    for (const auto& [vertex, degree] : boundaryDegree)
      if (degree != 2) ok = false;  // a vertex where two loops of the boundary touch: the walls would share an edge
    if (!ok || boundary.empty()) {
      for (const std::size_t f : members) out.push_back(prismMesh(faces[f][0], faces[f][1], faces[f][2], shift));
      continue;
    }
    std::map<std::uint32_t, std::uint32_t> local;
    MeshPayload m;
    std::vector<std::uint32_t> order;
    for (const std::size_t f : members)
      for (const std::uint32_t id : tri[f])
        if (local.emplace(id, static_cast<std::uint32_t>(order.size())).second) order.push_back(id);
    const std::uint32_t n = static_cast<std::uint32_t>(order.size());
    for (const std::uint32_t id : order) m.positions.insert(m.positions.end(), points[id].begin(), points[id].end());
    for (const std::uint32_t id : order) m.positions.insert(m.positions.end(), {points[id][0] + shift[0], points[id][1] + shift[1], points[id][2] + shift[2]});
    for (const std::size_t f : members) {
      const std::uint32_t a = local[tri[f][0]], b = local[tri[f][1]], c = local[tri[f][2]];
      m.indices.insert(m.indices.end(), {a, b, c, a + n, c + n, b + n});  // the faces, and the same faces shifted and turned over
    }
    for (const auto& [u, v] : boundary) {
      const std::uint32_t a = local[u], b = local[v];
      m.indices.insert(m.indices.end(), {a, a + n, b + n, a, b + n, b});  // a wall along each boundary edge
    }
    if (analyzeSolidBody(m).volumeMm3 < 0)
      for (std::size_t i = 0; i < m.indices.size(); i += 3) std::swap(m.indices[i + 1], m.indices[i + 2]);
    out.push_back(std::move(m));
  }
  return out;
}

MasterFailure failureOf(MasterOutcomeCode code, MasterReleaseStage stage, std::string message, std::vector<std::string> diagnostics, std::string subcode) {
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

bool squareFrameFor(const V3& u, const V3& v, Frame& frame) {
  const V3 uu = unit(u), vv = unit(v);
  if (!(std::fabs(dot(uu, vv)) < 0.02)) return false;
  const V3 x = unit(sub(vv, scaled(uu, dot(vv, uu))));
  frame = Frame{{x, cross(uu, x), uu}};
  return true;
}

/// The planes of a part that stands in the frame of its two release directions. A part made of faces square to one another (a block, a bracket, a box with holes) has
/// faces that lie in planes of x = c, y = c and z = c in a frame whose axes are along them, but it arrives as single-precision coordinates that were rotated, so its
/// faces are in those planes only to a few nanometres, and the pieces cut from it then carry layers of picometres between faces that should be one. Each vertex of
/// a triangle that is square to an axis (its normal within `maxTilt` of it) is put on the mean of the cluster of such vertex coordinates within `gapMm` of it, so
/// that the faces are in their planes exactly. A smooth surface has no such triangles but at its poles, where the change is below `gapMm`. `moved` is the farthest a
/// vertex was moved.
void snapSquareFacesToPlanes(MeshPayload& mesh, double gapMm, double maxTilt, double& moved) {
  moved = 0;
  const std::size_t count = mesh.triangleCount();
  for (std::size_t axis = 0; axis < 3; ++axis) {
    std::vector<std::uint32_t> members;
    std::vector<char> in(mesh.vertexCount(), 0);
    for (std::size_t t = 0; t < count; ++t) {
      V3 q[3];
      for (std::size_t k = 0; k < 3; ++k) {
        const std::size_t vi = mesh.indices[3 * t + k];
        q[k] = {mesh.positions[3 * vi], mesh.positions[3 * vi + 1], mesh.positions[3 * vi + 2]};
      }
      const V3 n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
      const double len = norm(n);
      if (!(len > 0) || std::fabs(n[axis]) / len < 1.0 - maxTilt) continue;
      for (std::size_t k = 0; k < 3; ++k) {
        const std::uint32_t vi = mesh.indices[3 * t + k];
        if (!in[vi]) in[vi] = 1, members.push_back(vi);
      }
    }
    std::sort(members.begin(), members.end(), [&](std::uint32_t a, std::uint32_t b) { return mesh.positions[3 * a + axis] < mesh.positions[3 * b + axis]; });
    for (std::size_t i = 0; i < members.size();) {
      std::size_t j = i + 1;
      while (j < members.size() && mesh.positions[3 * members[j] + axis] - mesh.positions[3 * members[j - 1] + axis] <= gapMm) ++j;
      double sum = 0;
      for (std::size_t k = i; k < j; ++k) sum += mesh.positions[3 * members[k] + axis];
      const double level = sum / static_cast<double>(j - i);
      for (std::size_t k = i; k < j; ++k) {
        moved = std::max(moved, std::fabs(mesh.positions[3 * members[k] + axis] - level));
        mesh.positions[3 * members[k] + axis] = level;
      }
      i = j;
    }
  }
}

void snapEdgesAlongAxes(MeshPayload& mesh, double gapMm, double maxTilt, double& moved) {
  moved = 0;
  const std::size_t vertices = mesh.vertexCount(), count = mesh.triangleCount();
  for (int round = 0; round < 3; ++round)
    for (const std::size_t axis : {std::size_t{2}, std::size_t{0}, std::size_t{1}}) {
      const std::size_t p1 = (axis + 1) % 3, p2 = (axis + 2) % 3;
      std::vector<std::uint32_t> parent(vertices);
      for (std::size_t v = 0; v < vertices; ++v) parent[v] = static_cast<std::uint32_t>(v);
      const auto find = [&](std::uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
      };
      std::vector<char> touched(vertices, 0);
      for (std::size_t t = 0; t < count; ++t)
        for (std::size_t k = 0; k < 3; ++k) {
          const std::uint32_t a = mesh.indices[3 * t + k], b = mesh.indices[3 * t + (k + 1) % 3];
          const double d[3] = {mesh.positions[3 * b] - mesh.positions[3 * a], mesh.positions[3 * b + 1] - mesh.positions[3 * a + 1], mesh.positions[3 * b + 2] - mesh.positions[3 * a + 2]};
          const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
          if (!(len > 0) || std::hypot(d[p1], d[p2]) > maxTilt * len || std::fabs(d[axis]) < 0.5 * len) continue;
          touched[a] = touched[b] = 1;
          parent[find(a)] = find(b);
        }
      std::map<std::uint32_t, std::vector<std::uint32_t>> groups;
      for (std::size_t v = 0; v < vertices; ++v)
        if (touched[v]) groups[find(static_cast<std::uint32_t>(v))].push_back(static_cast<std::uint32_t>(v));
      for (const auto& [root, members] : groups) {
        double m1 = 0, m2 = 0;
        for (const std::uint32_t v : members) {
          m1 += mesh.positions[3 * v + p1];
          m2 += mesh.positions[3 * v + p2];
        }
        m1 /= static_cast<double>(members.size());
        m2 /= static_cast<double>(members.size());
        double farthest = 0;
        for (const std::uint32_t v : members) farthest = std::max(farthest, std::hypot(mesh.positions[3 * v + p1] - m1, mesh.positions[3 * v + p2] - m2));
        if (farthest > gapMm) continue;  // not one line: left as it is
        for (const std::uint32_t v : members) {
          mesh.positions[3 * v + p1] = m1;
          mesh.positions[3 * v + p2] = m2;
        }
        moved = std::max(moved, farthest);
      }
    }
}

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

}  // namespace craft::planner
