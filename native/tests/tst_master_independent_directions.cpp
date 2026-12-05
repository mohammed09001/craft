// Step 050: halves that leave in two DIFFERENT directions, one after the other (a along +u first, then b), inspected with examples whose answer is known by construction and not
// by the planner. For an ordered pair of directions (a, b) a mold point can go in the half that leaves first (A) when its ray along a meets no product, and otherwise it must be in the half that
// leaves second (B), which needs its ray along b to meet no product (A is gone by then): a point blocked along both is trapped and no partition exists. So the pair is feasible only if nothing is
// trapped; that is NECESSARY, and it is symmetric in a and b (the order is a property of the construction, not of the coverage). What else a plan needs (the proof obligations, below) is
// measured here on the naive partition (A = what is free along a, B = the rest) with exact rays from voxel centres, never the leaky census sweep:
//   P1 nothing trapped;  P2 A is one connected body;  P3 B is one connected body;  and, not measured here (nothing builds the halves yet), P4 A clears the product and B along a, P5 B clears the
//   product along b, P6 the reverse assembly, P7 the interface between A and B can be made as a surface a mold can have.
// The examples: two blind holes in adjacent faces of a block (a known order: +x first, then +y), a hole in +x and one in +z, a box (one axis is enough), three blind holes on three faces (no
// pair of directions does), a hollow ball (a cavity: none). The planner is run on each, to see what its existing route (a third piece, a side core) makes of them.

#include <QtTest>

#include <array>
#include <functional>
#include <cmath>
#include <queue>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "geometry/TriangleTree.h"
#include "master/MasterCoverage.h"
#include "master/MasterTwoPart.h"
#include "master/MasterVoxels.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

using V = std::array<double, 3>;

struct Partition {
  std::size_t mold = 0, trapped = 0, a = 0, b = 0;
  int componentsA = 0, componentsB = 0;
  Bounds3 trappedAt = emptyBounds();  // where the trapped voxels are
};

Partition naivePartition(const MeshPayload& mesh, const V& first, const V& second, int resolution) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Bounds3 bounds = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (std::size_t a = 0; a < 3; ++a) {
      bounds.min[static_cast<int>(a)] = std::min(bounds.min[static_cast<int>(a)], mesh.positions[3 * i + a]);
      bounds.max[static_cast<int>(a)] = std::max(bounds.max[static_cast<int>(a)], mesh.positions[3 * i + a]);
    }
  voxels::Grid g;
  const double margin = 6, longest = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z}) + 2 * margin;
  g.voxel = longest / resolution;
  for (int a = 0; a < 3; ++a) {
    g.origin[a] = bounds.min[a] - margin;
    g.n[a] = std::max(1, static_cast<int>(std::ceil((bounds.max[a] - bounds.min[a] + 2 * margin) / g.voxel)));
  }
  const std::vector<std::uint8_t> solid = voxels::voxelise(g, positions, mesh.indices, {});
  const TriangleTree<double> tree(mesh.positions.data(), mesh.indices.data(), mesh.indices.size() / 3);
  // A voxel is blocked along d only if the ray from its centre and the rays from two points a hundredth of a voxel to the side of it all meet the surface: a centre on a wall that runs along d
  // (a hole's side) meets it by grazing, which is a fact about the ray and not about the mold.
  const auto blocked = [&](std::size_t x, std::size_t y, std::size_t z, const V& d) {
    V u{d[1], -d[0], 0};
    if (std::fabs(u[0]) + std::fabs(u[1]) < 1e-6) u = {1, 0, 0};
    const double un = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    for (double& c : u) c /= un;
    const V w{d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
    const double eps = 0.01 * g.voxel;
    const V centre{g.centre(0, static_cast<int>(x)), g.centre(1, static_cast<int>(y)), g.centre(2, static_cast<int>(z))};
    for (const V& shift : {V{0, 0, 0}, V{eps * u[0], eps * u[1], eps * u[2]}, V{eps * w[0], eps * w[1], eps * w[2]}}) {
      bool hit = false;
      tree.rayCast({centre[0] + shift[0], centre[1] + shift[1], centre[2] + shift[2]}, d, 1e-9, [&](std::uint32_t, double) {
        hit = true;
        return false;
      });
      if (!hit) return false;
    }
    return true;
  };
  std::vector<std::uint8_t> label(g.count(), 0);  // 0 solid, 1 A, 2 B, 3 trapped
  Partition p;
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        const std::size_t i = g.index(x, y, z);
        if (solid[i]) continue;
        ++p.mold;
        if (!blocked(static_cast<std::size_t>(x), static_cast<std::size_t>(y), static_cast<std::size_t>(z), first)) { label[i] = 1; ++p.a; }
        else if (!blocked(static_cast<std::size_t>(x), static_cast<std::size_t>(y), static_cast<std::size_t>(z), second)) { label[i] = 2; ++p.b; }
        else {
          label[i] = 3;
          ++p.trapped;
          for (int a = 0; a < 3; ++a) {
            const double c = g.centre(a, a == 0 ? x : a == 1 ? y : z);
            p.trappedAt.min[a] = std::min(p.trappedAt.min[a], c);
            p.trappedAt.max[a] = std::max(p.trappedAt.max[a], c);
          }
        }
      }
  for (const std::uint8_t which : {std::uint8_t{1}, std::uint8_t{2}}) {
    std::vector<std::uint8_t> seen(g.count(), 0);
    int components = 0;
    for (int z = 0; z < g.n[2]; ++z)
      for (int y = 0; y < g.n[1]; ++y)
        for (int x = 0; x < g.n[0]; ++x) {
          const std::size_t i = g.index(x, y, z);
          if (label[i] != which || seen[i]) continue;
          ++components;
          std::queue<std::array<int, 3>> open;
          open.push({x, y, z});
          seen[i] = 1;
          while (!open.empty()) {
            const auto c = open.front();
            open.pop();
            const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            for (const auto& s : steps) {
              const int nx = c[0] + s[0], ny = c[1] + s[1], nz = c[2] + s[2];
              if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
              const std::size_t n = g.index(nx, ny, nz);
              if (label[n] != which || seen[n]) continue;
              seen[n] = 1;
              open.push({nx, ny, nz});
            }
          }
        }
    (which == 1 ? p.componentsA : p.componentsB) = components;
  }
  return p;
}


struct Constructed {
  std::size_t mold = 0, a = 0, b = 0;
  int componentsA = 0, componentsB = 0;
  std::size_t aBlockedAlongFirst = 0;   // P4: an A voxel whose ray along the first direction meets the product
  std::size_t bFrontOfA = 0;            // P4: an A voxel with a B voxel in front of it along the first direction (A would hit B)
  std::size_t bBlockedAlongSecond = 0;  // P5: a B voxel whose ray along the second direction meets the product
};

/// A partition made by hand, for axis-aligned directions: B is what the first direction cannot reach (blocked by the product) together with `extra` (a region of mold that the first direction
/// could reach but is given to B so that B is connected), and A is the rest. Then the obligations are measured on it with exact rays.
Constructed constructedPartition(const MeshPayload& mesh, int firstAxis, int secondAxis, const std::function<bool(const V&)>& extra, int resolution) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Bounds3 bounds = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (std::size_t a = 0; a < 3; ++a) {
      bounds.min[static_cast<int>(a)] = std::min(bounds.min[static_cast<int>(a)], mesh.positions[3 * i + a]);
      bounds.max[static_cast<int>(a)] = std::max(bounds.max[static_cast<int>(a)], mesh.positions[3 * i + a]);
    }
  voxels::Grid g;
  const double margin = 6, longest = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z}) + 2 * margin;
  g.voxel = longest / resolution;
  for (int a = 0; a < 3; ++a) {
    g.origin[a] = bounds.min[a] - margin;
    g.n[a] = std::max(1, static_cast<int>(std::ceil((bounds.max[a] - bounds.min[a] + 2 * margin) / g.voxel)));
  }
  const std::vector<std::uint8_t> solid = voxels::voxelise(g, positions, mesh.indices, {});
  const TriangleTree<double> tree(mesh.positions.data(), mesh.indices.data(), mesh.indices.size() / 3);
  const V d1 = firstAxis == 0 ? V{1, 0, 0} : firstAxis == 1 ? V{0, 1, 0} : V{0, 0, 1}, d2 = secondAxis == 0 ? V{1, 0, 0} : secondAxis == 1 ? V{0, 1, 0} : V{0, 0, 1};
  const auto blocked = [&](int x, int y, int z, const V& d) {
    const V centre{g.centre(0, x), g.centre(1, y), g.centre(2, z)};
    const double eps = 0.01 * g.voxel;
    const V u = d[0] != 0 ? V{0, 1, 0} : V{1, 0, 0}, w = d[2] != 0 ? V{0, 1, 0} : V{0, 0, 1};
    for (const V& shift : {V{0, 0, 0}, V{eps * u[0], eps * u[1], eps * u[2]}, V{eps * w[0], eps * w[1], eps * w[2]}}) {
      bool hit = false;
      tree.rayCast({centre[0] + shift[0], centre[1] + shift[1], centre[2] + shift[2]}, d, 1e-9, [&](std::uint32_t, double) {
        hit = true;
        return false;
      });
      if (!hit) return false;
    }
    return true;
  };
  std::vector<std::uint8_t> label(g.count(), 0);  // 1 A, 2 B
  Constructed c;
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        const std::size_t i = g.index(x, y, z);
        if (solid[i]) continue;
        ++c.mold;
        const bool toB = blocked(x, y, z, d1) || extra({g.centre(0, x), g.centre(1, y), g.centre(2, z)});
        label[i] = toB ? 2 : 1;
        if (toB) {
          ++c.b;
          if (blocked(x, y, z, d2)) ++c.bBlockedAlongSecond;
        } else {
          ++c.a;
          if (blocked(x, y, z, d1)) ++c.aBlockedAlongFirst;
        }
      }
  // an A voxel with a B voxel ahead of it along the first direction: the first half would run into the second
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        if (label[g.index(x, y, z)] != 1) continue;
        int p[3] = {x, y, z};
        bool ahead = false;
        for (int k = p[firstAxis] + 1; k < g.n[firstAxis] && !ahead; ++k) {
          p[firstAxis] = k;
          ahead = label[g.index(p[0], p[1], p[2])] == 2;
        }
        if (ahead) ++c.bFrontOfA;
      }
  for (const std::uint8_t which : {std::uint8_t{1}, std::uint8_t{2}}) {
    std::vector<std::uint8_t> seen(g.count(), 0);
    int components = 0;
    for (int z = 0; z < g.n[2]; ++z)
      for (int y = 0; y < g.n[1]; ++y)
        for (int x = 0; x < g.n[0]; ++x) {
          if (label[g.index(x, y, z)] != which || seen[g.index(x, y, z)]) continue;
          ++components;
          std::queue<std::array<int, 3>> open;
          open.push({x, y, z});
          seen[g.index(x, y, z)] = 1;
          while (!open.empty()) {
            const auto q = open.front();
            open.pop();
            const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            for (const auto& st : steps) {
              const int nx = q[0] + st[0], ny = q[1] + st[1], nz = q[2] + st[2];
              if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
              const std::size_t n = g.index(nx, ny, nz);
              if (label[n] != which || seen[n]) continue;
              seen[n] = 1;
              open.push({nx, ny, nz});
            }
          }
        }
    (which == 1 ? c.componentsA : c.componentsB) = components;
  }
  return c;
}

}  // namespace

class TstMasterIndependentDirections : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload blockWithHoles(bool x, bool y, bool z) {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    if (x) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));   // opens on +x
    if (y) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));     // opens on +y
    if (z) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));    // opens on +z
    return engine_->meshFromSolid(part, {}, "block with blind holes");
  }

  MeshPayload hollowBall() { return engine_->meshFromSolid(engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0})), {}, "hollow ball"); }

  void report(const char* name, const MeshPayload& mesh, const V& a, const V& b, const char* label) {
    const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(positions, mesh.indices, 6.0, 96, 96, {});
    const Partition ab = naivePartition(mesh, a, b, 48), ba = naivePartition(mesh, b, a, 48);
    MasterProcessProfile off;
    off.allowSideCores = false;
    const MasterMoldOutcome with = planTwoPartMasters(*engine_, seedFor(mesh, name));
    const MasterMoldOutcome without = planTwoPartMasters(*engine_, seedFor(mesh, name), off);
    qInfo("%-34s label: %s", name, label);
    qInfo("    census (leans toward free): best opposite pair traps %.4f %% of the mold, best any pair %.4f %%", 100 * c.bestOpposing.trappedFraction, 100 * c.best.trappedFraction);
    qInfo("    exact rays, A = free along (%.0f,%.0f,%.0f), B = the rest: mold %zu voxels, trapped %zu, A %zu in %d piece(s), B %zu in %d piece(s)", a[0], a[1], a[2], ab.mold, ab.trapped, ab.a, ab.componentsA, ab.b, ab.componentsB);
    if (ab.trapped > 0) qInfo("    trapped voxels lie in x %.2f..%.2f, y %.2f..%.2f, z %.2f..%.2f", ab.trappedAt.min.x, ab.trappedAt.max.x, ab.trappedAt.min.y, ab.trappedAt.max.y, ab.trappedAt.min.z, ab.trappedAt.max.z);
    qInfo("    the other order (B first):  trapped %zu, A %zu in %d piece(s), B %zu in %d piece(s)", ba.trapped, ba.a, ba.componentsA, ba.b, ba.componentsB);
    qInfo("    planner, side cores allowed: %s; side cores off: %s", with.success() ? ("planned, " + std::to_string(with.plan->masters.size()) + " pieces, " + with.plan->seam.kind).c_str() : ("refused, " + describe(with).substr(0, 60)).c_str(),
          without.success() ? "planned in two" : (without.failure ? (without.failure->code == MasterOutcomeCode::WitnessedObstruction ? "witnessed obstruction" : "no plan") : "no result"));
    if (!without.success() && without.failure) qInfo("        side cores off: %s / %s", masterOutcomeCodeName(without.failure->code), without.failure->subcode.c_str());
  }

 private slots:
  void blocksWithBlindHolesInAdjacentFacesHaveAKnownOrderAndNaiveHalvesThatAreNotOneBodyEach() {
    const MeshPayload m = blockWithHoles(true, true, false);
    report("two holes, +x and +y", m, {1, 0, 0}, {0, 1, 0}, "feasible by construction: A leaves +x first, then B leaves +y");
    const Partition p = naivePartition(m, {1, 0, 0}, {0, 1, 0}, 48);
    QCOMPARE(p.trapped, std::size_t(0));                          // P1 holds: nothing is blocked both ways
    QVERIFY2(p.componentsA >= 1 && p.componentsB >= 1, "a half is empty");
    QVERIFY2(p.componentsA > 1 || p.componentsB > 1, "the naive halves were each one body: the example does not show the obstruction to P2/P3");
    // no single axis does: the best opposite pair of the census traps mold, the best of any pair does not
    const std::vector<float> positions(m.positions.begin(), m.positions.end());
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(positions, m.indices, 6.0, 96, 96, {});
    QVERIFY(c.bestOpposing.trappedFraction > 1e-3);
    QVERIFY(c.best.trappedMm3 <= 1e-3 * c.moldVolumeMm3);
    // the symmetric statement: the other order traps nothing either, so coverage cannot tell the orders apart
    QCOMPARE(naivePartition(m, {0, 1, 0}, {1, 0, 0}, 48).trapped, std::size_t(0));
  }


  void aConnectedOrderedPartitionExistsForTheAdjacentHolesAndSatisfiesTheObligationsItCanBeMeasuredOn() {
    // The naive halves leave B in two pieces (the mold of the +y hole, and the mold behind the block along +x, which only touch through mold the first direction can reach). B may take more:
    // A leaves along +x, so B can be given any mold behind (smaller x than) a point it already holds on the same line. Giving it the slab of mold above the block's +y face, behind its +x face,
    // joins the two. The same obstruction is measured again on that partition: P1 and P4 and P5 by exact rays, P2 and P3 by components.
    const MeshPayload m = blockWithHoles(true, true, false);
    const Constructed c = constructedPartition(m, 0, 1, [](const V& p) { return p[1] > 15.0 && p[0] < 15.0; }, 48);
    qInfo("adjacent holes, a slab joined to B: mold %zu, A %zu in %d piece(s), B %zu in %d piece(s); A voxels blocked along +x %zu, A voxels with B ahead of them along +x %zu, B voxels blocked along +y %zu",
          c.mold, c.a, c.componentsA, c.b, c.componentsB, c.aBlockedAlongFirst, c.bFrontOfA, c.bBlockedAlongSecond);
    QCOMPARE(c.componentsA, 1);
    QCOMPARE(c.componentsB, 1);
    QCOMPARE(c.aBlockedAlongFirst, std::size_t(0));
    QCOMPARE(c.bFrontOfA, std::size_t(0));
    QCOMPARE(c.bBlockedAlongSecond, std::size_t(0));
    // the slab alone, the closure rule broken (A given the mold behind a B voxel), is caught: take the slab only where it is in front
    const Constructed bad = constructedPartition(m, 0, 1, [](const V& p) { return p[1] > 15.0 && p[0] > 0.0 && p[0] < 15.0; }, 48);
    QVERIFY2(bad.bFrontOfA > 0 || bad.componentsB > 1, "a partition that breaks the rule was not seen to");
  }

  void theSameHoldsForAHoleInPlusXAndOneInPlusZ() {
    const MeshPayload m = blockWithHoles(true, false, true);
    const Constructed c = constructedPartition(m, 0, 2, [](const V& p) { return p[2] > 15.0 && p[0] < 15.0; }, 48);
    qInfo("holes +x and +z, a slab joined to B: mold %zu, A %zu in %d piece(s), B %zu in %d piece(s); A blocked %zu, B ahead of A %zu, B blocked along +z %zu", c.mold, c.a, c.componentsA, c.b, c.componentsB,
          c.aBlockedAlongFirst, c.bFrontOfA, c.bBlockedAlongSecond);
    QCOMPARE(c.componentsA, 1);
    QCOMPARE(c.componentsB, 1);
    QCOMPARE(c.aBlockedAlongFirst, std::size_t(0));
    QCOMPARE(c.bFrontOfA, std::size_t(0));
    QCOMPARE(c.bBlockedAlongSecond, std::size_t(0));
  }

  void aHoleInPlusXAndOneInPlusZIsTheSameKindOfCase() {
    const MeshPayload m = blockWithHoles(true, false, true);
    report("two holes, +x and +z", m, {1, 0, 0}, {0, 0, 1}, "feasible by construction: A leaves +x first, then B leaves +z");
    QCOMPARE(naivePartition(m, {1, 0, 0}, {0, 0, 1}, 48).trapped, std::size_t(0));
  }

  void aBoxNeedsOnlyOneAxisAndAHollowBallNoPairWorks() {
    const MeshPayload b = box(30, 20, 40);
    report("box", b, {0, 0, 1}, {0, 0, -1}, "one axis is enough (opposite directions)");
    QCOMPARE(naivePartition(b, {0, 0, 1}, {0, 0, -1}, 48).trapped, std::size_t(0));
    const MeshPayload ball = hollowBall();
    report("hollow ball", ball, {1, 0, 0}, {0, 1, 0}, "infeasible for every pair: an enclosed cavity");
    QVERIFY(naivePartition(ball, {1, 0, 0}, {0, 1, 0}, 48).trapped > 0);
    QVERIFY(naivePartition(ball, {0, 0, 1}, {0, 0, -1}, 48).trapped > 0);
  }

  void threeBlindHolesOnThreeFacesAreTrappedForEveryPairOfAxisDirections() {
    const MeshPayload m = blockWithHoles(true, true, true);
    report("three holes, +x +y +z", m, {1, 0, 0}, {0, 1, 0}, "infeasible for every pair of directions: each hole is free along its own axis only");
    const V dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int i = 0; i < 6; ++i)
      for (int j = i + 1; j < 6; ++j) QVERIFY2(naivePartition(m, dirs[i], dirs[j], 40).trapped > 0, (std::to_string(i) + "," + std::to_string(j)).c_str());
  }
};

QTEST_GUILESS_MAIN(TstMasterIndependentDirections)
#include "tst_master_independent_directions.moc"
