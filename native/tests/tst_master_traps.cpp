// Step 049: trapped mold judged where it is and how thick it is, not by its share of the product's volume. Analytic cases with the trapped volume and the gap known:
//   a film       two blocks 0.05 mm apart over their whole faces: much volume, a gap far under the contact tolerance, no obstruction;
//   a wedge      a gap closing to a knife edge: thin where it is under the tolerance, real where it is wider, and the region says how far it is real;
//   a tunnel     a 0.5 mm tunnel through a large block: almost no volume, a gap above the tolerance all along it, an obstruction;
//   an undercut  a hook: a real pocket a few millimetres thick.
// The old test (the trapped share of the product's volume at most 1e-4: `provablyFreeFraction`) is computed beside the new one to show where they disagree.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSplit.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

constexpr double kThin = 0.1;  // the planner's thin-column tolerance (`thinColumnToleranceMm`)
constexpr double kOldShare = 1e-4;  // `provablyFreeFraction`

std::vector<float> floats(const MeshPayload& m) { return std::vector<float>(m.positions.begin(), m.positions.end()); }

/// A hexahedron with a flat top at z = top and a bottom plane that rises from `lowAtX0` at x = 0 to `lowAtX1` at x = length: a block whose underside is tilted.
MeshPayload tiltedBlock(double length, double width, double lowAtX0, double lowAtX1, double top) {
  MeshPayload m;
  m.positions = {0,      0,     lowAtX0, length, 0,     lowAtX1, length, width, lowAtX1, 0,      width, lowAtX0,  // bottom (0..3)
                 0,      0,     top,     length, 0,     top,     length, width, top,     0,      width, top};      // top (4..7)
  m.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7};
  return m;
}

MeshPayload together(const MeshPayload& a, const MeshPayload& b) {
  MeshPayload m = a;
  const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
  m.positions.insert(m.positions.end(), b.positions.begin(), b.positions.end());
  for (const std::uint32_t i : b.indices) m.indices.push_back(base + i);
  return m;
}

MeshPayload moved(MeshPayload m, double dx, double dy, double dz) {
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    m.positions[3 * i] += dx;
    m.positions[3 * i + 1] += dy;
    m.positions[3 * i + 2] += dz;
  }
  return m;
}

}  // namespace

class TstMasterTraps : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  double productVolume(const MeshPayload& m) { return engine_->solidFromMesh(m, 5e-7, "product")->volume(); }

 private slots:
  void aFilmOverAWholeFaceIsMuchVolumeAndNoObstruction() {
    // two blocks 40 x 40 x 5, 0.05 mm apart
    const MeshPayload mesh = together(moved(box(40, 40, 5), 0, 0, 0), moved(box(40, 40, 5), 0, 0, 5.05));
    const double volume = productVolume(mesh);
    const TrapClassification c = classifyTrappedMold(floats(mesh), mesh.indices, {0, 0, 1}, 160, kThin, {});
    const double truth = 40 * 40 * 0.05;
    qInfo("film: %zu region(s), thin %d real %d, thickest %.4f mm, volume %.2f mm^3 (true %.2f) = %.2e of the product (the old test frees an axis under %.0e)", c.regions.size(), c.thinRegions, c.realRegions, c.thickestGapMm,
          c.thinMm3 + c.realMm3, truth, (c.thinMm3 + c.realMm3) / volume, kOldShare);
    QCOMPARE(c.regions.size(), std::size_t(1));
    QCOMPARE(c.realRegions, 0);
    QVERIFY(c.freeWithinTolerance());
    QVERIFY(std::fabs(c.thickestGapMm - 0.05) < 1e-3);
    QVERIFY(std::fabs(c.thinMm3 - truth) < 0.03 * truth);
    QVERIFY((c.thinMm3 + c.realMm3) / volume > kOldShare);  // the old test would have called the axis trapped
  }

  void aWedgeClosingToAKnifeEdgeIsThinWhereItIsThinAndRealWhereItIsNot() {
    // a flat block, and over it a block whose underside rises from touching (0 mm) at x = 0 to G at x = 40
    const MeshPayload lower = box(40, 40, 5);
    for (const double G : {0.08, 0.5}) {
      const MeshPayload mesh = together(lower, moved(tiltedBlock(40, 40, 0, G, 5), 0, 0, 5.0));
      const TrapClassification c = classifyTrappedMold(floats(mesh), mesh.indices, {0, 0, 1}, 200, kThin, {});
      const double truth = 0.5 * G * 40 * 40;
      qInfo("wedge to %.2f mm: %zu region(s), thin %d real %d, thickest %.3f mm, volume %.2f mm^3 (true %.2f)", G, c.regions.size(), c.thinRegions, c.realRegions, c.thickestGapMm, c.thinMm3 + c.realMm3, truth);
      QCOMPARE(c.regions.size(), std::size_t(1));
      QVERIFY(std::fabs(c.thickestGapMm - G) < 0.02 * G + 0.005);
      QVERIFY((c.thinMm3 + c.realMm3) > 0.9 * truth && (c.thinMm3 + c.realMm3) < 1.1 * truth);
      if (G <= kThin) QVERIFY(c.freeWithinTolerance());
      else {
        QCOMPARE(c.realRegions, 1);
        QVERIFY(!c.freeWithinTolerance());
        QVERIFY(c.regions.front().widestAt.x > 30);  // the widest of it is at the open end of the wedge
      }
    }
  }

  void aHalfMillimetreTunnelThroughALargeBlockIsAnObstructionTheShareOfVolumeDoesNotSee() {
    // a block 100 x 100 x 30 with a square tunnel 0.5 x 0.5 along x, through it: trapped along z (the tunnel is under and over the block)
    SolidPtr block = engine_->box({{0, 0, 0}, {100, 100, 30}});
    block = engine_->subtract(block, engine_->box({{-1, 49.75, 14.75}, {101, 50.25, 15.25}}));
    const MeshPayload mesh = engine_->meshFromSolid(block, {}, "tunnel");
    const double volume = productVolume(mesh);
    const TrapClassification c = classifyTrappedMold(floats(mesh), mesh.indices, {0, 0, 1}, 400, kThin, {});
    const double truth = 0.5 * 0.5 * 100;
    qInfo("tunnel: %zu region(s), thin %d real %d, thickest %.3f mm, volume %.2f mm^3 (true %.2f) = %.2e of the product (the old test frees an axis under %.0e)", c.regions.size(), c.thinRegions, c.realRegions, c.thickestGapMm,
          c.thinMm3 + c.realMm3, truth, (c.thinMm3 + c.realMm3) / volume, kOldShare);
    QVERIFY((c.thinMm3 + c.realMm3) / volume < kOldShare);  // the old test would have called the axis free
    QCOMPARE(c.realRegions, 1);
    QVERIFY(!c.freeWithinTolerance());
    QVERIFY(std::fabs(c.thickestGapMm - 0.5) < 0.02);
    QVERIFY(std::fabs(c.regions.front().widestAt.z - 15.0) < 0.3);
  }

  void aRealUndercutIsRealWhateverItsShare() {
    // a block with a 6 mm slot through its middle, along x: trapped along z, 6 mm thick
    SolidPtr block = engine_->box({{0, 0, 0}, {40, 40, 30}});
    block = engine_->subtract(block, engine_->box({{-1, 5, 12}, {41, 35, 18}}));
    const MeshPayload mesh = engine_->meshFromSolid(block, {}, "slot");
    const TrapClassification c = classifyTrappedMold(floats(mesh), mesh.indices, {0, 0, 1}, 160, kThin, {});
    QCOMPARE(c.realRegions, 1);
    QVERIFY(std::fabs(c.thickestGapMm - 6.0) < 1e-3);
    QVERIFY(std::fabs(c.realMm3 - 30 * 40 * 6) < 0.05 * 30 * 40 * 6);
    // along x the slot is open
    const TrapClassification open = classifyTrappedMold(floats(mesh), mesh.indices, {1, 0, 0}, 160, kThin, {});
    QVERIFY(open.freeWithinTolerance() && open.regions.empty());
  }

  void theRegionsDoNotDependOnHowTheShapeIsTurned() {
    SolidPtr block = engine_->box({{0, 0, 0}, {100, 100, 30}});
    block = engine_->subtract(block, engine_->box({{-1, 49.75, 14.75}, {101, 50.25, 15.25}}));
    MeshPayload mesh = engine_->meshFromSolid(block, {}, "tunnel");
    MeshPayload axis;
    axis.positions = {0, 0, 1};
    rotate(mesh, 1, 2, 3, 37);
    rotate(axis, 1, 2, 3, 37);
    const TrapClassification c = classifyTrappedMold(floats(mesh), mesh.indices, {axis.positions[0], axis.positions[1], axis.positions[2]}, 400, kThin, {});
    QCOMPARE(c.realRegions, 1);
    QVERIFY(std::fabs(c.thickestGapMm - 0.5) < 0.03);
  }
};

QTEST_GUILESS_MAIN(TstMasterTraps)
#include "tst_master_traps.moc"
