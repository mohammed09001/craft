#pragma once

// Test fixtures shared by the Master Mold planner tests: outward, counter-clockwise meshes of known shape, a rotation and a scale, the seed builder that
// the application's own path uses (float32 STL-like input, identity transform), and small helpers to print an outcome. Header-only, test code only.

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ManifoldMeshEngine.h"
#include "master/MasterContract.h"
#include "master/MasterPlanning.h"

namespace craft::fixtures {

constexpr double kPi = 3.14159265358979323846;


// --- fixture meshes (outward, counter-clockwise) -------------------------------------------------------------------------------------------------

inline MeshPayload lathe(const std::vector<std::pair<double, double>>& profile, int segments) {
  MeshPayload m;
  std::vector<std::vector<std::uint32_t>> rings;
  for (const auto& [r, z] : profile) {
    std::vector<std::uint32_t> ring;
    if (r == 0) {
      ring.push_back(static_cast<std::uint32_t>(m.vertexCount()));
      m.positions.insert(m.positions.end(), {0, 0, z});
    } else {
      for (int j = 0; j < segments; ++j) {
        ring.push_back(static_cast<std::uint32_t>(m.vertexCount()));
        const double a = 2 * kPi * j / segments;
        m.positions.insert(m.positions.end(), {r * std::cos(a), r * std::sin(a), z});
      }
    }
    rings.push_back(ring);
  }
  const auto tri = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { m.indices.insert(m.indices.end(), {a, b, c}); };
  for (std::size_t i = 0; i + 1 < rings.size(); ++i) {
    const auto& lo = rings[i];
    const auto& hi = rings[i + 1];
    for (int j = 0; j < segments; ++j) {
      const int k = (j + 1) % segments;
      if (lo.size() == 1) tri(lo[0], hi[static_cast<std::size_t>(k)], hi[static_cast<std::size_t>(j)]);                      // lower pole or cap centre
      else if (hi.size() == 1) tri(hi[0], lo[static_cast<std::size_t>(j)], lo[static_cast<std::size_t>(k)]);                  // upper pole or cap centre
      else {
        tri(lo[static_cast<std::size_t>(j)], lo[static_cast<std::size_t>(k)], hi[static_cast<std::size_t>(k)]);
        tri(lo[static_cast<std::size_t>(j)], hi[static_cast<std::size_t>(k)], hi[static_cast<std::size_t>(j)]);
      }
    }
  }
  return m;
}

inline MeshPayload sphere(double R, int rings, int segments) {  // `rings` even => a vertex ring lies exactly on the equator
  std::vector<std::pair<double, double>> p;
  p.push_back({0, -R});
  for (int k = 1; k < rings; ++k) p.push_back({R * std::sin(kPi * k / rings), -R * std::cos(kPi * k / rings)});
  p.push_back({0, R});
  return lathe(p, segments);
}

inline MeshPayload cylinder(double R, double H, int segments) { return lathe({{0, 0}, {R, 0}, {R, H}, {0, H}}, segments); }
inline MeshPayload frustum(double R0, double R1, double H, int segments) { return lathe({{0, 0}, {R0, 0}, {R1, H}, {0, H}}, segments); }

inline MeshPayload box(double sx, double sy, double sz) {
  MeshPayload m;
  const double v[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  for (const auto& p : v) m.positions.insert(m.positions.end(), {p[0] * sx, p[1] * sy, p[2] * sz});
  m.indices = {0, 3, 2, 0, 2, 1, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5};
  return m;
}

inline MeshPayload torus(double R, double r, int nu, int nv) {
  MeshPayload m;
  for (int i = 0; i < nu; ++i)
    for (int j = 0; j < nv; ++j) {
      const double u = 2 * kPi * i / nu, v = 2 * kPi * j / nv;
      m.positions.insert(m.positions.end(), {(R + r * std::cos(v)) * std::cos(u), (R + r * std::cos(v)) * std::sin(u), r * std::sin(v)});
    }
  const auto id = [&](int i, int j) { return static_cast<std::uint32_t>((i % nu) * nv + (j % nv)); };
  for (int i = 0; i < nu; ++i)
    for (int j = 0; j < nv; ++j) {
      m.indices.insert(m.indices.end(), {id(i, j), id(i + 1, j), id(i + 1, j + 1)});
      m.indices.insert(m.indices.end(), {id(i, j), id(i + 1, j + 1), id(i, j + 1)});
    }
  return m;
}

/// A bowl-like organic solid with a dimple in its top: releasable along its axis, but not a convex body.
inline MeshPayload dimpledBlob(int segments) {
  return lathe({{0, -10}, {6, -9}, {10, -5}, {11, 0}, {10, 5}, {7, 8}, {4, 6.5}, {0, 6}}, segments);
}

/// A plate whose top and bottom surfaces both follow z = amp * sin(x / period) * sin(y / period) (the top lifted by `thickness`): every vertical column
/// meets it in one interval, yet no plane separates the faces that look down from the faces that look up, along any axis.
inline MeshPayload wavyPlate(double half, int n, double amp, double period, double thickness) {
  MeshPayload m;
  const auto zOf = [&](double x, double y) { return amp * std::sin(x / period) * std::sin(y / period); };
  const int W = n + 1;
  for (const double lift : {thickness, 0.0})  // top grid first, then bottom grid
    for (int j = 0; j <= n; ++j)
      for (int i = 0; i <= n; ++i) {
        const double x = -half + 2 * half * i / n, y = -half + 2 * half * j / n;
        m.positions.insert(m.positions.end(), {x, y, zOf(x, y) + lift});
      }
  const std::uint32_t bottomBase = static_cast<std::uint32_t>(W * W);
  const auto top = [&](int i, int j) { return static_cast<std::uint32_t>(j * W + i); };
  const auto bot = [&](int i, int j) { return bottomBase + static_cast<std::uint32_t>(j * W + i); };
  for (int j = 0; j < n; ++j)
    for (int i = 0; i < n; ++i) {
      m.indices.insert(m.indices.end(), {top(i, j), top(i + 1, j), top(i + 1, j + 1), top(i, j), top(i + 1, j + 1), top(i, j + 1)});
      m.indices.insert(m.indices.end(), {bot(i, j), bot(i + 1, j + 1), bot(i + 1, j), bot(i, j), bot(i, j + 1), bot(i + 1, j + 1)});
    }
  std::vector<std::pair<int, int>> ring;  // counter-clockwise seen from above
  for (int i = 0; i < n; ++i) ring.push_back({i, 0});
  for (int j = 0; j < n; ++j) ring.push_back({n, j});
  for (int i = n; i > 0; --i) ring.push_back({i, n});
  for (int j = n; j > 0; --j) ring.push_back({0, j});
  for (std::size_t k = 0; k < ring.size(); ++k) {
    const auto [pi, pj] = ring[k];
    const auto [qi, qj] = ring[(k + 1) % ring.size()];
    m.indices.insert(m.indices.end(), {top(pi, pj), bot(pi, pj), bot(qi, qj), top(pi, pj), bot(qi, qj), top(qi, qj)});
  }
  return m;
}

/// A prism whose side walls are cut like a machined gear tooth flank: each wall is a quad with a vertex halfway up both edges, split into triangles that
/// lie in one plane (to the rounding of float32 coordinates) but touch only through their neighbours.
inline MeshPayload threadedPrism(int sides, double radius, double height) {
  MeshPayload m;
  const auto addRing = [&](double z) {
    for (int i = 0; i < sides; ++i) {
      const double a = 2 * kPi * i / sides;
      m.positions.insert(m.positions.end(), {radius * std::cos(a), radius * std::sin(a), z});
    }
  };
  addRing(0);
  addRing(height / 2);
  addRing(height);
  const auto at = [&](int ring, int i) { return static_cast<std::uint32_t>(ring * sides + (i % sides)); };
  for (int i = 0; i < sides; ++i) {
    m.indices.insert(m.indices.end(), {at(0, i), at(0, i + 1), at(1, i + 1)});
    m.indices.insert(m.indices.end(), {at(0, i), at(1, i + 1), at(1, i)});
    m.indices.insert(m.indices.end(), {at(1, i), at(1, i + 1), at(2, i + 1)});
    m.indices.insert(m.indices.end(), {at(1, i), at(2, i + 1), at(2, i)});
  }
  const std::uint32_t bottomCentre = static_cast<std::uint32_t>(m.vertexCount());
  m.positions.insert(m.positions.end(), {0, 0, 0});
  const std::uint32_t topCentre = static_cast<std::uint32_t>(m.vertexCount());
  m.positions.insert(m.positions.end(), {0, 0, height});
  for (int i = 0; i < sides; ++i) {
    m.indices.insert(m.indices.end(), {bottomCentre, at(0, i + 1), at(0, i)});
    m.indices.insert(m.indices.end(), {topCentre, at(2, i), at(2, i + 1)});
  }
  return m;
}

/// Every triangle split in four by its edge midpoints, `levels` times: the same surface (the new vertices lie on the old faces), more triangles for the Booleans to work through.
inline MeshPayload subdivided(MeshPayload m, int levels) {
  for (int level = 0; level < levels; ++level) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> mid;
    const auto midpoint = [&](std::uint32_t a, std::uint32_t b) {
      const auto key = std::make_pair(std::min(a, b), std::max(a, b));
      const auto it = mid.find(key);
      if (it != mid.end()) return it->second;
      const std::uint32_t id = static_cast<std::uint32_t>(m.vertexCount());
      for (int k = 0; k < 3; ++k) m.positions.push_back(0.5 * (m.positions[3 * a + static_cast<std::size_t>(k)] + m.positions[3 * b + static_cast<std::size_t>(k)]));
      mid[key] = id;
      return id;
    };
    std::vector<std::uint32_t> next;
    for (std::size_t t = 0; t < m.indices.size(); t += 3) {
      const std::uint32_t a = m.indices[t], b = m.indices[t + 1], c = m.indices[t + 2];
      const std::uint32_t ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
      next.insert(next.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
    }
    m.indices = std::move(next);
  }
  return m;
}

inline void rotate(MeshPayload& m, double ax, double ay, double az, double degrees) {
  const double n = std::sqrt(ax * ax + ay * ay + az * az);
  ax /= n; ay /= n; az /= n;
  const double c = std::cos(degrees * kPi / 180), s = std::sin(degrees * kPi / 180);
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    const double x = m.positions[3 * i], y = m.positions[3 * i + 1], z = m.positions[3 * i + 2];
    const double d = ax * x + ay * y + az * z;
    m.positions[3 * i] = x * c + (ay * z - az * y) * s + ax * d * (1 - c);
    m.positions[3 * i + 1] = y * c + (az * x - ax * z) * s + ay * d * (1 - c);
    m.positions[3 * i + 2] = z * c + (ax * y - ay * x) * s + az * d * (1 - c);
  }
}

inline void scale(MeshPayload& m, double sx, double sy, double sz) {
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    m.positions[3 * i] *= sx;
    m.positions[3 * i + 1] *= sy;
    m.positions[3 * i + 2] *= sz;
  }
}

inline MasterSeedSnapshot seedFor(const MeshPayload& mesh, const std::string& name) {
  MasterSeedInput input;
  auto& g = input.sourcePartGeometry;
  g.modelId = name;
  g.positions = mesh.positions;
  g.indices = mesh.indices;
  g.transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  Bounds3 b = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (int a = 0; a < 3; ++a) {
      b.min[a] = std::min(b.min[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
      b.max[a] = std::max(b.max[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
    }
  g.localBounds = b;
  g.geometryVersion = "geom-" + name;
  input.projectRevision = "rev-1";
  return worldMeshFromSnapshot(buildMasterMoldSeedSnapshot(input));
}

inline std::string describe(const MasterMoldOutcome& o) {
  if (o.success()) return "success";
  std::string s = std::string(masterOutcomeCodeName(o.code)) + ": " + o.failure->message;
  for (const auto& d : o.failure->diagnostics) s += " | " + d;
  return s;
}

inline double volumeOf(IMeshGeometryEngine&, const SolidPtr& s) { return s->isEmpty() ? 0.0 : s->volume(); }

inline MeshPayload mapped(const MeshPayload& m, const std::array<double, 16>& t) {
  MeshPayload out = m;
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    const double x = m.positions[3 * i], y = m.positions[3 * i + 1], z = m.positions[3 * i + 2];
    out.positions[3 * i] = t[0] * x + t[4] * y + t[8] * z + t[12];
    out.positions[3 * i + 1] = t[1] * x + t[5] * y + t[9] * z + t[13];
    out.positions[3 * i + 2] = t[2] * x + t[6] * y + t[10] * z + t[14];
  }
  return out;
}

}  // namespace craft::fixtures
