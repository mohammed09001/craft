#include "master/MasterPlanning.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "geometry/TriangleTree.h"
#include "geometry/GeometryTolerance.h"
#include "geometry/MeshAnalysis.h"
#include "master/MasterContract.h"
#include "master/MasterTolerances.h"
#include "master/TriangleIntersection.h"
#include "mold/Registration.h"  // jsNumberToString

namespace craft {

namespace {

// --- stable JSON.stringify (insertion order, like hashStableValues) --------------------------
std::string num(double v) { return std::isfinite(v) ? jsNumberToString(v) : "null"; }

std::string quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else out += c;
  }
  return out + "\"";
}

std::string boundsJson(const Bounds3& b) {
  return "{\"min\":{\"x\":" + num(b.min.x) + ",\"y\":" + num(b.min.y) + ",\"z\":" + num(b.min.z) + "},\"max\":{\"x\":" +
         num(b.max.x) + ",\"y\":" + num(b.max.y) + ",\"z\":" + num(b.max.z) + "}}";
}

std::string transformJson(const std::array<double, 16>& t) {
  std::string out = "[";
  for (int i = 0; i < 16; ++i) out += (i ? "," : "") + num(t[i]);
  return out + "]";
}

std::string hashStable(const std::string& json) { return finishHash(hashText(json)); }

std::string volumeJson(const std::optional<Point3>& v) {
  if (!v) return "null";
  return "{\"x\":" + num(v->x) + ",\"y\":" + num(v->y) + ",\"z\":" + num(v->z) + "}";
}

std::string optNum(const std::optional<double>& v) { return v ? num(*v) : "null"; }

std::string curvedResolutionsJson(const MasterProcessProfile& p) {
  std::string out = "[";
  for (std::size_t i = 0; i < p.curvedSeamResolutions.size(); ++i) out += (i ? "," : "") + num(p.curvedSeamResolutions[i]);
  return out + "]";
}

/// Every field of the profile that changes the geometry, plus the contract version: a result of an older contract can never match a new identity.
std::string profileJson(const MasterProcessProfile& p) {
  return "{\"contractVersion\":" + num(kMasterContractVersion) + ",\"profileId\":" + quote(p.profileId) + ",\"workingWallMm\":" + optNum(p.workingWallMm) +
         ",\"sprueRadiusMm\":" + optNum(p.sprueRadiusMm) + ",\"masterWallMm\":" + num(p.masterWallMm) + ",\"masterBaseMm\":" + num(p.masterBaseMm) +
         ",\"freeboardMm\":" + num(p.freeboardMm) + ",\"sideDraftDeg\":" + num(p.sideDraftDeg) + ",\"allowSideCores\":" + std::string(p.allowSideCores ? "true" : "false") + ",\"ventRadiusMm\":" + num(p.ventRadiusMm) + ",\"maxVents\":" + std::to_string(p.maxVents) + ",\"keyRadiusMm\":" + num(p.keyRadiusMm) + ",\"keyHeightMm\":" + num(p.keyHeightMm) +
         ",\"keyClearanceMm\":" + num(p.keyClearanceMm) + ",\"keyDraftDeg\":" + num(p.keyDraftDeg) + ",\"slidingSine\":" + num(p.slidingSine) + ",\"blockedVolumeMm3\":" + num(p.blockedVolumeMm3) +
         ",\"clearVolumeMm3\":" + num(p.clearVolumeMm3) + ",\"wasteMargin\":" + num(p.wasteMargin) + ",\"density\":" + optNum(p.workingMoldDensityGPerCm3) +
         ",\"fidelityToleranceMm\":" + num(p.fidelityToleranceMm) + ",\"repairBudgetShareOfLongestSide\":" + num(p.repairBudgetShareOfLongestSide) + ",\"repairBudgetFloorMm\":" + num(p.repairBudgetFloorMm) + ",\"maxConstructedCandidates\":" + num(p.maxConstructedCandidates) +
         ",\"maxSweepPrisms\":" + num(p.maxSweepPrisms) + ",\"maxCurvedAxes\":" + num(p.maxCurvedAxes) + ",\"curvedSeamResolutions\":" + curvedResolutionsJson(p) + ",\"coverageResolution\":" + num(p.coverageResolution) + ",\"coverageDirections\":" + num(p.coverageDirections) + "}";
}

bool transformIsIdentity(const std::array<double, 16>& t) {
  for (int i = 0; i < 16; ++i) {
    const double expected = (i % 5 == 0) ? 1.0 : 0.0;
    if (std::fabs(t[i] - expected) > 1e-12) return false;
  }
  return true;
}


}  // namespace

std::string stableJsonQuote(const std::string& text) { return quote(text); }

// --- seed ---------------------------------------------------------------------------------------

Bounds3 worldBoundsFromLocal(const Bounds3& l, const std::array<double, 16>& t) {
  double minX = INFINITY, minY = INFINITY, minZ = INFINITY, maxX = -INFINITY, maxY = -INFINITY, maxZ = -INFINITY;
  for (double cx : {l.min.x, l.max.x})
    for (double cy : {l.min.y, l.max.y})
      for (double cz : {l.min.z, l.max.z}) {
        const double x = t[0] * cx + t[4] * cy + t[8] * cz + t[12];
        const double y = t[1] * cx + t[5] * cy + t[9] * cz + t[13];
        const double z = t[2] * cx + t[6] * cy + t[10] * cz + t[14];
        minX = std::min(minX, x); minY = std::min(minY, y); minZ = std::min(minZ, z);
        maxX = std::max(maxX, x); maxY = std::max(maxY, y); maxZ = std::max(maxZ, z);
      }
  return {{minX, minY, minZ}, {maxX, maxY, maxZ}};
}

std::string masterSourceGeometryVersion(const std::string& geometryVersion, const Bounds3& localBounds,
                                        const std::array<double, 16>& transform) {
  const Bounds3 bounds = worldBoundsFromLocal(localBounds, transform);
  return "master-seed-mesh:" +
         hashStable("{\"local\":" + quote(geometryVersion) + ",\"transform\":" + transformJson(transform) +
                    ",\"bounds\":" + boundsJson(bounds) + "}");
}

MasterSeedSnapshot buildMasterMoldSeedSnapshot(const MasterSeedInput& input) {
  const MasterSeedGeometryInput& g = input.sourcePartGeometry;
  if (g.positions.empty() || g.indices.empty()) {
    throw std::invalid_argument("Master Mold requires imported part geometry; none was captured.");
  }
  if (g.positions.size() % 3 != 0 || g.indices.size() % 3 != 0) {
    throw std::invalid_argument("Master Mold source geometry payload is malformed.");
  }
  for (double v : g.positions) {
    if (!std::isfinite(v)) throw std::invalid_argument("Master Mold source geometry contains non-finite values.");
  }
  for (double v : g.transform) {
    if (!std::isfinite(v)) throw std::invalid_argument("Master Mold source geometry contains non-finite values.");
  }

  MasterSeedSnapshot s;
  s.sourceMesh.positions.reserve(g.positions.size());
  for (double v : g.positions) s.sourceMesh.positions.push_back(static_cast<float>(v));
  s.sourceMesh.indices = g.indices;
  const Bounds3 bounds = worldBoundsFromLocal(g.localBounds, g.transform);
  const std::string version = masterSourceGeometryVersion(g.geometryVersion, g.localBounds, g.transform);
  s.seedId = hashStable("{\"schemaVersion\":1,\"sourceModelId\":" + quote(g.modelId) +
                        ",\"sourceGeometryVersion\":" + quote(version) +
                        ",\"printerBuildVolume\":" + volumeJson(input.printerBuildVolume) +
                        ",\"processProfile\":" + profileJson(input.processProfile) +
                        ",\"sourceProjectRevision\":" + quote(input.projectRevision) + "}");
  s.sourceModelId = g.modelId;
  s.sourceGeometryVersion = version;
  s.sourceMesh.modelId = g.modelId;
  s.sourceMesh.bounds = bounds;
  s.sourceMesh.geometryVersion = version;
  s.sourceTransform = g.transform;
  s.sourceBounds = bounds;
  s.printerBuildVolume = input.printerBuildVolume;
  s.processProfile = input.processProfile;
  s.sourceProjectRevision = input.projectRevision;
  return s;
}

MasterSeedSnapshot worldMeshFromSnapshot(const MasterSeedSnapshot& snapshot) {
  if (transformIsIdentity(snapshot.sourceTransform)) return snapshot;
  MasterSeedSnapshot world = snapshot;
  const auto& t = snapshot.sourceTransform;
  const std::vector<float>& in = snapshot.sourceMesh.positions;
  std::vector<float>& out = world.sourceMesh.positions;
  for (std::size_t i = 0; i + 2 < in.size(); i += 3) {
    const double x = in[i], y = in[i + 1], z = in[i + 2];
    out[i] = static_cast<float>(t[0] * x + t[4] * y + t[8] * z + t[12]);
    out[i + 1] = static_cast<float>(t[1] * x + t[5] * y + t[9] * z + t[13]);
    out[i + 2] = static_cast<float>(t[2] * x + t[6] * y + t[10] * z + t[14]);
  }
  return world;
}

std::string masterSeedStalenessIdentity(const std::string& sourceGeometryVersion, const std::optional<Point3>& printerBuildVolume,
                                        const MasterProcessProfile& profile) {
  return hashStable("{\"sourceGeometryVersion\":" + quote(sourceGeometryVersion) + ",\"printerBuildVolume\":" + volumeJson(printerBuildVolume) +
                    ",\"processProfile\":" + profileJson(profile) + "}");
}

// --- preflight ----------------------------------------------------------------------------------

namespace {
struct CellKey {
  std::int64_t x, y, z;
  bool operator==(const CellKey&) const = default;
};
struct CellKeyHash {
  std::size_t operator()(const CellKey& k) const {
    std::uint64_t h = static_cast<std::uint64_t>(k.x) * 0x9E3779B185EBCA87ull;
    h ^= static_cast<std::uint64_t>(k.y) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= static_cast<std::uint64_t>(k.z) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return static_cast<std::size_t>(h);
  }
};
}  // namespace

std::vector<std::int32_t> weldedVertexIds(const std::vector<float>& positions, std::size_t vertexCount, double toleranceMm) {
  const double cellSize = std::max(toleranceMm, 1e-9);
  const double toleranceSq = toleranceMm * toleranceMm;
  std::unordered_map<CellKey, std::vector<std::size_t>, CellKeyHash> buckets;
  std::vector<std::int32_t> weldId(vertexCount, -1);
  std::int32_t nextId = 0;
  const auto cellIndexOf = [&](double c) { return static_cast<std::int64_t>(std::floor(c / cellSize)); };

  for (std::size_t vertex = 0; vertex < vertexCount; ++vertex) {
    const double x = positions[vertex * 3], y = positions[vertex * 3 + 1], z = positions[vertex * 3 + 2];
    const std::int64_t cx = cellIndexOf(x), cy = cellIndexOf(y), cz = cellIndexOf(z);
    std::int32_t matched = -1;
    for (int dx = -1; dx <= 1 && matched == -1; ++dx)
      for (int dy = -1; dy <= 1 && matched == -1; ++dy)
        for (int dz = -1; dz <= 1 && matched == -1; ++dz) {
          const auto it = buckets.find({cx + dx, cy + dy, cz + dz});
          if (it == buckets.end()) continue;
          for (std::size_t other : it->second) {
            const double ox = positions[other * 3] - x, oy = positions[other * 3 + 1] - y,
                         oz = positions[other * 3 + 2] - z;
            if (ox * ox + oy * oy + oz * oz <= toleranceSq) {
              matched = weldId[other];
              break;
            }
          }
        }
    weldId[vertex] = matched == -1 ? nextId++ : matched;
    buckets[{cx, cy, cz}].push_back(vertex);
  }
  return weldId;
}

double weldToleranceMmFor(const Bounds3& bounds) {
  try {
    return buildGeometryTolerancePolicy(bounds, 0).containmentToleranceMm;
  } catch (const std::exception&) {
    return 1e-4;
  }
}

Bounds3 boundsOfPositions(const std::vector<float>& positions, std::size_t vertexCount) {
  Bounds3 b = emptyBounds();
  for (std::size_t v = 0; v < vertexCount; ++v) {
    const double x = positions[v * 3], y = positions[v * 3 + 1], z = positions[v * 3 + 2];
    if (x < b.min.x) b.min.x = x;
    if (y < b.min.y) b.min.y = y;
    if (z < b.min.z) b.min.z = z;
    if (x > b.max.x) b.max.x = x;
    if (y > b.max.y) b.max.y = y;
    if (z > b.max.z) b.max.z = z;
  }
  return b;
}

namespace {
struct UnionFind {
  std::vector<std::int32_t> parent;
  explicit UnionFind(std::size_t n) : parent(n) {
    for (std::size_t i = 0; i < n; ++i) parent[i] = static_cast<std::int32_t>(i);
  }
  std::int32_t find(std::int32_t x) {
    std::int32_t root = x;
    while (parent[root] != root) root = parent[root];
    while (parent[x] != root) {
      const std::int32_t next = parent[x];
      parent[x] = root;
      x = next;
    }
    return root;
  }
  void unite(std::int32_t a, std::int32_t b) {
    const auto ra = find(a), rb = find(b);
    if (ra != rb) parent[ra] = rb;
  }
};

struct EdgeEntry {
  int count = 0;
  std::vector<std::pair<std::int32_t, std::int32_t>> directed;
  std::vector<int> triangles;
};

std::string toFixed4(double v) {
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.4f", v);
  return buf;
}
}  // namespace

MeshPreflightResult runMeshPreflight(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, std::uint64_t pairTestBudget) {
  MeshPreflightResult r;
  const std::size_t triangleCount = indices.size() / 3;
  const std::size_t vertexCount = positions.size() / 3;
  r.triangleCount = static_cast<int>(triangleCount);
  r.vertexCount = static_cast<int>(vertexCount);

  if (positions.size() % 3 != 0 || indices.size() % 3 != 0 || triangleCount == 0 || vertexCount == 0) {
    r.status = "invalid-for-master-mold";
    r.issues.push_back({"non_finite_geometry", "error",
                        "source geometry is empty or malformed (positions/indices not triangle-aligned).", 0});
    return r;
  }

  int nonFinite = 0;
  for (float v : positions) if (!std::isfinite(v)) ++nonFinite;
  for (std::uint32_t v : indices) if (v >= vertexCount) ++nonFinite;
  if (nonFinite > 0) {
    r.issues.push_back({"non_finite_geometry", "error",
                        std::to_string(nonFinite) + " non-finite coordinate(s) or out-of-range vertex index(es).", nonFinite});
    r.status = "invalid-for-master-mold";
    return r;
  }

  const Bounds3 bounds = boundsOfPositions(positions, vertexCount);
  const std::vector<std::int32_t> weldId = weldedVertexIds(positions, vertexCount, weldToleranceMmFor(bounds));

  std::vector<double> areas(triangleCount);
  double totalArea = 0, signedVolume6 = 0;
  std::unordered_map<std::uint64_t, EdgeEntry> edges;
  std::unordered_map<std::string, int> faceKeys;

  for (std::size_t t = 0; t < triangleCount; ++t) {
    const std::uint32_t a = indices[t * 3], b = indices[t * 3 + 1], c = indices[t * 3 + 2];
    const double ax = positions[a * 3], ay = positions[a * 3 + 1], az = positions[a * 3 + 2];
    const double bx = positions[b * 3], by = positions[b * 3 + 1], bz = positions[b * 3 + 2];
    const double cx = positions[c * 3], cy = positions[c * 3 + 1], cz = positions[c * 3 + 2];
    const double abx = bx - ax, aby = by - ay, abz = bz - az;
    const double acx = cx - ax, acy = cy - ay, acz = cz - az;
    const double nx = aby * acz - abz * acy, ny = abz * acx - abx * acz, nz = abx * acy - aby * acx;
    const double area = jsHypot3(nx, ny, nz) / 2;
    areas[t] = area;
    totalArea += area;
    signedVolume6 += ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx);

    const std::int32_t wa = weldId[a], wb = weldId[b], wc = weldId[c];
    std::array<std::int32_t, 3> sorted{wa, wb, wc};
    std::sort(sorted.begin(), sorted.end());
    ++faceKeys[std::to_string(sorted[0]) + ":" + std::to_string(sorted[1]) + ":" + std::to_string(sorted[2])];

    const std::pair<std::int32_t, std::int32_t> corners[3] = {{wa, wb}, {wb, wc}, {wc, wa}};
    for (const auto& [u, v] : corners) {
      if (u == v) continue;
      const std::uint64_t lo = static_cast<std::uint32_t>(std::min(u, v)), hi = static_cast<std::uint32_t>(std::max(u, v));
      EdgeEntry& e = edges[(lo << 32) | hi];
      ++e.count;
      e.directed.emplace_back(u, v);
      e.triangles.push_back(static_cast<int>(t));
    }
  }

  const double meanArea = totalArea / static_cast<double>(triangleCount);
  const double degenerateThreshold = meanArea * 1e-6;
  int degenerate = 0;
  for (double a : areas) if (a <= degenerateThreshold) ++degenerate;
  if (degenerate > 0) {
    r.issues.push_back({"degenerate_triangle",
                        static_cast<double>(degenerate) / static_cast<double>(triangleCount) > 0.05 ? "error" : "warning",
                        std::to_string(degenerate) + " degenerate/zero-area triangle(s) out of " + std::to_string(triangleCount) + ".",
                        degenerate});
  }

  int duplicates = 0;
  for (const auto& [key, count] : faceKeys) if (count > 1) duplicates += count - 1;
  if (duplicates > 0) {
    r.issues.push_back({"duplicate_face", "warning",
                        std::to_string(duplicates) + " duplicate/overlapping face(s) share the same three vertices as another face.",
                        duplicates});
  }

  int open = 0, nonManifold = 0, inconsistent = 0;
  UnionFind uf(triangleCount);
  for (const auto& [key, e] : edges) {
    if (e.count == 1) { ++open; continue; }
    if (e.count > 2) {
      ++nonManifold;
      for (std::size_t i = 1; i < e.triangles.size(); ++i) uf.unite(e.triangles[0], e.triangles[i]);
      continue;
    }
    uf.unite(e.triangles[0], e.triangles[1]);
    if (e.directed[0] == e.directed[1]) ++inconsistent;
  }
  if (open > 0) {
    r.issues.push_back({"open_boundary_edge", "error",
                        std::to_string(open) + " boundary edge(s) used by only one triangle: the surface is not closed.", open});
  }
  if (nonManifold > 0) {
    r.issues.push_back({"non_manifold_edge", "error",
                        std::to_string(nonManifold) + " non-manifold edge(s) shared by more than two triangles.", nonManifold});
  }
  if (inconsistent > 0) {
    r.issues.push_back({"inconsistent_winding", "error",
                        std::to_string(inconsistent) + " edge(s) whose two triangles share the same winding direction (a flipped face).",
                        inconsistent});
  }

  std::unordered_set<std::int32_t> roots;
  for (std::size_t t = 0; t < triangleCount; ++t) roots.insert(uf.find(static_cast<std::int32_t>(t)));
  r.componentCount = static_cast<int>(roots.size());
  if (r.componentCount > 1) {
    r.issues.push_back({"disconnected_component", "warning",
                        std::to_string(r.componentCount) + " disconnected surface components; Master Mold plans one continuous solid.",
                        r.componentCount});
  }

  r.volumeMm3 = signedVolume6 / 6;
  const double scale = std::pow(std::max(1e-6, std::cbrt(totalArea)), 3);
  if (!std::isfinite(r.volumeMm3) || r.volumeMm3 <= scale * 1e-9) {
    r.issues.push_back({"invalid_volume", "error",
                        "computed enclosed volume (" + toFixed4(r.volumeMm3) +
                            " mm^3) is not a valid positive solid -- the mesh may be open, inverted, or degenerate.",
                        1});
  }

  // Self-intersection: every pair of triangles whose boxes overlap is tested; mesh neighbours (sharing a welded vertex or edge) only for what lies beyond
  // what they share (adjacentTrianglesOverlap). Candidate pairs come from a uniform
  // grid over the triangle boxes (a pair is tested once, in the cell holding the low corner of the overlap of its boxes), so a 250,000-triangle model costs
  // about as many tests as it has triangles. Triangles that lie in each other's plane to within the float32 resolution of the coordinates are judged by their
  // overlap in that plane (see trianglesIntersect). The work is bounded: past the pair-test budget the pass stops and the mesh is not accepted.
  {
    double planeTolerance = 0;  // exact test when the bounds are too degenerate for a tolerance policy
    try { planeTolerance = buildGeometryTolerancePolicy(bounds, 0).containmentToleranceMm; } catch (const std::invalid_argument&) {}
    using Box = AlignedBox;
    std::vector<Box> boxes(triangleCount);
    std::vector<IntersectTriangle> tris(triangleCount);
    double meanExtent = 0;
    for (std::size_t t = 0; t < triangleCount; ++t) {
      TriVec v[3];
      for (int c = 0; c < 3; ++c) {
        const std::size_t i = indices[t * 3 + static_cast<std::size_t>(c)];
        v[c] = {positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]};
      }
      tris[t] = {v[0], v[1], v[2]};
      for (int a = 0; a < 3; ++a) {
        const double values[3] = {a == 0 ? v[0].x : a == 1 ? v[0].y : v[0].z, a == 0 ? v[1].x : a == 1 ? v[1].y : v[1].z,
                                  a == 0 ? v[2].x : a == 1 ? v[2].y : v[2].z};
        boxes[t].lo[a] = std::min({values[0], values[1], values[2]}) - 1e-6;
        boxes[t].hi[a] = std::max({values[0], values[1], values[2]}) + 1e-6;
        meanExtent += (boxes[t].hi[a] - boxes[t].lo[a]) / 3.0;
      }
    }
    meanExtent /= static_cast<double>(triangleCount);
    const double cell = std::max(meanExtent * 2.0, 1e-6);
    const double ox = bounds.min.x, oy = bounds.min.y, oz = bounds.min.z;
    const auto cellOf = [&](double v, double origin) { return static_cast<std::int64_t>(std::floor((v - origin) / cell)); };
    const auto keyOf = [](std::int64_t x, std::int64_t y, std::int64_t z) {
      return (static_cast<std::uint64_t>(x & 0x1FFFFF) << 42) | (static_cast<std::uint64_t>(y & 0x1FFFFF) << 21) | static_cast<std::uint64_t>(z & 0x1FFFFF);
    };
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid;
    grid.reserve(triangleCount * 2);
    std::vector<std::uint32_t> large;  // triangles spanning thousands of cells (a big flat face): looked up in a box tree instead of being entered in the grid
    for (std::size_t t = 0; t < triangleCount; ++t) {
      const Box& b = boxes[t];
      const std::int64_t span = (cellOf(b.hi[0], ox) - cellOf(b.lo[0], ox) + 1) * (cellOf(b.hi[1], oy) - cellOf(b.lo[1], oy) + 1) * (cellOf(b.hi[2], oz) - cellOf(b.lo[2], oz) + 1);
      if (span > 2048) { large.push_back(static_cast<std::uint32_t>(t)); continue; }
      for (std::int64_t x = cellOf(b.lo[0], ox); x <= cellOf(b.hi[0], ox); ++x)
        for (std::int64_t y = cellOf(b.lo[1], oy); y <= cellOf(b.hi[1], oy); ++y)
          for (std::int64_t z = cellOf(b.lo[2], oz); z <= cellOf(b.hi[2], oz); ++z) grid[keyOf(x, y, z)].push_back(static_cast<std::uint32_t>(t));
    }
    std::vector<bool> offending(triangleCount, false), touching(triangleCount, false);
    std::uint64_t tests = 0;
    bool limited = false;
    // A triangle that the weld collapsed (two corners in one) has no inside for a neighbour to overlap.
    const auto collapsed = [&](std::size_t t) {
      const std::int32_t u = weldId[indices[t * 3]], v = weldId[indices[t * 3 + 1]], w = weldId[indices[t * 3 + 2]];
      return u == v || v == w || w == u;
    };
    const auto testPair = [&](std::size_t a, std::size_t b) {
      if (++tests > pairTestBudget) { limited = true; return; }
      unsigned sharedA = 0, sharedB = 0;
      for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
          if (weldId[indices[a * 3 + i]] == weldId[indices[b * 3 + j]]) { sharedA |= 1u << i; sharedB |= 1u << j; }
      if (sharedA != 0) {
        if (!collapsed(a) && !collapsed(b) && adjacentTrianglesOverlap(tris[a], tris[b], sharedA, sharedB, planeTolerance)) offending[a] = offending[b] = true;
        return;
      }
      const TriangleContact contact = classifyTriangleContact(tris[a], tris[b], planeTolerance);
      if (contact == TriangleContact::Cross || contact == TriangleContact::Coplanar) { offending[a] = true; offending[b] = true; }
      else if (contact == TriangleContact::Touch) { touching[a] = true; touching[b] = true; }
    };
    for (const auto& [key, members] : grid) {
      if (limited) break;
      for (std::size_t i = 0; i < members.size() && !limited; ++i) {
        const Box& ba = boxes[members[i]];
        for (std::size_t j = i + 1; j < members.size(); ++j) {
          const Box& bb = boxes[members[j]];
          if (bb.lo[0] > ba.hi[0] || ba.lo[0] > bb.hi[0] || bb.lo[1] > ba.hi[1] || ba.lo[1] > bb.hi[1] || bb.lo[2] > ba.hi[2] || ba.lo[2] > bb.hi[2]) continue;
          // Test the pair only in the cell that holds the low corner of the overlap of its boxes.
          if (keyOf(cellOf(std::max(ba.lo[0], bb.lo[0]), ox), cellOf(std::max(ba.lo[1], bb.lo[1]), oy), cellOf(std::max(ba.lo[2], bb.lo[2]), oz)) != key) continue;
          testPair(members[i], members[j]);
          if (limited) break;
        }
      }
    }
    if (!large.empty() && !limited) {
      const TriangleTree<float> tree(positions.data(), indices.data(), triangleCount);
      for (const std::uint32_t big : large) {
        if (limited) break;
        tree.queryBox(boxes[big], [&](std::uint32_t other) {
          if (other == big || (other < big && std::binary_search(large.begin(), large.end(), other))) return true;  // a pair of large triangles once
          testPair(big, other);
          return !limited;
        });
      }
    }
    r.selfIntersectionChecked = !limited;
    const int count = static_cast<int>(std::count(offending.begin(), offending.end(), true));
    if (count > 0) {
      // Say where: the box around every offending triangle and the centre of the first few, so the part can be inspected there.
      double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
      std::string first;
      int listed = 0;
      for (std::size_t t = 0; t < triangleCount; ++t) {
        if (!offending[t]) continue;
        for (int a = 0; a < 3; ++a) {
          lo[a] = std::min(lo[a], boxes[t].lo[a]);
          hi[a] = std::max(hi[a], boxes[t].hi[a]);
        }
        if (listed < 3) {
          char buf[96];
          std::snprintf(buf, sizeof buf, "%s(%.2f, %.2f, %.2f)", listed ? ", " : "", 0.5 * (boxes[t].lo[0] + boxes[t].hi[0]), 0.5 * (boxes[t].lo[1] + boxes[t].hi[1]), 0.5 * (boxes[t].lo[2] + boxes[t].hi[2]));
          first += buf;
          ++listed;
        }
      }
      char box[160];
      std::snprintf(box, sizeof box, " They lie within x %.2f..%.2f, y %.2f..%.2f, z %.2f..%.2f mm; the first are near %s.", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], first.c_str());
      r.issues.push_back({"self_intersection", "error",
                          std::to_string(count) + " triangle(s) intersect non-adjacent geometry elsewhere on the same surface (the model is probably several bodies overlapping, such as a part built from separate pieces)." + box, count, Bounds3{{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}}});
    }
    {
      const int touches = static_cast<int>(std::count(touching.begin(), touching.end(), true));
      // A pair is "resting on" the other, not "passing through" it, when its corners are within the coordinates' resolution times the triangle's lever of the other's plane. Where that
      // resolution is a good part of the triangles' own size (a model 0.5 mm across, 1.5 m from the origin, rounded at 0.5 per cent of a triangle edge) every crossing falls inside it:
      // the pass then sees nothing but touches, and "no volume is enclosed twice" cannot be told from a vertex pushed through the surface. That is an unfinished check, not a verdict.
      // The second way to be unresolved: two sheets lying on each other only count when their overlap is a square of a thousand resolutions or more (the floor of significantCoplanarOverlap),
      // and a model less than four thousand resolutions across has no such square: a box overlapping another, whose faces only touch along edges and lie on each other, is all "insignificant".
      const double modelExtent = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z});
      const bool unresolved = touches > 0 && count == 0 && (planeTolerance > kPreflightResolutionShareOfTriangle * meanExtent || 4000 * planeTolerance > modelExtent);
      if (unresolved) {
        char shares[64];
        std::snprintf(shares, sizeof shares, "%.2g", 100 * planeTolerance / meanExtent);
        r.issues.push_back({"self_intersection_check_limited", "error",
                            std::to_string(touches) + " triangle(s) rest on others, and the coordinates are known to about " + std::to_string(planeTolerance) + " mm, " + shares + " % of a typical triangle (" + std::to_string(meanExtent) +
                                " mm), too coarse to tell a crossing from a touch: the part is not verified to be free of self-intersections.", touches});
        r.selfIntersectionChecked = false;
      }
      if (touches > 0 && count == 0 && !unresolved)
        r.issues.push_back({"surface_contact", "warning",
                            std::to_string(touches) + " triangle(s) rest on other triangles of the same surface without passing through them (an edge or corner touching a face, usually where separately built parts meet). No volume is enclosed twice, so the part is used as it is.", touches});
    }
    if (limited) {
      r.issues.push_back({"self_intersection_check_limited", "error",
                          "the self-intersection check stopped after " + std::to_string(pairTestBudget) + " triangle-pair tests without reaching every pair, so the part is not verified to be free of self-intersections.", 1});
    }
  }

  bool hasError = false, hasWarning = false;
  for (const auto& i : r.issues) (i.severity == "error" ? hasError : hasWarning) = true;
  r.status = hasError ? "invalid-for-master-mold" : hasWarning ? "repairable-warning" : "valid";
  return r;
}

// --- planning mesh ------------------------------------------------------------------------------

double jsHypot3(double x, double y, double z) {
  const double values[3] = {std::fabs(x), std::fabs(y), std::fabs(z)};
  double max = 0;
  for (double v : values) {
    if (std::isinf(v)) return INFINITY;
    if (std::isnan(v)) return NAN;
    if (v > max) max = v;
  }
  if (max == 0) return 0;
  double sum = 0, compensation = 0;
  for (double v : values) {
    const double n = v / max;
    const double summand = n * n - compensation;
    const double preliminary = sum + summand;
    compensation = (preliminary - sum) - summand;
    sum = preliminary;
  }
  return std::sqrt(sum) * max;
}

std::optional<Point3> normalizeDirection(const Point3& v) {
  const double length = jsHypot3(v.x, v.y, v.z);
  if (length < 1e-9 || !std::isfinite(length)) return std::nullopt;
  return Point3{v.x / length, v.y / length, v.z / length};
}

namespace {
Point3 canonicalDirection(const Point3& v) {
  const double ax = std::fabs(v.x), ay = std::fabs(v.y), az = std::fabs(v.z);
  const bool flip = ax >= ay && ax >= az ? v.x < 0 : ay >= az ? v.y < 0 : v.z < 0;
  return flip ? Point3{-v.x, -v.y, -v.z} : v;
}

double jsSign(double v) { return v > 0 ? 1 : v < 0 ? -1 : v; }
}  // namespace

std::vector<Point3> principalAxesOfCovariance(const std::array<double, 9>& cov) {
  using Mat = std::array<std::array<double, 3>, 3>;
  Mat a{{{cov[0], cov[1], cov[2]}, {cov[3], cov[4], cov[5]}, {cov[6], cov[7], cov[8]}}};
  Mat v{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
  const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
  for (int sweep = 0; sweep < 32; ++sweep) {
    const double off = std::fabs(a[0][1]) + std::fabs(a[0][2]) + std::fabs(a[1][2]);
    if (off < 1e-12) break;
    for (const auto& pq : pairs) {
      const int p = pq[0], q = pq[1];
      const double apq = a[p][q];
      if (std::fabs(apq) < 1e-14) continue;
      const double theta = (a[q][q] - a[p][p]) / (2 * apq);
      const double t = jsSign(theta == 0 ? 1 : theta) / (std::fabs(theta) + std::sqrt(theta * theta + 1));
      const double c = 1 / std::sqrt(t * t + 1);
      const double s = t * c;
      Mat next = a;
      next[p][p] = a[p][p] - t * apq;
      next[q][q] = a[q][q] + t * apq;
      next[p][q] = 0;
      next[q][p] = 0;
      for (int i = 0; i < 3; ++i) {
        if (i != p && i != q) {
          next[p][i] = c * a[p][i] - s * a[q][i];
          next[i][p] = next[p][i];
          next[q][i] = s * a[p][i] + c * a[q][i];
          next[i][q] = next[q][i];
        }
      }
      a = next;
      Mat nv = v;
      for (int i = 0; i < 3; ++i) {
        nv[i][p] = c * v[i][p] - s * v[i][q];
        nv[i][q] = s * v[i][p] + c * v[i][q];
      }
      v = nv;
    }
  }
  struct Eigen { double value; Point3 axis; };
  std::vector<Eigen> eigen;
  for (int i = 0; i < 3; ++i) eigen.push_back({a[i][i], {v[0][i], v[1][i], v[2][i]}});
  std::stable_sort(eigen.begin(), eigen.end(), [](const Eigen& x, const Eigen& y) { return y.value < x.value; });
  std::vector<Point3> axes;
  for (const Eigen& e : eigen) axes.push_back(canonicalDirection(normalizeDirection(e.axis).value_or(Point3{1, 0, 0})));
  return axes;
}

}  // namespace craft
