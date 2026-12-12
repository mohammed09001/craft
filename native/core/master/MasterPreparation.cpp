#include "master/MasterPreparation.h"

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
#include <set>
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

// The output of a Boolean on a model that was turned (or lies far out) has slivers: faces that were nearly in one plane in the input meet in triangles thinner than the preflight's weld
// distance, which then reads them as degenerate or as an edge used four times. Our own output is ours to clean: vertices within that weld distance are one vertex, and the
// triangles that collapse to a line or a point go. (Nothing of the input's own is touched: this is only applied to what a union has just made.)
MeshPayload weldedWithoutCollapsedTriangles(const MeshPayload& in) {
  const std::size_t vertexCount = in.positions.size() / 3;
  std::vector<float> narrow(in.positions.begin(), in.positions.end());
  const std::vector<std::int32_t> weld = weldedVertexIds(narrow, vertexCount, weldToleranceMmFor(boundsOfPositions(narrow, vertexCount)));
  std::map<std::int32_t, std::uint32_t> first;
  std::vector<std::uint32_t> remap(vertexCount);
  MeshPayload out;
  for (std::size_t v = 0; v < vertexCount; ++v) {
    const auto it = first.find(weld[v]);
    if (it == first.end()) {
      first[weld[v]] = remap[v] = static_cast<std::uint32_t>(out.positions.size() / 3);
      out.positions.insert(out.positions.end(), {in.positions[3 * v], in.positions[3 * v + 1], in.positions[3 * v + 2]});
    } else {
      remap[v] = it->second;
    }
  }
  for (std::size_t t = 0; t < in.indices.size() / 3; ++t) {
    const std::uint32_t a = remap[in.indices[3 * t]], b = remap[in.indices[3 * t + 1]], c = remap[in.indices[3 * t + 2]];
    if (a != b && b != c && a != c) out.indices.insert(out.indices.end(), {a, b, c});
  }
  return out;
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
    const MeshPayload out = weldedWithoutCollapsedTriangles(engine.meshFromSolid(merged, {}, "master-merge-overlapping-bodies"));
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
double latticeCells(const Bounds3& b, double edge) {
  return std::ceil((b.max.x - b.min.x + 4 * edge) / edge + 1) * std::ceil((b.max.y - b.min.y + 4 * edge) / edge + 1) * std::ceil((b.max.z - b.min.z + 4 * edge) / edge + 1);
}

RepairLattice chooseRepairLattice(const Bounds3& bounds, double budgetMm, double thinnestFeatureMm, double cellCap) {
  RepairLattice lattice;
  double wanted = kRepairLatticeShareOfBudget * budgetMm;
  std::string why = "from the error budget " + fmt(budgetMm) + " mm";
  if (thinnestFeatureMm > 0 && 0.5 * thinnestFeatureMm < wanted) {
    wanted = 0.5 * thinnestFeatureMm;
    why = "from the thinnest feature, " + fmt(thinnestFeatureMm) + " mm";
  }
  if (wanted < kRepairLatticeFloorMm) {
    wanted = kRepairLatticeFloorMm;
    why += ", raised to the floor";
  }
  lattice.edgeMm = wanted;
  lattice.cells = latticeCells(bounds, wanted);
  if (lattice.cells > cellCap) {
    double edge = wanted;
    while (latticeCells(bounds, edge) > cellCap) edge *= 1.02;
    lattice.edgeMm = edge;
    lattice.cells = latticeCells(bounds, edge);
    lattice.meetsBudget = false;
    why += "; that would take " + fmt(latticeCells(bounds, wanted)) + " cells, past the cap of " + fmt(cellCap) + ", so " + fmt(edge) + " mm is the finest the cap allows";
  }
  lattice.note = "cell edge " + fmt(lattice.edgeMm) + " mm (" + why + "), " + fmt(lattice.cells) + " cells";
  return lattice;
}

std::optional<MasterSeedSnapshot> remeshSkin(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks, double edge) {
  try {
    const MeshPayload payload = payloadOf(seed);
    Bounds3 b;
    const std::size_t vertexCount = seed.sourceMesh.positions.size() / 3;
    b = boundsOfPositions(seed.sourceMesh.positions, vertexCount);
    const double longest = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z});
    if (!(longest > 0) || !std::isfinite(longest) || !(edge > 0) || !std::isfinite(edge)) return std::nullopt;
    const SignedDistanceField field(payload, 1e-7);
    const double band = 4 * edge, level = -0.6 * edge, margin = 0.08 * edge;
    Bounds3 grid = b;
    grid.min = {b.min.x - 2 * edge, b.min.y - 2 * edge, b.min.z - 2 * edge};
    grid.max = {b.max.x + 2 * edge, b.max.y + 2 * edge, b.max.z + 2 * edge};
    const double samples = latticeCells(b, edge);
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

}  // namespace craft::planner

namespace craft {

using namespace planner;

SurfaceTopology surfaceTopology(const MeshPayload& mesh) {
  std::map<std::tuple<double, double, double>, std::uint32_t> ids;
  std::vector<std::uint32_t> weld(mesh.vertexCount());
  for (std::size_t v = 0; v < mesh.vertexCount(); ++v)
    weld[v] = ids.emplace(std::make_tuple(mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]), static_cast<std::uint32_t>(ids.size())).first->second;
  std::vector<std::uint32_t> parent(ids.size());
  std::iota(parent.begin(), parent.end(), 0u);
  const auto root = [&](std::uint32_t x) {
    while (parent[x] != x) x = parent[x] = parent[parent[x]];
    return x;
  };
  std::vector<char> used(ids.size(), 0);
  std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
  long long faces = 0;
  for (std::size_t t = 0; t < mesh.triangleCount(); ++t) {
    const std::uint32_t a = weld[mesh.indices[3 * t]], b = weld[mesh.indices[3 * t + 1]], c = weld[mesh.indices[3 * t + 2]];
    if (a == b || b == c || c == a) continue;
    ++faces;
    used[a] = used[b] = used[c] = 1;
    for (const auto& [u, v] : {std::pair{a, b}, std::pair{b, c}, std::pair{c, a}}) {
      edges.insert({std::min(u, v), std::max(u, v)});
      parent[root(u)] = root(v);
    }
  }
  SurfaceTopology out;
  long long vertices = 0;
  for (std::uint32_t v = 0; v < ids.size(); ++v) {
    if (!used[v]) continue;
    ++vertices;
    if (root(v) == v) ++out.bodies;
  }
  const long long euler = vertices - static_cast<long long>(edges.size()) + faces;
  out.holes = static_cast<int>((2 * out.bodies - euler) / 2);
  return out;
}

ThinFeatures findThinFeatures(const MeshPayload& part, double limitMm) {
  ThinFeatures out;
  const std::size_t count = part.triangleCount();
  std::vector<V3> normals(count);
  const auto corner = [&](std::size_t t, std::size_t k) {
    const std::size_t v = part.indices[3 * t + k];
    return V3{part.positions[3 * v], part.positions[3 * v + 1], part.positions[3 * v + 2]};
  };
  for (std::size_t t = 0; t < count; ++t) {
    const V3 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
    const V3 n = cross(sub(b, a), sub(c, a));
    normals[t] = norm(n) > 0 ? unit(n) : V3{0, 0, 0};
  }
  const TriangleTree<double> tree(part.positions.data(), part.indices.data(), count);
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
      tree.queryBox(reach, [&](std::uint32_t other) {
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

}  // namespace craft
