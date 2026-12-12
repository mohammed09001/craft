// How far the voxel census can be trusted (step 039). The census marks a mold voxel "free along d" when a layer-by-layer sweep reaches the edge of the grid without meeting a solid voxel, with
// the ray allowed to slip between the two voxels it lies between (leaning toward free). The real question for a mold voxel is whether the straight ray from its centre along d meets the product's
// surface. Here every sampled mold voxel is asked both ways (the exact way with the triangle tree), for axis, diagonal and oblique directions, on thick and thin shapes, and the disagreement is counted:
//   leaked   the census says free, the ray meets the surface (the census under-counts mold that is trapped: the way it is meant to lean),
//   false    the census says blocked, the ray is clear (the census over-counts trapped mold: the way that would make a witnessed obstruction wrong).
// The figures are measured, printed, and bounded; the bounds are the ones the census may be given in the planner.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "geometry/TriangleTree.h"
#include "master/MasterVoxels.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Agreement {
  std::size_t sampled = 0, bothBlocked = 0, bothFree = 0, leaked = 0, falseBlocked = 0;
  double leakShareOfBlocked() const {  // of the voxels whose ray really meets the surface, how many the census called free
    const std::size_t blocked = bothBlocked + leaked;
    return blocked ? static_cast<double>(leaked) / static_cast<double>(blocked) : 0.0;
  }
  double falseShareOfBlocked() const {  // of the voxels the census called blocked, how many are in fact clear
    const std::size_t called = bothBlocked + falseBlocked;
    return called ? static_cast<double>(falseBlocked) / static_cast<double>(called) : 0.0;
  }
};

/// The census's sweep with the opposite lean: a voxel is free only when every voxel its ray may pass through next is free (the production sweep asks for any). A measurement, not the planner's rule.
std::vector<std::uint8_t> strictFreeAlong(const voxels::Grid& g, const std::vector<std::uint8_t>& solid, const std::array<double, 3>& d) {
  int major = 0;
  for (int a = 1; a < 3; ++a)
    if (std::fabs(d[static_cast<std::size_t>(a)]) > std::fabs(d[static_cast<std::size_t>(major)])) major = a;
  const int minorA = (major + 1) % 3, minorB = (major + 2) % 3;
  const int sign = d[static_cast<std::size_t>(major)] > 0 ? 1 : -1;
  const double slopeA = d[static_cast<std::size_t>(minorA)] / std::fabs(d[static_cast<std::size_t>(major)]), slopeB = d[static_cast<std::size_t>(minorB)] / std::fabs(d[static_cast<std::size_t>(major)]);
  const int offA[2] = {static_cast<int>(std::floor(slopeA)), static_cast<int>(std::ceil(slopeA))}, offB[2] = {static_cast<int>(std::floor(slopeB)), static_cast<int>(std::ceil(slopeB))};
  const int countA = offA[0] == offA[1] ? 1 : 2, countB = offB[0] == offB[1] ? 1 : 2;
  std::vector<std::uint8_t> freeVox(g.count(), 0);
  const int start = sign > 0 ? g.n[major] - 1 : 0, stop = sign > 0 ? -1 : g.n[major];
  for (int k = start; k != stop; k -= sign)
    for (int b = 0; b < g.n[minorB]; ++b)
      for (int a = 0; a < g.n[minorA]; ++a) {
        int c[3];
        c[major] = k;
        c[minorA] = a;
        c[minorB] = b;
        const std::size_t here = g.index(c[0], c[1], c[2]);
        if (solid[here]) continue;
        const int nk = k + sign;
        bool freeRay = nk < 0 || nk >= g.n[major];
        if (!freeRay) {
          freeRay = true;
          for (int ia = 0; ia < countA; ++ia)
            for (int ib = 0; ib < countB; ++ib) {
              const int na = a + offA[ia], nb = b + offB[ib];
              if (na < 0 || na >= g.n[minorA] || nb < 0 || nb >= g.n[minorB]) continue;  // out of the grid sideways: escaped, as in the production sweep
              int n[3];
              n[major] = nk;
              n[minorA] = na;
              n[minorB] = nb;
              if (!freeVox[g.index(n[0], n[1], n[2])]) freeRay = false;
            }
        }
        if (freeRay) freeVox[here] = 1;
      }
  return freeVox;
}

Agreement compare(const MeshPayload& mesh, int resolution, const std::vector<std::array<double, 3>>& directions, int stride, bool strict = false) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Bounds3 b = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (int a = 0; a < 3; ++a) {
      b.min[a] = std::min(b.min[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
      b.max[a] = std::max(b.max[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
    }
  voxels::Grid g;
  const double margin = 6, longest = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z}) + 2 * margin;
  g.voxel = longest / resolution;
  for (int a = 0; a < 3; ++a) {
    g.origin[a] = b.min[a] - margin;
    g.n[a] = std::max(1, static_cast<int>(std::ceil((b.max[a] - b.min[a] + 2 * margin) / g.voxel)));
  }
  const std::vector<std::uint8_t> solid = voxels::voxelise(g, positions, mesh.indices, {});
  const TriangleTree<double> tree(mesh.positions.data(), mesh.indices.data(), mesh.indices.size() / 3);
  Agreement out;
  for (const auto& direction : directions) {
    const double len = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    const std::array<double, 3> d{direction[0] / len, direction[1] / len, direction[2] / len};
    const std::vector<std::uint8_t> freeVox = strict ? strictFreeAlong(g, solid, d) : voxels::freeAlong(g, solid, d);
    std::size_t counter = 0;
    for (int z = 0; z < g.n[2]; ++z)
      for (int y = 0; y < g.n[1]; ++y)
        for (int x = 0; x < g.n[0]; ++x) {
          const std::size_t index = g.index(x, y, z);
          if (solid[index] || (counter++ % static_cast<std::size_t>(stride)) != 0) continue;
          bool hit = false;
          tree.rayCast({g.centre(0, x), g.centre(1, y), g.centre(2, z)}, d, 1e-9, [&](std::uint32_t, double) {
            hit = true;
            return false;
          });
          const bool census = freeVox[index] != 0;
          ++out.sampled;
          if (hit && !census) ++out.bothBlocked;
          else if (!hit && census) ++out.bothFree;
          else if (hit && census) ++out.leaked;
          else ++out.falseBlocked;
        }
  }
  return out;
}

std::vector<std::array<double, 3>> axes() { return {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}; }
std::vector<std::array<double, 3>> diagonals() {
  std::vector<std::array<double, 3>> d;
  for (const double x : {-1.0, 1.0})
    for (const double y : {-1.0, 1.0})
      for (const double z : {-1.0, 1.0}) d.push_back({x, y, z});
  return d;
}
std::vector<std::array<double, 3>> obliques() { return {{0.3, -0.8, 0.5}, {-0.62, 0.1, -0.77}, {0.9, 0.2, 0.1}, {0.05, 0.4, -0.9}, {-0.7, -0.7, 0.14}, {0.5, 0.86, -0.05}}; }

}  // namespace

class TstMasterVoxelAgreement : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MeshPayload mesh(const SolidPtr& s) { return engine_->meshFromSolid(s, {}, "shape"); }
  SolidPtr box(double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); }

  void report(const char* shape, const char* directions, const Agreement& a) {
    qInfo("%-24s %-10s %7zu voxels: ray clear and census free %7zu, both blocked %6zu, LEAKED (census free, ray blocked) %5zu = %5.2f %% of the blocked, FALSE (census blocked, ray clear) %4zu = %5.2f %% of the census's blocked", shape, directions, a.sampled, a.bothFree, a.bothBlocked,
          a.leaked, 100 * a.leakShareOfBlocked(), a.falseBlocked, 100 * a.falseShareOfBlocked());
  }

 private slots:
  void theCensusOnShapesWithWallsThickerThanAVoxelAgreesWithTheRayAndLeansTowardFree() {
    struct Shape {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Shape> shapes = {{"block with a pocket", mesh(engine_->subtract(box(0, 0, 0, 50, 40, 30), box(15, 10, 12, 35, 30, 40)))},
                                       {"sphere", sphere(25, 24, 48)},
                                       {"ring", torus(25, 8, 48, 24)},
                                       {"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)},
                                       {"block with a slot", mesh(engine_->subtract(box(0, 0, 0, 50, 40, 30), box(20, -1, 5, 24, 41, 31)))}};
    double worstOblique = 0;
    for (const Shape& shape : shapes) {
      const Agreement ax = compare(shape.mesh, 64, axes(), 5), di = compare(shape.mesh, 64, diagonals(), 5), ob = compare(shape.mesh, 64, obliques(), 5);
      report(shape.name, "axes", ax);
      report(shape.name, "diagonals", di);
      report(shape.name, "oblique", ob);
      if (std::string(shape.name) == "block with a pocket") {
        for (const auto& d : obliques()) {
          const Agreement one = compare(shape.mesh, 64, {d}, 5), strict = compare(shape.mesh, 64, {d}, 5, true);
          qInfo("   oblique (%.2f %.2f %.2f): census leaks %5.2f %% of the blocked, false %.2f %%;   the stricter sweep (all neighbours free) leaks %5.2f %%, false %5.2f %%", d[0], d[1], d[2], 100 * one.leakShareOfBlocked(), 100 * one.falseShareOfBlocked(), 100 * strict.leakShareOfBlocked(), 100 * strict.falseShareOfBlocked());
        }
      }
      // The measured bounds. A voxel the census calls blocked is one the ray finds blocked (false: none in most cases, 0.04 % at most, on the ring's diagonals; bounded at 2 %). Along the six axes it leaks nothing on flat-faced shapes and about half a per cent where a ray grazes a curve, along the eight
      // cube diagonals a few per cent, along any other direction up to four fifths of the blocked voxels (the ray may pass through either of the two voxels it lies between at each layer, and slips through).
      for (const Agreement* a : {&ax, &di, &ob}) {
        QVERIFY2(a->sampled > 1000, shape.name);
        QVERIFY2(a->falseShareOfBlocked() < 0.02, qPrintable(QString("%1: %2 of what the census calls blocked is clear").arg(shape.name).arg(a->falseShareOfBlocked())));
      }
      QVERIFY2(ax.leakShareOfBlocked() < 0.01, qPrintable(QString("%1: along an axis %2 leaked").arg(shape.name).arg(ax.leakShareOfBlocked())));
      QVERIFY2(di.leakShareOfBlocked() < 0.05, qPrintable(QString("%1: along a cube diagonal %2 leaked").arg(shape.name).arg(di.leakShareOfBlocked())));
      QVERIFY2(ob.leakShareOfBlocked() < 0.85, qPrintable(QString("%1: along an oblique direction %2 leaked").arg(shape.name).arg(ob.leakShareOfBlocked())));
      worstOblique = std::max(worstOblique, ob.leakShareOfBlocked());
    }
    qInfo("the worst leak along an oblique direction over these shapes: %.1f %% of the blocked voxels", 100 * worstOblique);
  }

  void aWallThinnerThanAVoxelIsNotSeenAtAllAndTheCensusLeaksBehindIt() {
    // A cup: floor and walls 0.05 mm thick in a grid whose voxel is about 0.8 mm (and whose first voxel centre lies 0.09 mm from the part's edge, so that no centre falls in a wall: at 0.3 mm one did and the walls were seen). A voxel is solid when its centre is inside, so the walls mostly vanish and the inside of the cup is called free along every direction
    // the ray in fact meets a wall. This is the limit of the census, not an error of the sweep: it is the figure that says when the census is not evidence of anything.
    const SolidPtr cup = engine_->subtract(box(0, 0, 0, 40, 40, 30), box(0.05, 0.05, 0.05, 39.95, 39.95, 31));
    const MeshPayload m = mesh(cup);
    const Agreement ax = compare(m, 64, {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}}, 3);  // sideways: through a wall
    report("thin-walled cup", "sideways", ax);
    QVERIFY2(ax.leakShareOfBlocked() > 0.5, qPrintable(QString("only %1 of the voxels behind a thin wall leaked: the case does not show the limit").arg(ax.leakShareOfBlocked())));
    const Agreement up = compare(m, 64, {{0, 0, 1}}, 3);  // out of the open top: clear
    report("thin-walled cup", "open top", up);
    QVERIFY(up.falseShareOfBlocked() < 0.02);
  }

  void aGapNarrowerThanAVoxelBetweenTwoWallsDoesNotChangeWhatTheCensusCallsBlocked() {
    // Two slabs 20 mm thick with a 0.4 mm gap between them: nothing passes through the gap at the census's resolution and the ray from a voxel behind either slab is blocked by the slab itself; the gap leaks
    // only for rays that run along it, which a voxel cannot represent.
    const SolidPtr slabs = engine_->unionOf({box(0, 0, 0, 20, 40, 30), box(20.4, 0, 0, 40.4, 40, 30)});
    const Agreement ax = compare(mesh(slabs), 64, axes(), 4);
    report("two slabs, 0.4 mm gap", "axes", ax);
    QVERIFY(ax.falseShareOfBlocked() < 0.02);
  }
};

QTEST_APPLESS_MAIN(TstMasterVoxelAgreement)
#include "tst_master_voxel_agreement.moc"
