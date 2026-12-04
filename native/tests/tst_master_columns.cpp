// The surface-column analysis (step 040): the mold trapped between two parts of the product along an axis, measured by rays through a grid of columns. Analytic cases (a tunnel through a block,
// along an axis and across it) give the true figure; the sampled figure is compared with it at several column counts, its error is printed, and the time of a ranking on a dense mesh is measured.
// Nothing here claims an exact volume: what a finite set of rays gives is an estimate, and what it witnesses (one column with solid on both sides) is a fact about that column only.

#include <QtTest>

#include <chrono>
#include <cmath>
#include <cstdio>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSplit.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

std::vector<float> floats(const MeshPayload& m) { return std::vector<float>(m.positions.begin(), m.positions.end()); }

double secondsSince(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }

}  // namespace

class TstMasterColumns : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  /// A 40 x 40 x 30 block with a square tunnel 30 wide (y 5..35) and 10 high (z 10..20) through it along x.
  MeshPayload squareTunnel() {
    SolidPtr block = engine_->box({{0, 0, 0}, {40, 40, 30}});
    block = engine_->subtract(block, engine_->box({{-1, 5, 10}, {41, 35, 20}}));
    return engine_->meshFromSolid(block, {}, "tunnel");
  }

  /// A 40 x 40 x 30 block with a round tunnel of radius 6 along x through its middle (a polygon of `segments`).
  MeshPayload roundTunnel(int segments) {
    SolidPtr block = engine_->box({{0, 0, 0}, {40, 40, 30}});
    block = engine_->subtract(block, engine_->cylinder(6, 42, segments, {1, 0, 0}, {-1, 20, 15}));
    return engine_->meshFromSolid(block, {}, "round tunnel");
  }

 private slots:
  void aSquareTunnelIsTrappedAlongTheAxesItIsWalledOnAndNotAlongTheOneItIsOpenOn() {
    // The tunnel is between the floor and the roof along z (30 x 40 x 10 = 12000 mm^3 of the 36000 of the block), between its two side walls along y (10 x 40 x 30 = 12000 mm^3 more), and open along x.
    const MeshPayload mesh = squareTunnel();
    const std::vector<float> p = floats(mesh);
    for (const int columns : {20, 40, 80, 160}) {
      const std::vector<AxisTrap> t = rankAxesByTrappedMold(p, mesh.indices, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, columns, {});
      QCOMPARE(t.size(), std::size_t(3));
      double along[3] = {-1, -1, -1};
      for (const AxisTrap& a : t) {
        const int i = std::fabs(a.axis.x) > 0.5 ? 0 : std::fabs(a.axis.y) > 0.5 ? 1 : 2;
        along[i] = a.trappedMm3;
      }
      qInfo("columns %3d: along x %.2f (true 0), along y %.1f (true 12000), along z %.1f (true 12000)", columns, along[0], along[1], along[2]);
      QVERIFY(along[0] < 1.0);
      QVERIFY(std::fabs(along[1] - 12000) < 0.06 * 12000);
      QVERIFY(std::fabs(along[2] - 12000) < 0.06 * 12000);
    }
  }

  void aRoundTunnelIsMeasuredToItsAreaTimesItsLengthAlongTheAxisItIsWalledOn() {
    const int segments = 96;
    const double area = 0.5 * segments * 36.0 * std::sin(2 * M_PI / segments), truth = area * 40;  // a polygon of radius 6, 40 long
    const MeshPayload mesh = roundTunnel(segments);
    const std::vector<float> p = floats(mesh);
    for (const int columns : {20, 40, 80, 160, 320}) {
      const std::vector<AxisTrap> t = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, columns, {});
      QCOMPARE(t.size(), std::size_t(1));
      qInfo("columns %3d: along z %.1f against %.1f (error %+.2f %%)", columns, t[0].trappedMm3, truth, 100 * (t[0].trappedMm3 - truth) / truth);
      if (columns >= 80) QVERIFY(std::fabs(t[0].trappedMm3 - truth) < 0.05 * truth);
    }
  }

  void theFigureDoesNotDependOnHowTheShapeIsTurned() {
    // The same tunnel turned and its axis turned with it: a different grid of columns over the same thing.
    const MeshPayload mesh = squareTunnel();
    const double rx = 1, ry = 2, rz = 3, degrees = 37;
    MeshPayload turned = mesh;
    rotate(turned, rx, ry, rz, degrees);
    MeshPayload axisPoint;
    axisPoint.positions = {0, 0, 1};
    rotate(axisPoint, rx, ry, rz, degrees);
    const std::vector<AxisTrap> a = rankAxesByTrappedMold(floats(mesh), mesh.indices, {{0, 0, 1}}, 120, {});
    const std::vector<AxisTrap> b = rankAxesByTrappedMold(floats(turned), turned.indices, {{axisPoint.positions[0], axisPoint.positions[1], axisPoint.positions[2]}}, 120, {});
    qInfo("as made %.1f, turned %.1f (%.2f %% apart)", a[0].trappedMm3, b[0].trappedMm3, 100 * std::fabs(a[0].trappedMm3 - b[0].trappedMm3) / a[0].trappedMm3);
    QVERIFY(std::fabs(a[0].trappedMm3 - b[0].trappedMm3) < 0.04 * a[0].trappedMm3);
  }

  void aSolidWithoutAnyHollowTrapsNothingAlongAnyAxis() {
    for (const MeshPayload& mesh : {box(30, 20, 40), sphere(25, 24, 48), cylinder(15, 40, 48)}) {
      const std::vector<AxisTrap> t = rankAxesByTrappedMold(floats(mesh), mesh.indices, sampleHemisphere(60), 80, {});
      QVERIFY(!t.empty());
      QVERIFY2(t.back().trappedMm3 < 1e-3 * t.back().trappedFraction + 1e-6 || t.back().trappedFraction < 1e-6, qPrintable(QString::number(t.back().trappedMm3)));
    }
  }

  void theWitnessIsAColumnWithProductOnBothSidesAndTheVolumeIsOnlyAnEstimate() {
    const MeshPayload mesh = squareTunnel();
    const std::vector<float> p = floats(mesh);
    const std::vector<AxisTrap> t = rankAxesByTrappedMold(p, mesh.indices, {{1, 0, 0}, {0, 0, 1}}, 80, {});
    const AxisTrap& open = t.front();  // along x: nothing is blocked
    const AxisTrap& walled = t.back();
    QVERIFY(std::fabs(open.axis.x) > 0.5);
    QCOMPARE(open.witnessGapMm, 0.0);
    QCOMPARE(open.witnessedColumns, 0);
    QVERIFY(std::fabs(walled.witnessGapMm - 10.0) < 1e-3);  // the tunnel's height: floor to roof in one column
    QVERIFY2(walled.witnessAt.z > 10 && walled.witnessAt.z < 20 && walled.witnessAt.x > 0 && walled.witnessAt.x < 40 && walled.witnessAt.y > 5 && walled.witnessAt.y < 35,
             qPrintable(QString("witness at (%1, %2, %3)").arg(walled.witnessAt.x).arg(walled.witnessAt.y).arg(walled.witnessAt.z)));
    QVERIFY(walled.witnessedColumns > 0 && walled.columnsHit >= walled.witnessedColumns);
    qInfo("along z: tallest gap %.3f mm at (%.2f, %.2f, %.2f), %d of %d columns witness a gap; estimate %.1f mm^3", walled.witnessGapMm, walled.witnessAt.x, walled.witnessAt.y, walled.witnessAt.z, walled.witnessedColumns,
          walled.columnsHit, walled.trappedMm3);
  }

  void aGapUnderTheFloorIsRoundingAndIsNotAWitness() {
    // Two blocks 0.4 micrometre apart, and the same two 0.5 mm apart.
    for (const double gap : {0.0004, 0.5}) {
      SolidPtr both = engine_->unionOf({engine_->box({{0, 0, 0}, {30, 30, 10}}), engine_->box({{0, 0, 10 + gap}, {30, 30, 20 + gap}})});
      const MeshPayload mesh = engine_->meshFromSolid(both, {}, "two blocks");
      const std::vector<AxisTrap> t = rankAxesByTrappedMold(floats(mesh), mesh.indices, {{0, 0, 1}}, 60, {});
      qInfo("gap %.4f mm: estimate %.3f mm^3, witnessed columns %d (tallest %.4f mm), hairline %.3f mm^3 (true %.3f)", gap, t[0].trappedMm3, t[0].witnessedColumns, t[0].witnessGapMm, t[0].hairlineMm3, 900 * gap);
      if (gap < kWitnessFloorMm) {
        QCOMPARE(t[0].witnessedColumns, 0);
        QVERIFY(t[0].hairlineMm3 > 0);
      } else {
        QVERIFY(t[0].witnessedColumns > 0);
        QVERIFY(std::fabs(t[0].witnessGapMm - gap) < 1e-3);
        QCOMPARE(t[0].hairlineMm3, 0.0);
      }
    }
  }

  void aHollowNarrowerThanAColumnIsMissedAndRefiningTheEdgesDoesNotFindIt() {
    // A tunnel 0.3 mm wide and 10 mm high through the block, which no column's ray of a 1 mm grid enters (their lines are at y = 19.5 and 20.5; the tunnel is y 20.05 to 20.35). Refining the edges of
    // trapped regions cannot help where no region was seen: this is the limit of any finite set of rays, written down so that nothing claims otherwise.
    SolidPtr block = engine_->box({{0, 0, 0}, {40, 40, 30}});
    block = engine_->subtract(block, engine_->box({{-1, 20.05, 10}, {41, 20.35, 20}}));
    const MeshPayload mesh = engine_->meshFromSolid(block, {}, "thin tunnel");
    const std::vector<float> p = floats(mesh);
    const double truth = 0.3 * 40 * 10;
    const std::vector<AxisTrap> plain = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, 40, {});
    ColumnOptions refine;
    refine.refineFactor = 4;
    const std::vector<AxisTrap> refined = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, 40, {}, refine);
    const std::vector<AxisTrap> fine = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, 320, {});
    qInfo("0.3 mm tunnel, true %.0f mm^3 along z: 40 columns %.1f, 40 columns with edges refined x4 %.1f, 320 columns %.1f", truth, plain[0].trappedMm3, refined[0].trappedMm3, fine[0].trappedMm3);
    QVERIFY(plain[0].trappedMm3 < 1.0);
    QVERIFY(refined[0].trappedMm3 < 1.0);
    QVERIFY(fine[0].trappedMm3 > 0.5 * truth);
  }

  void refiningTheEdgesOfATrappedRegionGivesTheAccuracyOfAFinerGridForFewerRays() {
    const int segments = 96;
    const double truth = 0.5 * segments * 36.0 * std::sin(2 * M_PI / segments) * 40;
    const MeshPayload mesh = roundTunnel(segments);
    const std::vector<float> p = floats(mesh);
    for (const int columns : {20, 40, 80}) {
      const std::vector<AxisTrap> plain = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, columns, {});
      ColumnOptions refine;
      refine.refineFactor = 4;
      const std::vector<AxisTrap> refined = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, columns, {}, refine);
      const std::vector<AxisTrap> same = rankAxesByTrappedMold(p, mesh.indices, {{0, 0, 1}}, columns * 4, {});
      const long coarseRays = plain[0].columnsHit, refinedRays = coarseRays - refined[0].refinedColumns + 16L * refined[0].refinedColumns, fineRays = same[0].columnsHit;
      qInfo("%3d columns: error %+.3f %% with %ld rays; edges refined x4 %+.3f %% with %ld rays (%d columns refined); a plain %d columns %+.3f %% with %ld rays", columns,
            100 * (plain[0].trappedMm3 - truth) / truth, coarseRays, 100 * (refined[0].trappedMm3 - truth) / truth, refinedRays, refined[0].refinedColumns, columns * 4, 100 * (same[0].trappedMm3 - truth) / truth, fineRays);
      QVERIFY(refined[0].refinedColumns > 0);
      QVERIFY(std::fabs(refined[0].trappedMm3 - truth) <= std::fabs(plain[0].trappedMm3 - truth) + 1e-9);
      QVERIFY(refinedRays < fineRays);
    }
  }

  void theSameFiguresComeFromOneThreadAndFromSeveral() {
    const MeshPayload mesh = roundTunnel(96);
    const std::vector<float> p = floats(mesh);
    MasterMoldEngineHooks one;
    one.maxThreads = 1;
    const std::vector<AxisTrap> a = rankAxesByTrappedMold(p, mesh.indices, sampleHemisphere(100), 80, one);
    const std::vector<AxisTrap> b = rankAxesByTrappedMold(p, mesh.indices, sampleHemisphere(100), 80, {});
    QCOMPARE(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
      QCOMPARE(a[i].trappedMm3, b[i].trappedMm3);
      QCOMPARE(a[i].axis.x, b[i].axis.x);
      QCOMPARE(a[i].witnessGapMm, b[i].witnessGapMm);
    }
  }

  void aRankingPastItsDeadlineStopsWithTheDeadlineCode() {
    const MeshPayload mesh = roundTunnel(96);
    MasterMoldEngineHooks hooks;
    hooks.deadline = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    std::string code;
    try {
      rankAxesByTrappedMold(floats(mesh), mesh.indices, sampleHemisphere(100), 80, hooks);
    } catch (const CodedError& e) {
      code = e.code();
    }
    QCOMPARE(code, std::string("deadline"));
  }

  void aRankingOfADenseMeshIsTimed() {
    const MeshPayload mesh = sphere(25, 200, 400);  // about 160,000 triangles
    const std::vector<float> p = floats(mesh);
    qInfo("dense mesh: %zu triangles", mesh.indices.size() / 3);
    for (const int columns : {80, 160}) {
      MasterMoldEngineHooks one;
      one.maxThreads = 1;
      auto t0 = std::chrono::steady_clock::now();
      rankAxesByTrappedMold(p, mesh.indices, sampleHemisphere(100), columns, one);
      const double serial = secondsSince(t0);
      t0 = std::chrono::steady_clock::now();
      const std::vector<AxisTrap> t = rankAxesByTrappedMold(p, mesh.indices, sampleHemisphere(100), columns, {});
      qInfo("103 axes at %d columns: %.2f s on one thread, %.2f s on up to four; least trapped %.3f mm^3, most %.3f mm^3, odd columns on the first axis %d of %d", columns, serial, secondsSince(t0),
            t.front().trappedMm3, t.back().trappedMm3, t.front().oddColumns, t.front().columnsHit);
    }
    const MeshPayload tunnel = roundTunnel(96);
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<AxisTrap> t = rankAxesByTrappedMold(floats(tunnel), tunnel.indices, sampleHemisphere(100), 80, {});
    qInfo("round tunnel (%zu triangles), 103 axes at 80 columns: %.2f s, least trapped %.1f mm^3 along (%.2f, %.2f, %.2f)", tunnel.indices.size() / 3, secondsSince(t0), t.front().trappedMm3, t.front().axis.x,
          t.front().axis.y, t.front().axis.z);
  }
};

QTEST_GUILESS_MAIN(TstMasterColumns)
#include "tst_master_columns.moc"
