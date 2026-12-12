#include "master/MasterConstruction.h"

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
#include "master/MasterTolerances.h"
#include "master/MasterExportedRelease.h"
#include "master/MasterOrderedExact.h"
#include "master/MasterReadBack.h"
#include "master/MasterSplit.h"
#include "master/MeshRepair.h"
#include "master/MasterSweep.h"
#include "master/MasterSideCore.h"

namespace craft::planner {

/// Strict local maxima of the cavity ceiling: places where trapped air could collect other than at the inlet. "Strict" is by the input's own resolution: a vertex is a maximum
/// only when every neighbour is lower by more than `resolutionMm`. A face that is flat and turned, or far from the origin, has vertices that differ by the rounding of the
/// coordinates, and some of them are then "higher than all their neighbours" by a hair; each of those used to get a vent, through the mold at the middle of a flat face.
std::vector<V3> localCeilingMaxima(const MeshPayload& m, const V3& inletXY, double inletRadius, double resolutionMm) {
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
      if (pos[b][2] > pos[a][2] - resolutionMm) isMax[a] = 0;
      if (pos[a][2] > pos[b][2] - resolutionMm) isMax[b] = 0;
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

struct Geometry {
  std::string label;
  SolidPtr solid;
  MeshPayload mesh;
  MasterBodyFacts facts;
};

/// Whether a box standing on the print bed fits the build volume, as it is or turned a quarter turn about the vertical.
bool fitsPrintBed(double width, double depth, double height, const Point3& build) {
  return height <= build.z && ((width <= build.x && depth <= build.y) || (depth <= build.x && width <= build.y));
}

double workingWallFor(const MasterProcessProfile& profile, const Bounds3& b) {
  const double extent = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z});
  return profile.workingWallMm.value_or(std::clamp(0.15 * extent, 10.0, 25.0));
}

/// The largest connected piece of the difference between what the pieces reproduce (`recon`) and what they should (`reference`), both ways, with its box; 0 when the difference
/// as a whole (`xorVolume`) is below the bound and so can hold no piece above it. A piece that is a film (its mean thickness, twice its volume over its surface, is no more than
/// `filmMm`) is the rounding of the faces where two things meet, over a whole face, and is not a feature however much volume it adds up to; a pin, a hole or a lip is not thin.
/// The two differences are only taken when they might matter: on a 500,000-triangle plan they cost 20 s.
double largestMismatchMm3(IMeshGeometryEngine& engine, const SolidPtr& recon, const SolidPtr& reference, double xorVolume, double filmMm, Bounds3& where) {
  if (!(xorVolume > kLostFeatureMm3)) return 0;
  double largest = 0;
  for (const SolidPtr& difference : {engine.subtract(recon, reference), engine.subtract(reference, recon)}) {
    if (difference->isEmpty()) continue;
    for (const SolidPtr& body : engine.decompose(difference)) {
      const double v = body->isEmpty() ? 0.0 : std::fabs(body->volume());
      if (!(v > largest) || !(v > kLostFeatureMm3)) continue;
      const double surface = meshArea(exportMesh(engine, body, "Reproduction mismatch"));
      if (2 * v <= filmMm * surface) continue;
      largest = v;
      where = body->bounds();
    }
  }
  return largest;
}

/// A point near the top of the product and a radius such that the final-cast inlet channel's base disc lies wholly inside the product (see the comment where it is used).
struct Inlet { double x = 0, y = 0, baseZ = 0, radius = 0; };

std::optional<Inlet> findInlet(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, double apexZ, double extent, double sprueR, const MasterMoldEngineHooks& hooks) {
  std::optional<Inlet> inlet;
  // A cheap test before the Boolean: a disc wholly inside the product has its centre and rim inside it. Vertical rays over a tree of the triangles' footprints
  // answer that; a ray that grazes an edge proves nothing and lets the Boolean decide. This only ever skips positions the Boolean would refuse.
  const TriangleTree<double> tree(partMesh.positions.data(), partMesh.indices.data(), partMesh.triangleCount());
  const auto surelyOutside = [&](double x, double y, double z) {
    int above = 0;
    bool unsure = false;
    tree.queryBox({{x, y, z}, {x, y, kInf}}, [&](std::uint32_t t) {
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
      for (const double scaleR : kInletRadiusTries) {
        const double r = std::max(kInletSmallestRadiusMm, sprueR * scaleR);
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

/// A short edge that runs along the pull to within the input's own float32 resolution is made to run exactly along it: both ends get one x, y. On such an edge
/// rounding alone (of the stored coordinates, and again inside the kernel) can tilt a face past the sliding limit, and where that tilt opposes the motion (the
/// vertical facets of a ring far from the origin) the release check meets an overlap film thinner than the input can express, yet thicker than its contact
/// limit. An edge longer than `2 reach / slidingSine` cannot be tipped past the limit by that much and is left alone: straightening a large face even this
/// little would only change the product. No vertex moves by more than `reachMm`: a connected run of such edges that could not be straightened within that is
/// left as it is. Returns the number of vertices moved.
int straightenPullParallelEdges(MeshPayload& m, double reachMm, double slidingSine) {
  const std::size_t n = m.vertexCount();
  std::vector<std::uint32_t> parent(n);
  std::iota(parent.begin(), parent.end(), 0u);
  const auto find = [&](std::uint32_t v) {
    while (parent[v] != v) v = parent[v] = parent[parent[v]];
    return v;
  };
  const double longest = 2 * reachMm / slidingSine;
  for (std::size_t t = 0; t < m.triangleCount(); ++t)
    for (int k = 0; k < 3; ++k) {
      const std::uint32_t a = m.indices[3 * t + static_cast<std::size_t>(k)], b = m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)];
      const double dx = m.positions[3 * a] - m.positions[3 * b], dy = m.positions[3 * a + 1] - m.positions[3 * b + 1], dz = m.positions[3 * a + 2] - m.positions[3 * b + 2];
      // And long against the resolution, so that its direction means something.
      if (std::hypot(dx, dy) <= 2 * reachMm && std::fabs(dz) >= 100 * reachMm && std::fabs(dz) <= longest) parent[find(a)] = find(b);
    }
  struct Run { double x = 0, y = 0; int count = 0; bool fits = true; };
  std::vector<Run> runs(n);
  for (std::uint32_t v = 0; v < n; ++v) {
    Run& r = runs[find(v)];
    r.x += m.positions[3 * v];
    r.y += m.positions[3 * v + 1];
    ++r.count;
  }
  for (Run& r : runs)
    if (r.count > 0) { r.x /= r.count; r.y /= r.count; }
  for (std::uint32_t v = 0; v < n; ++v) {
    Run& r = runs[find(v)];
    if (std::hypot(m.positions[3 * v] - r.x, m.positions[3 * v + 1] - r.y) > reachMm) r.fits = false;
  }
  int moved = 0;
  for (std::uint32_t v = 0; v < n; ++v) {
    const Run& r = runs[find(v)];
    if (r.count < 2 || !r.fits || (m.positions[3 * v] == r.x && m.positions[3 * v + 1] == r.y)) continue;
    m.positions[3 * v] = r.x;
    m.positions[3 * v + 1] = r.y;
    ++moved;
  }
  return moved;
}

/// Builds, inverts and verifies one candidate. Never throws except for cancellation.
BuildResult buildCandidateUnguarded(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const Candidate& cand, double toleranceMm, double reachMm,
                                    const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult result;
  try {
    const Frame frame = frameForAxis(cand.axis);
    MeshPayload pullMesh = rotatedMesh(seed.sourceMesh.positions, seed.sourceMesh.indices, frame);
    const int straightened = cand.straighten ? straightenPullParallelEdges(pullMesh, reachMm, profile.slidingSine) : 0;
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
    const double sprueR = profile.sprueRadiusMm.value_or(std::clamp(kInletRadiusShareOfExtent * extent, kInletRadiusMinMm, kInletRadiusMaxMm));
    const double keyR = profile.keyRadiusMm, keyH = profile.keyHeightMm, clr = profile.keyClearanceMm;
    if (wall < 2 * (keyR + clr) + 2) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the working-mold margin is too small for the registration keys.", {}, "registration_keys")};

    // The checks that need only the product, the axis and the profile are made before anything is cut: a candidate refused here costs none of the Booleans below. Each is the check it always was
    // (exact, not an estimate), only earlier, so the same candidates are refused for the same reasons.
    const double taper = std::tan(std::clamp(profile.keyDraftDeg, 0.0, 15.0) * kPi / 180.0);  // keys and sockets taper toward the tip by the draft angle
    if (!(keyR - (keyH + clr) * taper > 0.5))
      return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the registration keys are too tall for their draft angle and radius.", {}, "registration_keys")};

    // ---- working halves, pull frame (+Z is half A's pull) ----
    throwIfCancelled(hooks);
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

    // Final-cast inlet, found before the halves are cut (it depends on the product and the axis alone, and a candidate with none is refused here): a vertical channel from just under the highest level of the part up through the top of half A.
    const MeshPayload partMesh = exportMesh(engine, part, "Mesh export");
    double apexZ = -kInf;
    for (std::size_t i = 0; i < partMesh.vertexCount(); ++i) apexZ = std::max(apexZ, partMesh.positions[3 * i + 2]);
    // The channel's base disc must lie wholly inside the product. Then everything directly below any point of the channel is product or channel, so the
    // channel can never form a blind pocket that catches half A as it lifts (the master's inlet post would otherwise have an underside).
    std::optional<Inlet> inlet = findInlet(engine, part, partMesh, apexZ, extent, sprueR, hooks);
    if (!inlet) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "no point near the top of the product can hold a final-cast inlet channel whose base lies wholly inside the product.", {}, "no_inlet")};
    const double ax = inlet->x, ay = inlet->y, sprueRActual = inlet->radius;
    const SolidPtr sprue = engine.cylinder(sprueRActual, env.max.z - inlet->baseZ + 1.0, 32, {0, 0, 1}, {ax, ay, inlet->baseZ});
    emit("building_working_halves", "building the two working-mold halves");

    // A face of the product that lies ON the seam (the end face of a tapered body, the flat bottom or rim of a cup) is the one case where the Boolean kernel
    // cannot open the cavity: a half minus a part whose face is tangent to the half's own face leaves a zero-thickness membrane over the footprint (the half
    // then has an enclosed void or pinched edges, and its master comes out as two bodies). Such faces are therefore extended through the seam, away from the
    // part, by one wall: the solid that is subtracted then crosses the seam transversally, which the kernel resolves exactly. A part above the seam (faces on it
    // look down) is extended downward for the upper half, one below it (faces look up) upward for the lower. The seam never passes a face on that side, so the
    // extension takes no mold from the half it is subtracted from.
    const auto extendedPart = [&](const std::function<bool(const V3&)>& onSeam, bool lookingDown) {
      std::vector<std::array<V3, 3>> faces;
      for (std::size_t t = 0; t < pullMesh.triangleCount(); ++t) {
        V3 p[3];
        for (int k = 0; k < 3; ++k) {
          const std::size_t vi = pullMesh.indices[3 * t + static_cast<std::size_t>(k)];
          p[k] = {pullMesh.positions[3 * vi], pullMesh.positions[3 * vi + 1], pullMesh.positions[3 * vi + 2]};
        }
        const double nz = cross(sub(p[1], p[0]), sub(p[2], p[0]))[2];
        if (nz == 0 || (nz < 0) != lookingDown || !(onSeam(p[0]) || onSeam(p[1]) || onSeam(p[2]))) continue;
        // Only a face square to the pull can lie on the seam over an area.
        if (std::max({p[0][2], p[1][2], p[2][2]}) - std::min({p[0][2], p[1][2], p[2][2]}) > reachMm) continue;
        if (!curved && !(onSeam(p[0]) && onSeam(p[1]) && onSeam(p[2]))) continue;
        faces.push_back({p[0], p[1], p[2]});
      }
      // The faces that share an edge are one patch of the seam, and each patch is extended as ONE solid (an import and a place in the union for each patch, not for each triangle: the end
      // face of a tapered body is fifty of them): the same solid as the union of the separate prisms, without the walls between them for the union to dissolve.
      std::vector<SolidPtr> extension;
      for (const MeshPayload& prism : patchPrismMeshes(faces, {0, 0, lookingDown ? -wall : wall})) extension.push_back(engine.solidFromMesh(prism, toleranceMm, "Seam extension"));
      if (extension.empty()) return part;
      extension.push_back(part);
      return engine.unionOf(extension);
    };

    // The mold block's outer sides are drafted: each half is narrowest at the parting face, which stands on its master's floor, and widens toward the open top, so
    // the cured half draws out. Both halves are drawn in by the same amount at the seam (the taller one gets the declared angle, the other more), never so far
    // that a registration key loses its room; the envelope itself, and with it the masters' outer size, is unchanged.
    // Flat seams only: drafting a curved seam's block was tried and produced halves that overlapped the product or their master while every planner check passed.
    const double keyRoom = 2 * (keyR + clr) + 2;
    const double sideInset = curved ? 0.0 : std::min(std::tan(std::clamp(profile.sideDraftDeg, 0.0, 10.0) * kPi / 180.0) * std::max(env.max.z - hLo, hHi - env.min.z), std::max(0.0, wall - keyRoom));
    // A block over the envelope's footprint through the (height, inset) rings, lowest first.
    const auto drafted = [&](const std::vector<std::pair<double, double>>& rings) {
      MeshPayload m;
      std::vector<std::pair<double, double>> distinct;
      for (const auto& r : rings)
        if (distinct.empty() || r.first > distinct.back().first + 1e-9) distinct.push_back(r);
      for (const auto& [z, in] : distinct)
        m.positions.insert(m.positions.end(), {env.min.x + in, env.min.y + in, z, env.max.x - in, env.min.y + in, z, env.max.x - in, env.max.y - in, z, env.min.x + in, env.max.y - in, z});
      const std::uint32_t top = static_cast<std::uint32_t>(distinct.size() - 1) * 4;
      m.indices = {0, 2, 1, 0, 3, 2, top, top + 1, top + 2, top, top + 2, top + 3};
      for (std::uint32_t l = 0; l + 1 < distinct.size(); ++l)
        for (std::uint32_t i = 0; i < 4; ++i) {
          const std::uint32_t a = l * 4 + i, b = l * 4 + (i + 1) % 4;
          m.indices.insert(m.indices.end(), {a, b, b + 4, a, b + 4, a + 4});
        }
      return engine.solidFromMesh(m, toleranceMm, "Drafted mold block");
    };

    SolidPtr wa, wb;
    double domainsMm3 = 0;  // the volume of the two domains of the envelope together (D_A + D_B), by what they are made of
    if (!curved) {
      const SolidPtr halfBoxA = sideInset > 0 ? drafted({{c, sideInset}, {env.max.z, 0}}) : engine.box(boundsFromCorners(env.min.x, env.min.y, c, env.max.x, env.max.y, env.max.z));
      const SolidPtr halfBoxB = sideInset > 0 ? drafted({{env.min.z, 0}, {c, sideInset}}) : engine.box(boundsFromCorners(env.min.x, env.min.y, env.min.z, env.max.x, env.max.y, c));
      const auto onPlane = [&](const V3& p) { return p[2] == c; };
      domainsMm3 = halfBoxA->volume() + halfBoxB->volume();
      wa = engine.subtract(halfBoxA, extendedPart(onPlane, true));
      wb = engine.subtract(halfBoxB, extendedPart(onPlane, false));
    } else {
      // Everything under the height field, one millimetre wider and deeper than the envelope so no face of it lies on a face of the envelope.
      const HeightField& field = *cand.field;
      if (field.x0 > env.min.x - 0.5 || field.y0 > env.min.y - 0.5 || field.xAt(field.nx) < env.max.x + 0.5 || field.yAt(field.ny) < env.max.y + 0.5)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the seam height field does not cover the working-mold envelope.", {}, "seam_field")};
      const SolidPtr below = engine.solidFromMesh(heightFieldBody(field, env.min.z - 1.0), toleranceMm, "Seam body");
      const SolidPtr underSeam = engine.intersect(below, envBox);
      // (An adaptive seam may cut slightly into the product, so its faces are not extended.)
      const auto onField = [&](const V3& p) {
        if (field.adaptive) return false;
        const auto [lowest, highest] = heightRange(field, p[0], p[1], 0.0);
        return p[2] >= lowest - kSeamTouchMm && p[2] <= highest + kSeamTouchMm;
      };
      domainsMm3 = envBox->volume();  // D_B = the body under the seam, D_A = the envelope without it: together the envelope
      wb = engine.subtract(underSeam, extendedPart(onField, false));
      wa = engine.subtract(engine.subtract(envBox, underSeam), extendedPart(onField, true));
    }


    // Air vents: a narrow channel through half A over each other high point of the cavity, highest first. As for the inlet, the base disc lies wholly inside the
    // product, so everything under the channel is product or channel and it can hold no hook; and nothing of the product may lie above the point, so the
    // channel runs through mold only. A point too sharp or narrow for the disc is left unvented and reported.
    std::vector<V3> highPoints = localCeilingMaxima(partMesh, {ax, ay, 0}, sprueRActual, reachMm);
    std::stable_sort(highPoints.begin(), highPoints.end(), [](const V3& a, const V3& b) { return a[2] > b[2]; });
    std::vector<SolidPtr> vents;
    std::vector<V3> vented;
    int unvented = 0;
    // None on an adaptive (thin-column) seam: those halves are fragile for the kernel, and one more subtraction left a knife-edge lens looping in a release sweep.
    const double ventR = curved && cand.field->adaptive ? 0.0 : profile.ventRadiusMm;
    for (const V3& top : highPoints) {
      if (!(ventR > 0) || static_cast<int>(vents.size()) >= profile.maxVents) {
        ++unvented;
        continue;
      }
      throwIfCancelled(hooks);
      if (std::hypot(top[0] - ax, top[1] - ay) <= sprueRActual + ventR + 1.0) continue;  // the inlet is within a millimetre: it serves this point
      if (std::any_of(vented.begin(), vented.end(), [&](const V3& v) { return std::hypot(top[0] - v[0], top[1] - v[1]) <= 4 * ventR; })) continue;  // served by that vent
      bool placed = false;
      const SolidPtr above = engine.cylinder(ventR, env.max.z - top[2] + 1.0, 16, {0, 0, 1}, {top[0], top[1], top[2] + 1e-3});
      if (engine.intersect(above, part)->isEmpty()) {
        for (const double depth : {0.5, 1.0, 2.0, 4.0}) {
          const double baseZ = top[2] - depth * ventR;
          const SolidPtr slab = engine.cylinder(ventR, 0.2, 16, {0, 0, 1}, {top[0], top[1], baseZ});
          const SolidPtr inside = engine.intersect(slab, part);
          if (inside->isEmpty() || inside->volume() < 0.999 * slab->volume()) continue;
          vents.push_back(engine.cylinder(ventR, env.max.z - baseZ + 1.0, 16, {0, 0, 1}, {top[0], top[1], baseZ}));
          vented.push_back(top);
          placed = true;
          break;
        }
      }
      if (!placed) ++unvented;
    }

    // Registration keys in the flange: A carries male keys 1 and 2 and the socket for 3; B carries the complements. Keys and sockets taper toward the tip
    // by the draft angle, with the same radial clearance at every depth.
    const double inset = (wall + sideInset) / 2;  // the middle of the flange as it is at the parting face
    const V3 keyXY[3] = {{env.min.x + inset, env.min.y + inset, 0}, {env.max.x - inset, env.min.y + inset, 0}, {env.min.x + inset, env.max.y - inset, 0}};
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
    for (const SolidPtr& vent : vents) wa = engine.subtract(wa, vent);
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

    // Step 061: the halves are W_i = D_i - (the product extended along the release) from two domains that together are the envelope, and that is checked before the halves are inverted:
    // what the envelope holds beyond the two halves (the cavity, the inlet and the vents) is at least the product, less the volume of the three keys that were added to the halves. A half that
    // holds part of the product, or two halves that overlap, leave less than that. This is a bound from volumes the halves already have; the Booleans of a pairwise test (the halves with each
    // other, each with the product) were tried and left out: forcing them before the keys and the inversion costs a dense curved plan enough kernel time to miss the sweep's 60 s guard
    // (`knife-edge lens, wavy underside #1`, 250 s to a plan, then a stall in each of five runs), so it is not a test the planner can afford on those.
    {
      const double productMm3 = part->volume();
      const double cavityMm3 = domainsMm3 - wa->volume() - wb->volume();
      const double keyMm3 = 3 * kPi * (keyR + clr) * (keyR + clr) * (keyH + clr + (curved ? keyZ[0].second - keyZ[0].first + keyZ[1].second - keyZ[1].first + keyZ[2].second - keyZ[2].first : 0.0) + 0.6);
      const double slack = std::max(kLostFeatureMm3, 1e-4 * productMm3);
      if (cavityMm3 < productMm3 - keyMm3 - slack)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                        "the halves are not complementary: what the envelope holds beyond them (" + fmt(cavityMm3) + " mm^3) is less than the product (" + fmt(productMm3) + " mm^3) by more than the keys explain (" + fmt(keyMm3) + " mm^3).", {}, "partition")};
    }

    int slivers = 0;
    double sliverVolume = 0;
    {
      // The Boolean leaves disconnected specks (down to 1e-9 mm^3, some of no volume: a sheet 0.1 mm across) of mold on the wrong side of the seam: where it passes within
      // the thin-column tolerance of a knife edge, and also where a model that was turned or lies far from the origin has faces that are only nearly in one plane. They are
      // not mold anyone could fill, so they are dropped, counted and reported; anything that is not a speck still fails the single-solid check.
      for (SolidPtr* half : {&wa, &wb}) {
        const MeshPayload before = exportMesh(engine, *half, "Working half");
        int dropped = 0;
        double droppedVolume = 0;
        const MeshPayload cleaned = withoutSlivers(before, kSeamSpeckMm3, dropped, droppedVolume);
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
      emit("verifying_release", chk.note + " [" + fmt(s.elapsedMs) + " ms; " + std::to_string(s.prisms) + " prisms in " + std::to_string(s.chunks) + " chunks on " + std::to_string(s.workers) + " thread(s), chunk ms min/median/max " + fmt(s.chunkMsMin) + "/" +
                                    fmt(s.chunkMsMedian) + "/" + fmt(s.chunkMsMax) + "; " + std::to_string(s.unions) + " unions, " + std::to_string(s.intersections) + " cuts, " + std::to_string(s.imports) + " imports; process private memory " + fmt(s.peakPrivateMiB) + " MiB at the most; opposing faces found in " + fmt(s.collectMs) + " ms; " + std::to_string(s.resolvedByQuery) + " faces resolved clear by the direct query" + (s.redoneChunks > 0 ? ", " + std::to_string(s.redoneChunks) + " chunk(s) redone in small groups after the time limit" : std::string()) + "]");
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

    // On an adaptive seam the sweeps forgive films up to the thin-column allowance, wherever and however many. So also move each part along its release and
    // measure what really overlaps there: a seam that cuts into the product by too much in total is not certified.
    if (thinFilm > 0) {
      throwIfCancelled(hooks);
      emit("verifying_release", "moving the halves and the product apart along the thin seam");
      const SolidPtr restOfA = engine.unionOf({wb, part}), restOfB = engine.unionOf({wa, part});
      const auto overlapOf = [&](const SolidPtr& moving, double dz, const SolidPtr& obstacle) {
        const SolidPtr o = engine.intersect(engine.translate(moving, 0, 0, dz), obstacle);
        return o->isEmpty() ? 0.0 : o->volume();
      };
      for (const double t : {0.05, 0.4, 1.0, 3.0, 10.0, 40.0}) {
        throwIfCancelled(hooks);
        const double worst = std::max({overlapOf(wa, t, restOfA), overlapOf(wb, -t, restOfB), overlapOf(part, t, wb)});
        if (worst >= kThinSeamMovedOverlapMm3)
          return {std::nullopt, failureOf(MasterOutcomeCode::UnresolvedVerification, MasterReleaseStage::WorkingMoldAssembly,
                                          "the seam cuts into the product along thin columns: after moving " + fmt(t) + " mm apart " + fmt(worst) + " mm^3 still overlaps (at most " +
                                              fmt(kThinSeamMovedOverlapMm3) + " mm^3 is certified).",
                                          {}, "thin_seam_overlap")};
      }
    }

    // ---- reproduction fidelity: the assembled halves must leave exactly the product plus the inlet ----
    throwIfCancelled(hooks);
    emit("finalizing", "measuring reproduction fidelity");
    const Bounds3 region = boundsFromCorners(pb.min.x - 1, pb.min.y - 1, pb.min.z - 1, pb.max.x + 1, pb.max.y + 1, pb.max.z + 1);
    const SolidPtr regionBox = engine.box(region);
    // Where the halves only touch, their union can keep a sheet of no volume on the seam, and the sampled distance would report that sheet's far corner as a
    // reproduction error of millimetres. Half A is pressed into half B by the input's own resolution for this measurement only.
    const SolidPtr assembled = engine.unionOf({engine.translate(wa, 0, 0, -2 * reachMm), wb});
    const SolidPtr recon = engine.intersect(engine.subtract(envBox, assembled), regionBox);
    std::vector<SolidPtr> expected{part, sprue};
    expected.insert(expected.end(), vents.begin(), vents.end());
    const SolidPtr reference = engine.intersect(engine.unionOf(expected), regionBox);
    // The mismatched volume is A + B - 2 (A and B together): one Boolean instead of the two differences, which took 20 s of a 500,000-triangle plan.
    const SolidPtr both = engine.intersect(recon, reference);
    const double volumeOfBoth = both->isEmpty() ? 0.0 : both->volume();
    const double xorVolume = std::max(0.0, (recon->isEmpty() ? 0.0 : recon->volume()) + (reference->isEmpty() ? 0.0 : reference->volume()) - 2 * volumeOfBoth);
    // A plan cannot reproduce a model better than the model's coordinates are known: far from the origin a float32 coordinate is rounded by more than the declared tolerance, and
    // the declared tolerance is then that resolution (and says so).
    plan.fidelity.toleranceMm = std::max(profile.fidelityToleranceMm, reachMm);
    plan.fidelity.meanDeviationMm = xorVolume / std::max(meshArea(partMesh), 1e-12);
    if (!recon->isEmpty() && !reference->isEmpty())
      plan.fidelity.sampledMaxDeviationMm = sampledSurfaceDeviationMm(exportMesh(engine, recon, "Fidelity reproduction"), exportMesh(engine, reference, "Fidelity reference"), kFidelitySamples);
    plan.fidelity.measured = true;
    plan.fidelity.method = "xor-volume-per-product-area (assembled halves vs product + inlet, excluding the flange keys)";
    {
      Bounds3 where;
      const double lost = largestMismatchMm3(engine, recon, reference, xorVolume, std::max(1e-3, 20 * reachMm), where);
      if (lost > kLostFeatureMm3) {
        MasterFailure f = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                    "the assembled halves do not reproduce the product: a connected stretch of " + fmt(lost) + " mm^3 is mold where the product has none, or open where it has material (a pin, a hole or a lip lost to this seam).", {}, "lost_feature");
        f.region = where;
        return {std::nullopt, f};
      }
    }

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
      if (i == 0)
        for (std::size_t k = 0; k < vents.size(); ++k) tool.ventFeatureIds.push_back("A:vent-post-" + std::to_string(k + 1));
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

    // ---- the plan's own meshes, read back: everything above was judged on the kernel's solids, but what is printed and used are these. Seen without this: a
    // half overlapping the product, and a cast half overlapping its master by 7 mm^3, on plans every check above had passed. ----
    // Curved seams only (owner decision): that is where both were seen, and comparing coincident surfaces cost half the planning time of a large flat-seam plan.
    if (curved) {
      throwIfCancelled(hooks);
      emit("verifying_release", "reading the exported halves and masters back");
      const auto refuse = [&](MasterReleaseStage stage, const std::string& what) {
        return BuildResult{std::nullopt, failureOf(MasterOutcomeCode::UnresolvedVerification, stage, what, {}, "exported_overlap")};
      };
      const MeshPayload productBack = mapMesh(partMesh, toModel);
      // The five overlaps, in the order they have always been judged (so the first refusal, and its words, are the same): each half with the product, each cast half with its master, the two halves.
      MeshPayload inPrint[2];
      double allowed[2];
      for (std::size_t i = 0; i < 2; ++i) {
        const MasterTool& tool = plan.masters[i];
        const std::array<double, 16>& t = tool.printFromModel;  // column-major
        inPrint[i] = mapMesh(plan.halves[i].mesh, [&](const V3& p) {
          return V3{t[0] * p[0] + t[4] * p[1] + t[8] * p[2] + t[12], t[1] * p[0] + t[5] * p[1] + t[9] * p[2] + t[13], t[2] * p[0] + t[6] * p[1] + t[10] * p[2] + t[14]};
        });
        double largest = 0;
        for (const double coordinate : tool.mesh.positions) largest = std::max(largest, std::fabs(coordinate));
        allowed[i] = kExportedCastOverlapFloorMm3 + 4 * 1.2e-7 * largest * meshArea(tool.mesh);
      }
      const MeshPayload halfMeshes[2] = {plan.halves[0].mesh, plan.halves[1].mesh}, masterMeshes[2] = {plan.masters[0].mesh, plan.masters[1].mesh};
      const std::vector<ReadBackOverlap> pairs = readBackOverlaps(halfMeshes, masterMeshes, productBack, inPrint, allowed);
      std::vector<std::exception_ptr> errors;
      bool readBackStalled = false;
      const std::vector<double> v = readBackOverlapVolumes(engine, pairs, toleranceMm, hooks, errors, profile.sweepTimeoutMs, &readBackStalled);
      if (readBackStalled)
        return {std::nullopt, failureOf(MasterOutcomeCode::UnresolvedVerification, MasterReleaseStage::WorkingMoldAssembly,
                                        "the geometry kernel did not finish reading the exported meshes back within " + fmt(profile.sweepTimeoutMs / 1000) + " s; it may be looping on degenerate geometry, so the pieces as exported are not certified.", {}, "kernel_stalled")};
      throwIfCancelled(hooks);
      const std::string halfNames[2] = {plan.halves[0].name, plan.halves[1].name}, masterNames[2] = {plan.masters[0].name, plan.masters[1].name};
      if (const std::optional<ReadBackRefusal> refusal = judgeReadBack(pairs, v, errors, halfNames, masterNames)) return refuse(refusal->stage, refusal->what);
    }

    // ---- the release motions again on the exported meshes (steps 076 and 077): what is printed and cast is these meshes, single precision, in their own frames ----
    {
      throwIfCancelled(hooks);
      emit("verifying_release", "sweeping each release motion over the exported halves, masters and product");
      const MeshPayload productExported = mapMesh(partMesh, toModel);
      const ExportedSweep sweepExported = [&](const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles) {
        return verifySweep(engine, moving, movingMesh, dz, obstacles, profile, toleranceMm, reachMm, hooks, thinFilm);
      };
      const ExportedRecord recordExported = [&](MasterReleaseStage stage, MasterToolId subject, const Point3& direction, const SweepOutcome& outcome, const std::string& what) {
        const std::optional<MasterFailure> failure = record(stage, subject, direction, outcome, what);
        plan.releaseChecks.back().method = "translation-sweep on the exported meshes (single precision, as printed and cast; opposing faces extruded back over the moving solid, exact intersection)";
        return failure;
      };
      if (auto f = verifyExportedRelease(engine, plan.halves, plan.masters, productExported, toleranceMm, hooks, sweepExported, recordExported)) return {std::nullopt, *f};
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
    if (!vents.empty()) {
      std::string where;
      for (const V3& v : vented) {
        const V3 m = toModel(v);
        where += std::string(where.empty() ? "" : "; ") + "(" + fmt(m[0]) + ", " + fmt(m[1]) + ", " + fmt(m[2]) + ")";
      }
      plan.warnings.push_back(std::to_string(vents.size()) + " air vent(s) of " + fmt(2 * ventR) + " mm diameter run through half A, at " + where + " mm in the model's frame. Each leaves a thin stem on the cast product to trim, and a thin post on Master A that can break.");
    }
    if (unvented > 0)
      plan.warnings.push_back(std::to_string(unvented) + " local high point(s) of the product cavity are served by neither the inlet nor a vent; air could be trapped there during the final cast.");
    if (straightened > 0)
      plan.residualUncertainty.push_back(std::to_string(straightened) + " vertex(es) of edges parallel to the pull within " + fmt(reachMm) + " mm (the input's own float32 resolution) were placed exactly parallel.");
    if (snapped > 0) plan.warnings.push_back(std::to_string(snapped) + " vertex(es) within " + fmt(reachMm) + " mm of the seam (the input's own float32 resolution) were placed exactly on it.");
    if (sliding > 0)
      plan.warnings.push_back(fmt(sliding) + " mm^2 of faces are parallel to the release motion (zero draft). They slide without interference in the digital model, but friction, adhesion and shrinkage can bind them in practice.");
    plan.residualUncertainty = {
        "Digital validation only: shrinkage, adhesion, print quality, release-agent behaviour and material properties are not modelled.",
        "Release is verified for translation along one axis per half; other release motions were not searched.",
        "Air entrapment is assessed geometrically (no fluid simulation); vents are placed over local high points only.",
        "The working-mold material, the master print material and the final cast material are three separate roles; none is assumed flexible."};
    if (curved && profile.sideDraftDeg > 0)
      plan.residualUncertainty.push_back("The mold block's outer sides are straight (no draft) on a curved parting surface.");
    if (reachMm > profile.fidelityToleranceMm)
      plan.residualUncertainty.push_back("The model's coordinates are known to about " + fmt(reachMm) + " mm (float32, at its distance from the origin), so that is the reproduction tolerance of this plan, not the declared " + fmt(profile.fidelityToleranceMm) + " mm.");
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
    if (slivers > 0 && !(curved && cand.field->adaptive))
      plan.residualUncertainty.push_back(std::to_string(slivers) + " disconnected speck(s) of mold, " + fmt(sliverVolume) + " mm^3 in all (each under " + fmt(kSeamSpeckMm3) + " mm^3), were removed from the working halves.");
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



/// Where edges are used twice in the same direction (two faces on one surface wound alike): up to four midpoints, for a failure message.
std::string sameDirectionEdges(const MeshPayload& m) {
  std::map<std::array<std::int64_t, 6>, int> used;
  std::vector<std::string> where;
  const auto key = [&](std::size_t v) { return std::array<std::int64_t, 3>{std::llround(m.positions[3 * v] * 1e7), std::llround(m.positions[3 * v + 1] * 1e7), std::llround(m.positions[3 * v + 2] * 1e7)}; };
  for (std::size_t t = 0; t < m.triangleCount(); ++t)
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t a = m.indices[3 * t + k], b = m.indices[3 * t + (k + 1) % 3];
      const auto ka = key(a), kb = key(b);
      if (++used[{ka[0], ka[1], ka[2], kb[0], kb[1], kb[2]}] == 2 && where.size() < 4)
        where.push_back("(" + fmt(0.5 * (m.positions[3 * a] + m.positions[3 * b])) + ", " + fmt(0.5 * (m.positions[3 * a + 1] + m.positions[3 * b + 1])) + ", " + fmt(0.5 * (m.positions[3 * a + 2] + m.positions[3 * b + 2])) + ")");
    }
  std::string out;
  for (const std::string& w : where) out += (out.empty() ? "" : " ") + w;
  return out.empty() ? std::string("none") : out;
}

/// A face the moving body can only meet by passing through a sheet: the obstacle's material behind it (the far side along the motion) is thinner than `limitMm`. A
/// Boolean that cuts two bodies whose faces lie within picometres of each other leaves such sheets: a piece with a void or a layer of 2e-9 mm under 459 mm^2 of its
/// top. The sweep takes the sheet's underside for a face to run into, extrudes it back over the moving body and reports a block of tens of mm^3 where a direct slide of
/// the body at any distance meets 1e-6 mm^3. The contact rule already counts a film of the kernel's resolution as contact; this is the same rule for a sheet that is in
/// the obstacle. The faces opposing the motion (normal against dz) whose first material behind them, along the motion, is within `limitMm` are dropped; `dropped` counts
/// them. The mesh is only read as faces by the sweep, so dropping triangles does not matter to it.
MeshPayload withoutFilmFaces(const MeshPayload& m, double dz, double limitMm, int& dropped) {
  dropped = 0;
  const std::size_t count = m.triangleCount();
  std::vector<std::array<V3, 3>> tri(count);
  std::vector<std::array<double, 4>> box(count);  // x and y range
  for (std::size_t t = 0; t < count; ++t) {
    double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf};
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = m.indices[3 * t + static_cast<std::size_t>(k)];
      tri[t][static_cast<std::size_t>(k)] = {m.positions[3 * vi], m.positions[3 * vi + 1], m.positions[3 * vi + 2]};
      for (int a = 0; a < 2; ++a) {
        lo[a] = std::min(lo[a], tri[t][static_cast<std::size_t>(k)][static_cast<std::size_t>(a)]);
        hi[a] = std::max(hi[a], tri[t][static_cast<std::size_t>(k)][static_cast<std::size_t>(a)]);
      }
    }
    box[t] = {lo[0], hi[0], lo[1], hi[1]};
  }
  MeshPayload out;
  out.positions = m.positions;
  for (std::size_t t = 0; t < count; ++t) {
    const V3 n = cross(sub(tri[t][1], tri[t][0]), sub(tri[t][2], tri[t][0]));
    const double len = norm(n);
    bool film = false;
    if (len > 0 && dz * n[2] / len < -0.01) {
      const V3 c{(tri[t][0][0] + tri[t][1][0] + tri[t][2][0]) / 3, (tri[t][0][1] + tri[t][1][1] + tri[t][2][1]) / 3, (tri[t][0][2] + tri[t][1][2] + tri[t][2][2]) / 3};
      double nearest = kInf;
      for (std::size_t s = 0; s < count; ++s) {
        if (s == t || c[0] < box[s][0] - 1e-9 || c[0] > box[s][1] + 1e-9 || c[1] < box[s][2] - 1e-9 || c[1] > box[s][3] + 1e-9) continue;
        // Moller-Trumbore along (0, 0, dz)
        const V3 e1 = sub(tri[s][1], tri[s][0]), e2 = sub(tri[s][2], tri[s][0]);
        const V3 dir{0, 0, dz};
        const V3 pv = cross(dir, e2);
        const double det = dot(e1, pv);
        if (std::fabs(det) < 1e-300) continue;
        const V3 tv = sub(c, tri[s][0]);
        const double u = dot(tv, pv) / det;
        if (u < -1e-9 || u > 1 + 1e-9) continue;
        const V3 qv = cross(tv, e1);
        const double v = dot(dir, qv) / det;
        if (v < -1e-9 || u + v > 1 + 1e-9) continue;
        const double along = dot(e2, qv) / det;
        if (along > 1e-13) nearest = std::min(nearest, along);
      }
      film = nearest < limitMm;
    }
    if (film) {
      ++dropped;
      continue;
    }
    for (int k = 0; k < 3; ++k) out.indices.push_back(m.indices[3 * t + static_cast<std::size_t>(k)]);
  }
  return out;
}

/// The flat top of a piece, as the triangles a Boolean left. Where the faces on two sides of a diagonal meet, it can leave a sliver between them: three vertices
/// that are on one line to a fraction of a nanometre (4e-7 mm). A column stood on such a triangle is thinner than the kernel's tolerance, so it is dropped, and the head
/// space then has a crack of that width: a wall of the mold a fraction of a nanometre thick that runs the height of the head. The sliver p-q-r (long edge p->q, r
/// within `height` of it and between its ends) and the triangle q-p-d across that edge are replaced by q-r-d and r-p-d, with r put on the line: the neighbours then
/// share exactly the same walls and the columns join without a gap. A sliver on the outline of the face, with nothing across its long edge, is dropped and its
/// vertex put on the line. The surface changes by less than `height`. `snapped` counts the slivers removed.
std::vector<std::array<V3, 3>> withSliversSnapped(const std::vector<std::array<V3, 3>>& in, double height, int& snapped) {
  snapped = 0;
  std::map<V3, int> ids;
  std::vector<V3> pts;
  std::vector<std::array<int, 3>> tris;
  for (const auto& tri : in) {
    std::array<int, 3> t{};
    for (int k = 0; k < 3; ++k) {
      const auto found = ids.find(tri[k]);
      if (found == ids.end()) {
        ids[tri[k]] = static_cast<int>(pts.size());
        t[k] = static_cast<int>(pts.size());
        pts.push_back(tri[k]);
      } else {
        t[k] = found->second;
      }
    }
    tris.push_back(t);
  }
  // Vertices 5e-6 mm (a few nanometres) apart are one vertex: a needle whose short end is two such vertices (a triangle that is 7 mm long and 0.7 nanometre wide at its far end
  // and the same at its near end) is not between its long edge's ends, so the snapping below would pass it by. Joined, it has a repeated vertex and goes.
  {
    std::vector<int> root(pts.size());
    std::iota(root.begin(), root.end(), 0);
    const std::function<int(int)> find = [&](int v) { return root[v] == v ? v : root[v] = find(root[v]); };
    constexpr double joinMm = 5e-6;
    for (std::size_t a = 0; a < pts.size(); ++a)
      for (std::size_t b = a + 1; b < pts.size(); ++b)
        if (norm(sub(pts[a], pts[b])) < joinMm) root[find(static_cast<int>(b))] = find(static_cast<int>(a));
    std::vector<std::array<int, 3>> kept;
    for (const auto& t : tris) {
      const std::array<int, 3> j{find(t[0]), find(t[1]), find(t[2])};
      if (j[0] != j[1] && j[1] != j[2] && j[0] != j[2]) kept.push_back(j);
      else ++snapped;
    }
    tris = kept;
  }
  for (int guard = 0; guard <= static_cast<int>(in.size()); ++guard) {
    std::map<std::pair<int, int>, std::vector<std::size_t>> edges;
    for (std::size_t t = 0; t < tris.size(); ++t)
      for (int k = 0; k < 3; ++k) edges[{tris[t][k], tris[t][(k + 1) % 3]}].push_back(t);
    bool changed = false;
    for (std::size_t t = 0; t < tris.size() && !changed; ++t) {
      int longest = 0;
      double longestLength = 0;
      for (int k = 0; k < 3; ++k) {
        const double length = norm(sub(pts[tris[t][(k + 1) % 3]], pts[tris[t][k]]));
        if (length > longestLength) longestLength = length, longest = k;
      }
      const int p = tris[t][longest], q = tris[t][(longest + 1) % 3], r = tris[t][(longest + 2) % 3];
      if (!(longestLength > 0)) continue;
      const V3 pq = sub(pts[q], pts[p]), pr = sub(pts[r], pts[p]);
      if (norm(cross(pq, pr)) / longestLength >= height) continue;
      const double along = dot(pr, pq) / (longestLength * longestLength);
      if (!(along > 0 && along < 1)) continue;
      const auto across = edges.find({q, p});
      if (across == edges.end() && edges[{p, q}].size() == 1) {
        // On the outline of the face: nothing lies across the long edge. The sliver goes, and r is put on the line so that the outline is straight there.
        pts[r] = {pts[p][0] + along * pq[0], pts[p][1] + along * pq[1], pts[p][2] + along * pq[2]};
        tris.erase(tris.begin() + static_cast<std::ptrdiff_t>(t));
        ++snapped;
        changed = true;
        continue;
      }
      if (across == edges.end() || across->second.size() != 1 || edges[{p, q}].size() != 1) continue;
      const std::size_t m = across->second.front();
      int d = -1;
      for (int k = 0; k < 3; ++k)
        if (tris[m][k] != p && tris[m][k] != q) d = tris[m][k];
      if (d < 0 || d == r) continue;
      pts[r] = {pts[p][0] + along * pq[0], pts[p][1] + along * pq[1], pts[p][2] + along * pq[2]};
      tris[t] = {q, r, d};
      tris[m] = {r, p, d};
      ++snapped;
      changed = true;
    }
    if (!changed) break;
    if (guard == static_cast<int>(in.size())) {  // it does not settle (a fan of triangles on one line): leave the face as it was
      snapped = 0;
      return in;
    }
  }
  std::vector<std::array<V3, 3>> out;
  for (const auto& t : tris) out.push_back({pts[t[0]], pts[t[1]], pts[t[2]]});
  return out;
}

/// Of the edges used by more than two triangles, how many hold two triangles lying on top of each other and facing opposite ways (a fin of no thickness), and how the
/// edge's triangles are shared out: for the failure message of a piece that touches itself.
std::string finReport(const MeshPayload& m) {
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::size_t>> edges;
  std::map<std::tuple<double, double, double>, std::uint32_t> ids;
  std::vector<std::uint32_t> canon(m.vertexCount());
  for (std::size_t v = 0; v < m.vertexCount(); ++v) canon[v] = ids.emplace(std::make_tuple(m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]), static_cast<std::uint32_t>(ids.size())).first->second;
  for (std::size_t t = 0; t < m.triangleCount(); ++t)
    for (int k = 0; k < 3; ++k) {
      std::uint32_t a = canon[m.indices[3 * t + static_cast<std::size_t>(k)]], b = canon[m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
      if (a > b) std::swap(a, b);
      edges[{a, b}].push_back(t);
    }
  const auto normalOf = [&](std::size_t t) {
    V3 q[3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t vi = m.indices[3 * t + k];
      q[k] = {m.positions[3 * vi], m.positions[3 * vi + 1], m.positions[3 * vi + 2]};
    }
    return unit(cross(sub(q[1], q[0]), sub(q[2], q[0])));
  };
  int shared = 0, withFin = 0;
  for (const auto& [edge, tris] : edges) {
    if (tris.size() <= 2) continue;
    ++shared;
    bool fin = false;
    for (std::size_t i = 0; i < tris.size() && !fin; ++i)
      for (std::size_t j = i + 1; j < tris.size() && !fin; ++j) fin = dot(normalOf(tris[i]), normalOf(tris[j])) < -0.999;
    if (fin) ++withFin;
  }
  return std::to_string(shared) + " edge(s) shared by more than two triangles, " + std::to_string(withFin) + " of them with two triangles lying on each other facing opposite ways";
}

/// The three-piece build: see MasterConstruction.h.
BuildResult buildThreePieceUnguarded(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const V3& vModel, double toleranceMm,
                                     double reachMm, const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit, bool ordered = false, const std::vector<V3>* coreDirectionsModel = nullptr) {
  BuildResult result;
  try {
    // The frame of the two release directions: z along u and x along the part of v square to it, when the two are square to each other (the usual case of a block with
    // holes in two of its faces). The core then leaves along +x exactly, and a part made of faces square to one another has them in planes of its coordinates.
    Frame frame = frameForAxis(u);
    const bool squareFrame = squareFrameFor(u, vModel, frame);
    MeshPayload pullMesh = rotatedMesh(seed.sourceMesh.positions, seed.sourceMesh.indices, frame);
    double snappedMm = 0;
    // The single-precision noise of the coordinates grows with their distance from the origin (a spacing of 1.5e-5 mm at 130 mm), and the snaps must reach as far as the noise: for an ordered build the gap is
    // 7e-7 of the farthest coordinate where that is more than the usual 5e-5 mm (91 microns at 130 mm).
    double farthest = 0;
    for (const float c : seed.sourceMesh.positions) farthest = std::max(farthest, static_cast<double>(std::fabs(c)));
    const double snapGap = ordered ? std::max(5e-5, 7e-7 * farthest) : 5e-5;
    if (squareFrame) snapSquareFacesToPlanes(pullMesh, snapGap, 1e-6, snappedMm);
    if (squareFrame && ordered) {  // the facets of a hole drilled along z or x are put exactly parallel to it too (the exact two-direction halves are made from the product's own faces, and a facet 1e-7 rad off leaves a sheet of nothing along it)
      double edgeMm = 0;
      snapEdgesAlongAxes(pullMesh, snapGap, 1e-5, edgeMm);
      snappedMm = std::max(snappedMm, edgeMm);
    }
    // The two-direction halves are made around the product, at the origin of their frame: the kernel's Booleans are exact to a fraction of the coordinates' size, and a product 100 mm from the origin leaves
    // bodies that meet on one plane as edges shared by four faces. `centre` (in the frame) is added back when the pieces return to the model's frame and is in the transform of each master.
    V3 centre{0, 0, 0};
    if (ordered && pullMesh.vertexCount() > 0) {
      V3 lo{1e300, 1e300, 1e300}, hi{-1e300, -1e300, -1e300};
      for (std::size_t i = 0; i < pullMesh.vertexCount(); ++i)
        for (std::size_t k = 0; k < 3; ++k) {
          lo[k] = std::min(lo[k], pullMesh.positions[3 * i + k]);
          hi[k] = std::max(hi[k], pullMesh.positions[3 * i + k]);
        }
      for (std::size_t k = 0; k < 3; ++k) centre[k] = 0.5 * (lo[k] + hi[k]);
      for (std::size_t i = 0; i < pullMesh.vertexCount(); ++i)
        for (std::size_t k = 0; k < 3; ++k) pullMesh.positions[3 * i + k] -= centre[k];
    }
    // Coordinates that differ by a fraction of a micron are the same coordinate seen through single precision (a spacing of 1e-5 mm at 130 mm), and the precise engine keeps them apart: bodies a tenth of a
    // micron apart, and edges that short, which the export then welds into edges shared by four faces. The ordered build rounds the product to a grid of a micron (a move of 5e-7 mm at most, under the Boolean
    // tolerance), so that coordinates that should be one are one.
    if (ordered)
      for (double& c : pullMesh.positions) c = std::round(c / 1e-6) * 1e-6;
    const SolidPtr part = engine.solidFromMesh(pullMesh, toleranceMm, "Mesh preparation");
    const Bounds3 pb = part->bounds();
    const double extent = std::max({pb.max.x - pb.min.x, pb.max.y - pb.min.y, pb.max.z - pb.min.z});
    const double wall = workingWallFor(profile, pb);
    const double mw = profile.masterWallMm, free = profile.freeboardMm, baseT = profile.masterBaseMm;
    const double sprueR = profile.sprueRadiusMm.value_or(std::clamp(kInletRadiusShareOfExtent * extent, kInletRadiusMinMm, kInletRadiusMaxMm));
    const Bounds3 env = boundsFromCorners(pb.min.x - wall, pb.min.y - wall, pb.min.z - wall, pb.max.x + wall, pb.max.y + wall, pb.max.z + wall);
    const SolidPtr envBox = engine.box(env);
    const MeshPayload partMesh = exportMesh(engine, part, "Mesh export");
    const V3 vPull = squareFrame ? V3{1, 0, 0} : unit(frame.apply(vModel));
    // The directions a core may leave along, in the frame (the first is vPull; the others are put on an exact axis of the frame when they are within 1e-6 of one).
    std::vector<V3> coreCandidates{vPull};
    if (coreDirectionsModel && !ordered)
      for (std::size_t k = 1; k < coreDirectionsModel->size(); ++k) {
        V3 f = unit(frame.apply((*coreDirectionsModel)[k]));
        for (std::size_t q = 0; q < 3; ++q)
          if (std::fabs(std::fabs(f[q]) - 1) < 1e-6) f = {q == 0 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0, q == 1 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0, q == 2 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0};
        coreCandidates.push_back(f);
      }

    // ---- the pieces: A sees out along +u, B along -u, the cores along neither ----
    throwIfCancelled(hooks);
    emit("building_working_halves", "splitting the mold into three pieces around the product");
    // The final-cast inlet runs up through half A, from a disc wholly inside the product.
    double apexZ = -kInf;
    for (std::size_t i = 0; i < partMesh.vertexCount(); ++i) apexZ = std::max(apexZ, partMesh.positions[3 * i + 2]);
    const std::optional<Inlet> inlet = findInlet(engine, part, partMesh, apexZ, extent, sprueR, hooks);
    if (!inlet) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "no point near the top of the product can hold a final-cast inlet channel whose base lies wholly inside the product.", {}, "no_inlet")};
    const SolidPtr sprue = engine.cylinder(inlet->radius, env.max.z - inlet->baseZ + 1.0, 32, {0, 0, 1}, {inlet->x, inlet->y, inlet->baseZ});

    struct Piece {
      Geometry g;
      V3 dir;  // pull frame: how it leaves
      MasterToolId id;
      Affine toPrint;
    };
    std::vector<Piece> pieces;
    // How close to parallel to the pull a face must be to count as parallel depends on how far the input's rounding left it from exact. The split is tried with the
    // input's own resolution first and then with more generous ones, taking the first that leaves every piece one clean closed solid; whatever it gives is then
    // verified in full below.
    std::optional<MasterFailure> pieceFailure;
    ShadowSplit split;
    if (ordered) {
      // Step 053: two halves that leave in two directions, made exactly (MasterOrderedExact.h); no side core.
      const OrderedHalves made = makeOrderedHalves(engine, part, partMesh, env, vPull, toleranceMm, hooks);
      if (!made.made) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "two halves leaving along " + axisText(u) + " and then " + axisText(vModel) + " cannot be made: " + made.why + " [frame " + std::string(squareFrame ? "square" : "not square") + ", " + std::to_string(snappedMm) + " mm snapped, the part spans " + std::to_string(pb.max.x - pb.min.x) + " x " + std::to_string(pb.max.y - pb.min.y) + " x " + std::to_string(pb.max.z - pb.min.z) + "].", {}, "ordered_infeasible")};
      const double moldVolume = envBox->volume() - part->volume();
      const auto realBodies = [&](const SolidPtr& solid) {
        std::vector<SolidPtr> real;
        if (solid->isEmpty()) return real;
        for (const SolidPtr& body : engine.decompose(solid))
          if (!body->isEmpty() && std::fabs(body->volume()) >= 1e-3 + 1e-5 * moldVolume) real.push_back(body);
        return real;
      };
      const std::vector<SolidPtr> halfA = realBodies(engine.subtract(made.a, sprue)), halfB = realBodies(made.b);
      if (halfA.size() != 1 || halfB.size() != 1)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "half A is in " + std::to_string(halfA.size()) + " piece(s) and half B in " + std::to_string(halfB.size()) + "; each must be one body.", {}, "not_single_closed_solid")};
      pieces.push_back({{"Working half A", halfA.front(), {}, {}}, {0, 0, 1}, MasterToolId::A, {}});
      pieces.push_back({{"Working half B", halfB.front(), {}, {}}, vPull, MasterToolId::B, {}});
      for (Piece& p : pieces) {
        p.g.mesh = exportMesh(engine, p.g.solid, p.g.label.c_str());
        p.g.facts = analyzeSolidBody(p.g.mesh);
        if (!(p.g.facts.componentCount == 1 && p.g.facts.watertight && p.g.facts.manifold && p.g.facts.volumeMm3 > 0))
          return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, p.g.label + " is not a single closed solid (" + factsText(p.g.mesh) + ").", {}, "not_single_closed_solid")};
      }
    }
    for (const double multiple : ordered ? std::initializer_list<double>{} : std::initializer_list<double>{1.0, 3.0, 10.0, 30.0}) {
      pieceFailure.reset();
      pieces.clear();
      split = splitByShadows(engine, part, partMesh, envBox, Point3{0, 0, 1}, toleranceMm, multiple * reachMm, hooks);
      const double moldVolume = split.mold->isEmpty() ? 0.0 : split.mold->volume();
      // The Booleans leave specks of no volume beside the real bodies; a piece is its real bodies only.
      const auto realBodies = [&](const SolidPtr& solid) {
        std::vector<SolidPtr> real;
        if (solid->isEmpty()) return real;
        for (const SolidPtr& body : engine.decompose(solid))
          if (!body->isEmpty() && std::fabs(body->volume()) >= 1e-3 + 1e-5 * moldVolume) real.push_back(body);
        return real;
      };
      const std::vector<SolidPtr> coreBodies = realBodies(split.core);
      if (coreBodies.empty() || coreBodies.size() > static_cast<std::size_t>(kMaxMasterTools - kMasterToolCount)) {
        pieceFailure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the mold splits into " + std::to_string(coreBodies.size()) + " side core(s); a plan holds one to " + std::to_string(kMaxMasterTools - kMasterToolCount) + ".", {}, "side_cores");
        continue;
      }
      const std::vector<SolidPtr> halfA = realBodies(engine.subtract(split.a, sprue)), halfB = realBodies(split.b);
      if (halfA.size() != 1 || halfB.size() != 1) {
        pieceFailure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                 "half A is in " + std::to_string(halfA.size()) + " piece(s) and half B in " + std::to_string(halfB.size()) + "; each must be one body.", {}, "not_single_closed_solid");
        continue;
      }
      // The cores leave along one direction (vPull) or, when more were given, each along one of them, in an order in which none is in another's way.
      std::vector<SolidPtr> coresInOrder = coreBodies;
      std::vector<V3> coreWays(coreBodies.size(), vPull);
      if (coreCandidates.size() > 1) {
        std::vector<Point3> candidates;
        for (const V3& c : coreCandidates) candidates.push_back({c[0], c[1], c[2]});
        const CoreDirections assigned = assignCoreDirections(engine, halfB.front(), coreBodies, part, candidates, split.reach, hooks);
        if (!assigned.valid) {
          pieceFailure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the side cores cannot each leave along one of " + std::to_string(coreCandidates.size()) + " directions: " + assigned.note, {}, "core_directions");
          continue;
        }
        coresInOrder.clear();
        coreWays.clear();
        for (std::size_t k = 0; k < assigned.order.size(); ++k) {
          coresInOrder.push_back(coreBodies[assigned.order[k]]);
          coreWays.push_back({assigned.direction[k].x, assigned.direction[k].y, assigned.direction[k].z});
        }
      }
      pieces.push_back({{"Working half A", halfA.front(), {}, {}}, {0, 0, 1}, MasterToolId::A, {}});
      pieces.push_back({{"Working half B", halfB.front(), {}, {}}, {0, 0, -1}, MasterToolId::B, {}});
      for (std::size_t k = 0; k < coresInOrder.size(); ++k)
        pieces.push_back({{std::string("Working half ") + masterToolLetter(static_cast<MasterToolId>(2 + k)) + " (side core)", coresInOrder[k], {}, {}}, coreWays[k], static_cast<MasterToolId>(2 + k), {}});
      for (Piece& p : pieces) {
        p.g.mesh = exportMesh(engine, p.g.solid, p.g.label.c_str());
        p.g.facts = analyzeSolidBody(p.g.mesh);
        const bool clean = p.g.facts.componentCount == 1 && p.g.facts.watertight && p.g.facts.manifold && p.g.facts.volumeMm3 > 0;
        if (!clean) {
          p.g.mesh = exportMesh(engine, p.g.solid, p.g.label.c_str());
          p.g.facts = analyzeSolidBody(p.g.mesh);
          pieceFailure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                   p.g.label + " is not a single closed solid (" + factsText(p.g.mesh) + "); " + bodyVolumes(p.g.mesh) + (pinchEdges(p.g.mesh).find("0 pinched") == 0 ? "" : "; " + pinchEdges(p.g.mesh)) + "; " + finReport(p.g.mesh) + ".", {}, "not_single_closed_solid");
          break;
        }
      }
      if (!pieceFailure) break;
    }
    if (pieceFailure) return {std::nullopt, *pieceFailure};

    // ---- masters: each piece stands in its own print frame with the end it leaves by facing up ----
    throwIfCancelled(hooks);
    emit("inverting_masters", "inverting each piece into its own master");
    struct MasterBuild {
      SolidPtr pourHalf, solid;
      MeshPayload mesh, pourHalfMesh;
      MasterBodyFacts facts;
      double fillTop = 0, fillVolume = 0, headVolume = 0;
    };
    std::vector<MasterBuild> builds;
    for (Piece& p : pieces) {
      // A piece that leaves along +z stands as it is; one that leaves along -z is turned half a turn about X with exact signs, as in the two-part build: a general
      // rotation leaves its top face a hair off level, and the headspace box on it then leaves a sheet of no thickness.
      Affine rot = fromFrame(frameForAxis(p.dir));
      if (p.dir[0] == 0 && p.dir[1] == 0 && p.dir[2] == 1) rot.m = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
      if (p.dir[0] == 0 && p.dir[1] == 0 && p.dir[2] == -1) rot.m = {1, 0, 0, 0, -1, 0, 0, 0, -1, 0, 0, 0};
      rot.m[11] += baseT - engine.transform(p.g.solid, rot.m)->bounds().min.z;  // the lowest point stands on the base
      p.toPrint = rot;
      MasterBuild m;
      const std::string name = masterToolName(p.id);
      m.pourHalf = engine.transform(p.g.solid, rot.m);
      m.pourHalfMesh = exportMesh(engine, m.pourHalf, name.c_str());
      {
        // The cap of a side core can come out in two levels 1e-6 mm (a nanometre) apart (it is cut from shadows of a part that is not in axis, and each part of the cap comes out at
        // the height its own triangles had). A head space stood on it has a step in its floor, and the master a wall of that height. When the faces at the top are not on
        // one plane, the piece is cut by a plane a little below the lower level: its cap is then one face, 1e-5 mm (10 nanometres) short of where it was. (Moving the vertices
        // within 5e-6 mm of the top onto it instead broke the piece's manifold.) A cap that is already one plane is left alone.
        double top = -kInf, lowestNearTop = kInf;
        for (std::size_t i = 0; i < m.pourHalfMesh.vertexCount(); ++i) top = std::max(top, m.pourHalfMesh.positions[3 * i + 2]);
        for (std::size_t i = 0; i < m.pourHalfMesh.vertexCount(); ++i)
          if (m.pourHalfMesh.positions[3 * i + 2] >= top - 5e-6) lowestNearTop = std::min(lowestNearTop, m.pourHalfMesh.positions[3 * i + 2]);
        if (top - lowestNearTop > 1e-9 * std::max(1.0, std::fabs(top))) {
          const Bounds3 whole = m.pourHalf->bounds();
          const Bounds3 below = boundsFromCorners(whole.min.x - 1, whole.min.y - 1, whole.min.z - 1, whole.max.x + 1, whole.max.y + 1, lowestNearTop - 1e-5);
          const SolidPtr cut = engine.intersect(m.pourHalf, engine.box(below));
          const MeshPayload cutMesh = exportMesh(engine, cut, name.c_str());
          const MasterBodyFacts cutFacts = analyzeSolidBody(cutMesh);
          if (cutFacts.componentCount == 1 && cutFacts.watertight && cutFacts.manifold && std::fabs(cutFacts.volumeMm3 - p.g.facts.volumeMm3) <= 1e-4 * p.g.facts.volumeMm3) {
            m.pourHalf = cut;
            m.pourHalfMesh = cutMesh;
            p.g.facts.volumeMm3 = cutFacts.volumeMm3;
          }
        }
      }
      const Bounds3 pour = m.pourHalf->bounds();  // the headspace box takes its extents from the half itself so that their faces coincide exactly (see invert in buildCandidate)
      m.fillTop = pour.max.z;
      const Bounds3 tool = boundsFromCorners(pour.min.x - mw, pour.min.y - mw, 0, pour.max.x + mw, pour.max.y + mw, m.fillTop + free);
      // The headspace stands on the piece's own top face, the face pushed up by the freeboard: the same outline and the same vertices, so the two meet exactly. (A
      // box over the bounding rectangle does for a piece whose top fills the rectangle, but B's top is a rotated square and the core's a disc, and the box's edges
      // then touch the piece's corners.)
      std::vector<SolidPtr> columns;
      double headAreaMm2 = 0, headHeightUsed = 0;
      // The faces the headspace stands on: first those exactly at the top and facing up; if there are none (a core's cap, tilted by the rounding of its fitted pull),
      // those within 10 micrometres of it that are level to a hundredth of a degree, with a head that stands a little proud of the tool's top so that no lid of no
      // thickness is left over the opening.
      for (const bool loose : {false, true}) {
        if (!columns.empty()) break;
        const double headHeight = free + (loose ? 0.1 : 0.0);
        std::vector<std::array<V3, 3>> topTriangles;
        for (std::size_t t = 0; t < m.pourHalfMesh.triangleCount(); ++t) {
          std::array<V3, 3> q;
          bool top = true;
          for (std::size_t k = 0; k < 3; ++k) {
            const std::size_t vi = m.pourHalfMesh.indices[3 * t + k];
            q[k] = {m.pourHalfMesh.positions[3 * vi], m.pourHalfMesh.positions[3 * vi + 1], m.pourHalfMesh.positions[3 * vi + 2]};
            top = top && q[k][2] >= (loose ? m.fillTop - 0.01 : m.fillTop - 1e-9 * std::max(1.0, std::fabs(m.fillTop)));
          }
          const V3 faceNormal = unit(cross(sub(q[1], q[0]), sub(q[2], q[0])));
          if (top && (loose ? faceNormal[2] > 0.9999 : faceNormal[2] > 0)) topTriangles.push_back(q);
        }
        int snapped = 0;
        const std::vector<std::array<V3, 3>> snappedTop = withSliversSnapped(topTriangles, 2e-6, snapped);
        for (const auto& q : snappedTop) {
          const double footprint = 0.5 * ((q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]));
          if (!(footprint > 0)) continue;  // a triangle folded flat by the snapping has no column to stand
          headAreaMm2 += footprint;
          columns.push_back(engine.solidFromMesh(prismMesh(q[0], q[1], q[2], {0, 0, headHeight}), toleranceMm, "Headspace"));
          headHeightUsed = headHeight;
        }
      }
      if (columns.empty()) return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, std::string(name) + ": the piece has no flat top face to stand the headspace on.", {}, "no_top_face")};
      const SolidPtr head = engine.unionOf(columns);
      m.headVolume = headAreaMm2 * headHeightUsed;  // the columns above the piece's top face: each one's footprint times its height
      m.solid = engine.subtract(engine.subtract(engine.box(tool), m.pourHalf), head);  // one after the other: no union of two bodies with coplanar sides
      {
        // A sliver gap between two columns of the headspace (the top face of a piece that came out of a general rotation is a hair off level) leaves a body of 1e-7 mm^3 floating in the freeboard, which
        // no printer prints and which is not part of the tool: when exactly one body is real (1e-3 mm^3 or more) the specks are dropped. Several real bodies are left for the check below to report.
        const std::vector<SolidPtr> bodies = engine.decompose(m.solid);
        if (bodies.size() > 1) {
          std::vector<SolidPtr> real;
          for (const SolidPtr& body : bodies)
            if (!body->isEmpty() && std::fabs(body->volume()) >= 1e-3) real.push_back(body);
          if (real.size() == 1) m.solid = real.front();
        }
      }
      m.mesh = exportMesh(engine, m.solid, name.c_str());
      m.facts = analyzeSolidBody(m.mesh);
      m.fillVolume = engine.box(tool)->volume() - m.facts.volumeMm3 - m.headVolume;
      builds.push_back(std::move(m));
    }
    std::vector<double> measuredWall(pieces.size(), 0.0);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      const MasterBuild& m = builds[i];
      const std::string tool = masterToolName(pieces[i].id);
      if (m.facts.componentCount != 1 || !m.facts.watertight || !m.facts.manifold || !(m.facts.volumeMm3 > 0))
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, tool + " is not a single closed printable solid (" + factsText(m.mesh) + "); " + bodyVolumes(m.mesh) + "; edges used twice the same way at " + sameDirectionEdges(m.mesh) + " [in the piece itself: " + sameDirectionEdges(pieces[i].g.mesh) + "; in the piece as poured: " + sameDirectionEdges(m.pourHalfMesh) + "]; the piece's top is at z " + fmt(m.fillTop) + ", the tool's top at z " + fmt(m.facts.bounds.max.z) + ".", {}, "not_single_closed_solid")};
      const double expected = pieces[i].g.facts.volumeMm3;
      if (std::fabs(m.fillVolume - expected) > 1e-6 * expected + 1e-6)
        return {std::nullopt, failureOf(MasterOutcomeCode::InternalError, MasterReleaseStage::None, tool + ": the fill domain reconstructed from the master (" + fmt(m.fillVolume) + " mm^3) does not match its piece (" + fmt(expected) + " mm^3).")};
      if (seed.printerBuildVolume && !fitsPrintBed(m.facts.bounds.max.x - m.facts.bounds.min.x, m.facts.bounds.max.y - m.facts.bounds.min.y, m.facts.bounds.max.z - m.facts.bounds.min.z, *seed.printerBuildVolume))
        return {std::nullopt, failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None, tool + " does not fit the printer build volume.", {}, "printer_volume")};
      throwIfCancelled(hooks);
      const MasterContainment held = inspectMasterContainment(engine, m.solid);
      if (held.fillBodies != 1 || !held.openAtTop || held.wallMm < mw - 0.01 || held.floorMm < baseT - 0.01)
        return {std::nullopt, failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                        tool + " would not hold the mold-making material: " + std::to_string(held.fillBodies) + " separate fill space(s), " + (held.openAtTop ? "open" : "closed") + " at the top, walls " +
                                            fmt(held.wallMm) + " mm, floor " + fmt(held.floorMm) + " mm.",
                                        {}, "containment")};
      measuredWall[i] = std::min(held.wallMm, held.floorMm);
    }

    // ---- release verification: every piece out of its master, then A, the cores and B off the product in that order ----
    throwIfCancelled(hooks);
    emit("verifying_release", "sweeping each release motion over the final solids");
    MasterMoldPlan plan;
    double sliding = 0;
    const auto direction = [&](const V3& pullDir) { return toPoint(frame.inverse(pullDir)); };
    const auto record = [&](MasterReleaseStage stage, MasterToolId subject, const V3& pullDir, const SweepOutcome& s, const std::string& what) -> std::optional<MasterFailure> {
      MasterReleaseCheck chk;
      chk.stage = stage;
      chk.subject = subject;
      chk.verification = s.verification;
      chk.direction = direction(pullDir);
      chk.marginMm = 0;
      chk.method = "translation-sweep (opposing faces extruded back over the moving solid, exact intersection)";
      chk.note = what + ": " + std::to_string(s.opposingFaces) + " opposing face(s)" + (s.slidingAreaMm2 > 0 ? ", " + fmt(s.slidingAreaMm2) + " mm^2 zero-draft sliding contact" : "") +
                 (s.filmContactMm3 > 0 ? "; " + fmt(s.filmContactMm3) + " mm^3 of overlap counted as contact (films up to " + fmt(s.filmLimitMm) + " mm)" : "") + (s.note.empty() ? "" : "; " + s.note);
      emit("verifying_release", chk.note + " [" + fmt(s.elapsedMs) + " ms; " + std::to_string(s.prisms) + " prisms in " + std::to_string(s.chunks) + " chunks on " + std::to_string(s.workers) + " thread(s), chunk ms min/median/max " + fmt(s.chunkMsMin) + "/" +
                                    fmt(s.chunkMsMedian) + "/" + fmt(s.chunkMsMax) + "; " + std::to_string(s.unions) + " unions, " + std::to_string(s.intersections) + " cuts, " + std::to_string(s.imports) + " imports; process private memory " + fmt(s.peakPrivateMiB) + " MiB at the most; opposing faces found in " + fmt(s.collectMs) + " ms; " + std::to_string(s.resolvedByQuery) + " faces resolved clear by the direct query" + (s.redoneChunks > 0 ? ", " + std::to_string(s.redoneChunks) + " chunk(s) redone in small groups after the time limit" : std::string()) + "]");
      sliding += s.slidingAreaMm2;
      plan.releaseChecks.push_back(chk);
      if (s.verification == MasterVerification::Blocked) return failureOf(MasterOutcomeCode::BlockedRelease, stage, what + " is blocked: " + s.note, {}, "swept_overlap");
      if (s.verification == MasterVerification::Unverified) return failureOf(MasterOutcomeCode::UnresolvedVerification, stage, what + " could not be certified: " + s.note, {}, s.kernelStalled ? "kernel_stalled" : "sweep_interval");
      return std::nullopt;
    };
    const auto sweep = [&](const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles) {
      SweepOutcome first = verifySweep(engine, moving, movingMesh, dz, obstacles, profile, toleranceMm, reachMm, hooks, 0.0);
      if (first.verification != MasterVerification::Blocked) return first;
      // Blocked: before that is believed, ask whether it is a sheet in an obstacle (a layer of picometres left by the shadow Booleans) that the body would have to pass through.
      std::vector<MeshPayload> cleaned;
      cleaned.reserve(obstacles.size());
      int dropped = 0;
      for (const MeshPayload* o : obstacles) {
        int d = 0;
        cleaned.push_back(withoutFilmFaces(*o, dz, std::max(2 * toleranceMm, 1e-6), d));
        dropped += d;
      }
      if (dropped == 0) return first;
      std::vector<const MeshPayload*> pointers;
      for (const MeshPayload& c : cleaned) pointers.push_back(&c);
      SweepOutcome second = verifySweep(engine, moving, movingMesh, dz, pointers, profile, toleranceMm, reachMm, hooks, 0.0);
      second.note += (second.note.empty() ? "" : "; ") + std::to_string(dropped) + " obstacle face(s) ignored: the obstacle's material behind each is a sheet thinner than " + fmt(std::max(2 * toleranceMm, 1e-6)) + " mm (first sweep: " + first.note + ")";
      return second;
    };
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      const std::string name = masterToolName(pieces[i].id);
      if (auto f = record(MasterReleaseStage::MasterToWorkingMold, pieces[i].id, pieces[i].dir, sweep(builds[i].pourHalf, builds[i].pourHalfMesh, 1, {&builds[i].mesh}), pieces[i].g.label + " out of " + name)) return {std::nullopt, *f};
    }
    // The pieces and the product must not overlap one another (obstacles one at a time: the union of bodies that only touch is not trusted).
    double matingContact = 0;
    const auto interference = [&](const SolidPtr& s) {
      if (s->isEmpty() || s->volume() <= profile.clearVolumeMm3) return 0.0;
      if (!isContactFilm(exportMesh(engine, s, "Mating overlap"), s->volume(), std::max(2 * toleranceMm, 0.0))) return s->volume();
      matingContact += s->volume();
      return 0.0;
    };
    double overlap = 0;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      overlap += interference(engine.intersect(pieces[i].g.solid, part));
      for (std::size_t j = i + 1; j < pieces.size(); ++j) overlap += interference(engine.intersect(pieces[i].g.solid, pieces[j].g.solid));
    }
    if (overlap > 0)
      return {std::nullopt, failureOf(MasterOutcomeCode::BlockedRelease, MasterReleaseStage::WorkingMoldAssembly, "the assembled pieces and the product overlap by " + fmt(overlap) + " mm^3.", {}, "assembly_overlap")};

    // A first, along +u, off everything; each core along +v off B, the product and the other cores; B last, along -u, off the product.
    {
      std::vector<const MeshPayload*> others{&partMesh};
      for (std::size_t j = 1; j < pieces.size(); ++j) others.push_back(&pieces[j].g.mesh);
      if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, MasterToolId::A, pieces[0].dir, sweep(pieces[0].g.solid, pieces[0].g.mesh, 1, others), "working half A off the other pieces and the product")) return {std::nullopt, *f};
    }
    for (std::size_t k = 2; k < pieces.size(); ++k) {
      // each core in a frame where its own direction is +z; the cores still in place are obstacles, and those that leave along the same way (which come out earlier or not) too
      const Affine toCoreFrame = fromFrame(frameForAxis(pieces[k].dir));
      const auto inCoreFrame = [&](const SolidPtr& s, const char* label) {
        const SolidPtr t = engine.transform(s, toCoreFrame.m);
        return std::make_pair(t, exportMesh(engine, t, label));
      };
      const auto moving = inCoreFrame(pieces[k].g.solid, "Side core");
      const auto product = inCoreFrame(part, "Product");
      const auto bottom = inCoreFrame(pieces[1].g.solid, "Half B");
      std::vector<std::pair<SolidPtr, MeshPayload>> kept;
      for (std::size_t j = 2; j < pieces.size(); ++j) {
        const bool sameWay = pieces[j].dir[0] * pieces[k].dir[0] + pieces[j].dir[1] * pieces[k].dir[1] + pieces[j].dir[2] * pieces[k].dir[2] > 1 - 1e-9;
        if (j != k && (j > k || sameWay)) kept.push_back(inCoreFrame(pieces[j].g.solid, "Side core"));
      }
      std::vector<const MeshPayload*> others{&product.second, &bottom.second};
      for (const auto& o : kept) others.push_back(&o.second);
      if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, pieces[k].id, pieces[k].dir, sweep(moving.first, moving.second, 1, others), pieces[k].g.label + " off half B, the product and the other cores")) return {std::nullopt, *f};
    }
    if (ordered) {
      // Half B leaves along its own direction, the product leaves it the other way: each motion in a frame where it is +z (the same sweep).
      const auto inFrameOf = [&](const V3& dir, const SolidPtr& solid, const char* label) {
        const SolidPtr t = engine.transform(solid, fromFrame(frameForAxis(dir)).m);
        return std::make_pair(t, exportMesh(engine, t, label));
      };
      const auto bMoving = inFrameOf(pieces[1].dir, pieces[1].g.solid, "Half B"), bProduct = inFrameOf(pieces[1].dir, part, "Product");
      if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, MasterToolId::B, pieces[1].dir, sweep(bMoving.first, bMoving.second, 1, {&bProduct.second}), "working half B off the product")) return {std::nullopt, *f};
      const V3 backB = {-pieces[1].dir[0], -pieces[1].dir[1], -pieces[1].dir[2]};
      const auto productMoving = inFrameOf(backB, part, "Product"), bObstacle = inFrameOf(backB, pieces[1].g.solid, "Half B");
      if (auto f = record(MasterReleaseStage::ProductRelease, MasterToolId::A, pieces[0].dir, sweep(productMoving.first, productMoving.second, 1, {&bObstacle.second}), "product out of half B")) return {std::nullopt, *f};
    } else {
    if (auto f = record(MasterReleaseStage::WorkingMoldAssembly, MasterToolId::B, pieces[1].dir, sweep(pieces[1].g.solid, pieces[1].g.mesh, -1, {&partMesh}), "working half B off the product")) return {std::nullopt, *f};
    if (auto f = record(MasterReleaseStage::ProductRelease, MasterToolId::A, pieces[0].dir, sweep(part, partMesh, 1, {&pieces[1].g.mesh}), "product out of half B")) return {std::nullopt, *f};
    }
    // The product out of half A is half A off the product seen from the other body: the same relative motion, already certified above by "half A off the other pieces and the product" (an ordered mold has
    // no second sweep for it: the tilted facets of a cylinder make the two prisms differ by a film, and the one that matters is the one that moves the half).
    if (!ordered) {
      if (auto f = record(MasterReleaseStage::ProductRelease, MasterToolId::B, pieces[1].dir, sweep(part, partMesh, -1, {&pieces[0].g.mesh}), "product out of half A")) return {std::nullopt, *f};
    }

    // ---- reproduction fidelity: the pieces must leave exactly the product plus the inlet (taken away one piece at a time) ----
    throwIfCancelled(hooks);
    emit("finalizing", "measuring reproduction fidelity");
    const Bounds3 region = boundsFromCorners(pb.min.x - 1, pb.min.y - 1, pb.min.z - 1, pb.max.x + 1, pb.max.y + 1, pb.max.z + 1);
    const SolidPtr regionBox = engine.box(region);
    SolidPtr left = envBox;
    for (const Piece& p : pieces) left = engine.subtract(left, p.g.solid);
    const SolidPtr recon = engine.intersect(left, regionBox);
    const SolidPtr reference = engine.intersect(engine.unionOf({part, sprue}), regionBox);
    const SolidPtr both = engine.intersect(recon, reference);
    const double volumeOfBoth = both->isEmpty() ? 0.0 : both->volume();
    const double xorVolume = std::max(0.0, (recon->isEmpty() ? 0.0 : recon->volume()) + (reference->isEmpty() ? 0.0 : reference->volume()) - 2 * volumeOfBoth);
    // A plan cannot reproduce a model better than the model's coordinates are known: far from the origin a float32 coordinate is rounded by more than the declared tolerance, and
    // the declared tolerance is then that resolution (and says so).
    plan.fidelity.toleranceMm = std::max(profile.fidelityToleranceMm, reachMm);
    plan.fidelity.meanDeviationMm = xorVolume / std::max(meshArea(partMesh), 1e-12);
    if (!recon->isEmpty() && !reference->isEmpty())
      plan.fidelity.sampledMaxDeviationMm = sampledSurfaceDeviationMm(exportMesh(engine, recon, "Fidelity reproduction"), exportMesh(engine, reference, "Fidelity reference"), kFidelitySamples);
    plan.fidelity.measured = true;
    plan.fidelity.method = "xor-volume-per-product-area (the pieces taken from the envelope one at a time vs product + inlet)";
    {
      Bounds3 where;
      const double lost = largestMismatchMm3(engine, recon, reference, xorVolume, std::max(1e-3, 20 * reachMm), where);
      if (lost > kLostFeatureMm3) {
        MasterFailure f = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                                    "the pieces do not reproduce the product: a connected stretch of " + fmt(lost) + " mm^3 is mold where the product has none, or open where it has material (a pin, a hole or a lip lost).", {}, "lost_feature");
        f.region = where;
        return {std::nullopt, f};
      }
    }

    // ---- the contract ----
    std::string coreWaysText;
    for (std::size_t k = 2; k < pieces.size(); ++k) coreWaysText += (coreWaysText.empty() ? "" : ", ") + axisText(frame.inverse(pieces[k].dir));
    if (coreWaysText.empty()) coreWaysText = axisText(vModel);
    Affine fromModel = fromFrame(frame);
    fromModel.m[9] = -centre[0];
    fromModel.m[10] = -centre[1];
    fromModel.m[11] = -centre[2];
    const auto toModel = [&](const V3& p) { return frame.inverse({p[0] + centre[0], p[1] + centre[1], p[2] + centre[2]}); };
    plan.sourceGeometryVersion = seed.sourceGeometryVersion;
    plan.seam.kind = ordered ? "ordered" : "three-piece";
    plan.seam.pullAxis = toPoint(u);
    plan.seam.planeOffsetMm = 0;
    if (ordered)
      plan.seam.description = "two halves that leave in two directions: half A along " + axisText(u) + ", then half B along " + axisText(vModel) + "; the cut is the product's own silhouette along +u (walls parallel to u) and the faces of the product, made exactly, no side core.";
    else
    plan.seam.description = "three pieces: half A leaves along " + axisText(u) + ", then " + std::to_string(pieces.size() - 2) + " side core(s) along " + coreWaysText + ", then half B along " + axisText(scaled(u, -1)) +
                            "; A is the mold that sees out along +u, B the mold hidden from +u that sees out along -u, the cores what is seen along neither.";
    plan.masters.resize(pieces.size());
    plan.halves.resize(pieces.size());
    plan.materials.resize(pieces.size());
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      const MasterBuild& m = builds[i];
      MasterTool& tool = plan.masters[i];
      tool.id = pieces[i].id;
      tool.name = masterToolName(pieces[i].id);
      tool.mesh = m.mesh;
      tool.facts = m.facts;
      tool.printFromModel = toColumnMajor4(compose(pieces[i].toPrint, fromModel));
      tool.pourDirection = {0, 0, 1};
      tool.fillVolumeMm3 = m.fillVolume;
      tool.minimumWallMm = measuredWall[i];
      tool.registrationFeatureIds.clear();  // none: the pieces locate by their sliding faces
      tool.ventFeatureIds.clear();
      if (i == 0) tool.ventFeatureIds = {"A:inlet-post"};
      VirtualWorkingHalf& half = plan.halves[i];
      half.id = pieces[i].id;
      half.name = pieces[i].g.label;
      half.mesh = mapMesh(pieces[i].g.mesh, toModel);
      half.facts = analyzeSolidBody(half.mesh);
      half.releaseDirection = direction(pieces[i].dir);
      plan.materials[i] = estimateMasterMaterial(pieces[i].id, m.fillVolume, profile.wasteMargin, profile.workingMoldDensityGPerCm3);
    }
    // ---- the release motions again on the exported meshes (steps 076 and 077) ----
    {
      throwIfCancelled(hooks);
      emit("verifying_release", "sweeping each release motion over the exported pieces, masters and product");
      const MeshPayload productExported = mapMesh(partMesh, toModel);
      const ExportedSweep sweepExported = [&](const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles) { return sweep(moving, movingMesh, dz, obstacles); };
      const ExportedRecord recordExported = [&](MasterReleaseStage stage, MasterToolId subject, const Point3& direction, const SweepOutcome& outcome, const std::string& what) {
        const std::optional<MasterFailure> failure = record(stage, subject, V3{direction.x, direction.y, direction.z}, outcome, what);
        plan.releaseChecks.back().method = "translation-sweep on the exported meshes (single precision, as printed and cast; opposing faces extruded back over the moving solid, exact intersection)";
        return failure;
      };
      if (auto f = verifyExportedRelease(engine, plan.halves, plan.masters, productExported, toleranceMm, hooks, sweepExported, recordExported)) return {std::nullopt, *f};
    }
    if (ordered)
      plan.warnings.push_back("Two halves that leave in two directions: take half A off first (along " + axisText(u) + "), then half B (along " + axisText(vModel) + "); each half is cast in its own master.");
    else
    plan.warnings.push_back("A three-piece mold: half A, " + std::to_string(pieces.size() - 2) + " side core(s) and half B are cast in separate masters. Assemble B, put the core(s) in, then A; to release, take A off first (along " +
                            axisText(u) + "), then the core(s) (along " + coreWaysText + ", in that order), then B.");
    plan.warnings.push_back("No registration keys: the pieces locate by their sliding faces, which are parallel to the pull. Clamp them, or add keys by hand.");
    if (sliding > 0)
      plan.warnings.push_back(fmt(sliding) + " mm^2 of faces are parallel to the release motion (zero draft). They slide without interference in the digital model, but friction, adhesion and shrinkage can bind them in practice.");
    plan.residualUncertainty = {
        "Digital validation only: shrinkage, adhesion, print quality, release-agent behaviour and material properties are not modelled.",
        "Release is verified for translation, piece by piece in the order above; other release motions and any force needed were not searched or measured.",
        "Air entrapment is not assessed for a three-piece mold and no vents are generated beyond the inlet.",
        "The working-mold material, the master print material and the final cast material are three separate roles; none is assumed flexible.",
        "The mold's outer sides are straight (no draft) on a three-piece mold."};
    if (reachMm > profile.fidelityToleranceMm)
      plan.residualUncertainty.push_back("The model's coordinates are known to about " + fmt(reachMm) + " mm (float32, at its distance from the origin), so that is the reproduction tolerance of this plan, not the declared " + fmt(profile.fidelityToleranceMm) + " mm.");
    if (matingContact > 0) plan.residualUncertainty.push_back(fmt(matingContact) + " mm^3 of overlap between the assembled pieces and the product was counted as contact.");
    if (plan.fidelity.sampledMaxDeviationMm >= 0)
      plan.residualUncertainty.push_back("Farthest sampled point between the reproduced and source surfaces: " + fmt(plan.fidelity.sampledMaxDeviationMm) + " mm (finite samples, not a bound).");
    std::string volumes;
    for (const MasterBuild& m : builds) volumes += "|" + fmt(m.fillVolume);
    plan.fingerprint = "master-plan:" + finishHash(hashText(seed.seedId + "|" + seed.sourceGeometryVersion + "|three-piece|" + axisText(u) + "|" + (ordered ? axisText(vModel) : coreWaysText) + volumes));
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

BuildResult buildThreePiece(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const std::vector<V3>& coreDirections, double toleranceMm,
                            double reachMm, const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult built;
  unsigned long fault = 0;
  if (runGuarded([&] { built = buildThreePieceUnguarded(engine, seed, profile, u, coreDirections.front(), toleranceMm, reachMm, hooks, emit, false, &coreDirections); }, &fault)) return built;
  char code[24];
  std::snprintf(code, sizeof code, "0x%08lX", fault);
  BuildResult failed;
  failed.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                             std::string("the geometry kernel faulted (exception code ") + code + ") while building and verifying the three-piece mold; nothing from it was used.", {}, "kernel_fault");
  return failed;
}

BuildResult buildThreePiece(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const V3& v, double toleranceMm, double reachMm,
                            const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult built;
  unsigned long fault = 0;
  if (runGuarded([&] { built = buildThreePieceUnguarded(engine, seed, profile, u, v, toleranceMm, reachMm, hooks, emit, false); }, &fault)) return built;
  char code[24];
  std::snprintf(code, sizeof code, "0x%08lX", fault);
  BuildResult failed;
  failed.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                             std::string("the geometry kernel faulted (exception code ") + code + ") while building and verifying the three-piece mold; nothing from it was used.", {}, "kernel_fault");
  return failed;
}

BuildResult buildOrdered(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const V3& u, const V3& v, double toleranceMm, double reachMm,
                         const MasterMoldEngineHooks& hooks, const std::function<void(const char*, const std::string&)>& emit) {
  BuildResult built;
  unsigned long fault = 0;
  if (runGuarded([&] { built = buildThreePieceUnguarded(engine, seed, profile, u, v, toleranceMm, reachMm, hooks, emit, true); }, &fault)) return built;
  char code[24];
  std::snprintf(code, sizeof code, "0x%08lX", fault);
  BuildResult failed;
  failed.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None,
                             std::string("the geometry kernel faulted (exception code ") + code + ") while building and verifying the three-piece mold; nothing from it was used.", {}, "kernel_fault");
  return failed;
}

}  // namespace craft::planner

namespace craft {

using namespace planner;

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

}  // namespace craft
