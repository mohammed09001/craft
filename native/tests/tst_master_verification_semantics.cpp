// What "released" means (step 068): the predicates the release check decides, stated as cases with known answers and run against the production sweep.
//
// The model, in one place (the same text is in docs/native-migration/MASTER_MOLD_V3_VERIFICATION_SEMANTICS.md):
//   * One rigid body (the moving body) translates along +z (dz = +1) or -z (dz = -1) with every other body (the obstacles) fixed, and does not stop: the motion is as long as it takes
//     to be clear of everything, so an obstacle ahead of it blocks it however far away it is, and however thin it is (no time steps: a thin sheet half a metre along is found).
//   * The bodies do not overlap at the start of the motion (that is judged separately, on the exported meshes). They may touch.
//   * Touching a face the body leaves behind, or sliding along a face parallel to the motion (zero draft), is contact and is allowed. Touching a face ahead of the body is not: it
//     stops the body at once, and is blocked.
//   * The motion is blocked when material of the moving body lies in front of an obstacle face that opposes the motion, with their footprints overlapping by a measurable amount: the
//     volume of that material is the overlap. Footprints that only meet at an edge share no material.
//   * Three answers by the overlap: at most clearVolumeMm3 (1e-6 mm^3) verified; at least blockedVolumeMm3 (1e-3 mm^3) blocked; between the two, unverified (not certified, never clear).
//   * Opposing faces too small for the kernel, an overlap that is only a film no thicker than the kernel's resolution laid over a face, and a sweep the kernel does not finish in time are
//     dealt with by the rules recorded in the report; they are not tested here.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSweep.h"

using namespace craft;

namespace {

constexpr double kTolerance = 5e-7, kReach = 1e-3;

}  // namespace

class TstMasterVerificationSemantics : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;

  planner::SweepOutcome sweep(const SolidPtr& moving, int dz, const std::vector<SolidPtr>& obstacles) {
    const MeshPayload movingMesh = engine_->meshFromSolid(moving, {}, "moving");
    std::vector<MeshPayload> meshes;
    for (const SolidPtr& o : obstacles) meshes.push_back(engine_->meshFromSolid(o, {}, "obstacle"));
    std::vector<const MeshPayload*> pointers;
    for (const MeshPayload& m : meshes) pointers.push_back(&m);
    return planner::verifySweep(*engine_, moving, movingMesh, dz, pointers, profile_, kTolerance, kReach, {}, 0);
  }
  SolidPtr cube(double x, double y, double z, double sx = 10, double sy = 10, double sz = 10) { return engine_->box({{x, y, z}, {x + sx, y + sy, z + sz}}); }

 private slots:
  void aBodyWithNothingNearItIsReleased() {
    const planner::SweepOutcome o = sweep(cube(0, 0, 0), 1, {cube(50, 0, 0)});
    QCOMPARE(o.verification, MasterVerification::Verified);
    QCOMPARE(o.overlapMm3, 0.0);
  }

  void anObstacleAheadBlocksHoweverFarAndHoweverThin() {
    // A slab 5 mm above (the body is stopped at once: touching ahead), 20 mm above, and a sheet half a millimetre thick half a metre away: the body in front of each one is its whole volume.
    for (const double height : {10.0, 30.0, 500.0}) {
      const double thickness = height > 100 ? 0.5 : 5.0;
      const planner::SweepOutcome o = sweep(cube(0, 0, 0), 1, {cube(-5, -5, height, 20, 20, thickness)});
      QCOMPARE(o.verification, MasterVerification::Blocked);
      QVERIFY2(std::fabs(o.overlapMm3 - 1000.0) < 1e-3, qPrintable(QString("obstacle at %1: overlap %2").arg(height).arg(o.overlapMm3)));
    }
  }

  void anObstacleBehindOrBesideTheBodyNeverBlocksIt() {
    // Touching from below (the body sits on a slab and leaves it), and against a side (the footprints share only an edge).
    const planner::SweepOutcome below = sweep(cube(0, 0, 0), 1, {cube(-5, -5, -5, 20, 20, 5)});
    QCOMPARE(below.verification, MasterVerification::Verified);
    QVERIFY(below.overlapMm3 <= profile_.clearVolumeMm3);
    const planner::SweepOutcome beside = sweep(cube(0, 0, 0), 1, {cube(10, 0, 20)});  // shares the edge x = 10 only
    QCOMPARE(beside.verification, MasterVerification::Verified);
    QVERIFY(beside.overlapMm3 <= profile_.clearVolumeMm3);
  }

  void theOverlapIsTheVolumeOfBodyInFrontOfTheObstacleFaceAndNothingMore() {
    // The obstacle above covers 2 mm of the body's 10 mm width: 2 x 10 x 10 = 200 mm^3 of the body is in front of it (the rest of the body passes beside it).
    const planner::SweepOutcome o = sweep(cube(0, 0, 0), 1, {cube(8, -5, 20, 20, 20, 5)});
    QCOMPARE(o.verification, MasterVerification::Blocked);
    QVERIFY2(std::fabs(o.overlapMm3 - 200.0) < 1e-3, qPrintable(QString::number(o.overlapMm3)));
  }

  void slidingAlongAFaceParallelToTheMotionIsContactNotAnObstruction() {
    // A cube in a pocket of its own width: four walls of 10 x 10 slide along it. Released, with the sliding area reported.
    SolidPtr base = cube(-10, -10, 0, 30, 30, 15);
    base = engine_->subtract(base, cube(0, 0, 5, 10, 10, 20));  // a pocket 10 x 10, from z = 5 up through the top
    const planner::SweepOutcome o = sweep(cube(0, 0, 5), 1, {base});
    QCOMPARE(o.verification, MasterVerification::Verified);
    QVERIFY2(std::fabs(o.slidingAreaMm2 - 400.0) < 1e-3, qPrintable(QString::number(o.slidingAreaMm2)));
    QCOMPARE(o.opposingFaces, 0);
  }

  void theSameCasesMirroredGiveTheSameAnswersForAMotionDown() {
    const planner::SweepOutcome blocked = sweep(cube(0, 0, 0), -1, {cube(-5, -5, -30, 20, 20, 5)});
    QCOMPARE(blocked.verification, MasterVerification::Blocked);
    QVERIFY(std::fabs(blocked.overlapMm3 - 1000.0) < 1e-3);
    const planner::SweepOutcome released = sweep(cube(0, 0, 0), -1, {cube(-5, -5, 10, 20, 20, 5)});  // above: the body leaves it behind
    QCOMPARE(released.verification, MasterVerification::Verified);
  }

  void aSweepReportsWhatItDid() {
    // Step 070: the prisms it built, the chunks (of 256), the Booleans, the imports and the chunk times, consistent with one another. An obstacle slab whose underside is cut into 512 triangles.
    const MeshPayload slab = fixtures::subdivided(fixtures::box(40, 40, 5), 4);  // 3,072 triangles, 512 of them on the underside
    MeshPayload placed = slab;
    for (std::size_t i = 0; i < placed.vertexCount(); ++i) {
      placed.positions[3 * i] -= 10;
      placed.positions[3 * i + 1] -= 10;
      placed.positions[3 * i + 2] += 20;  // 20 mm above the moving cube
    }
    const SolidPtr obstacle = engine_->solidFromMesh(placed, kTolerance, "slab");
    const SolidPtr moving = cube(-10, -10, 0, 40, 40, 10);  // as wide as the slab, so that every face of its underside is in the footprint
    const planner::SweepOutcome o = sweep(moving, 1, {obstacle});
    QCOMPARE(o.verification, MasterVerification::Blocked);
    QVERIFY2(o.prisms > 256, qPrintable(QString::number(o.prisms)));
    QCOMPARE(o.prisms + o.resolvedByQuery, o.opposingFaces);  // the faces found are the prisms built and the faces the direct query resolved clear
    QCOMPARE(o.chunks, (o.prisms + 255) / 256);
    QCOMPARE(o.intersections, o.chunks);
    QVERIFY(o.unions >= o.chunks && o.unions <= o.chunks + 1);  // a union for each chunk of more than one prism, and at most one of the pieces
    QCOMPARE(o.imports, o.prisms + o.workers);
    QVERIFY(o.workers >= 1 && o.workers <= o.chunks);
    QVERIFY(o.chunkMsMin >= 0 && o.chunkMsMin <= o.chunkMsMedian && o.chunkMsMedian <= o.chunkMsMax);
    QVERIFY(o.chunkMsMax <= o.elapsedMs + 1);
    QVERIFY(o.peakPrivateMiB > 0);
    // a clear release does no work at all
    const planner::SweepOutcome clear = sweep(cube(0, 0, 0), 1, {cube(50, 0, 0)});
    QCOMPARE(clear.chunks, 0);
    QCOMPARE(clear.prisms, 0);
  }

  void anOverlapBetweenTheTwoLimitsIsNotCertifiedAndNeverClear() {
    // A thin plate (10 x 10 x 0.01) with an obstacle ahead that covers a strip 0.005 wide: 0.005 x 10 x 0.01 = 5e-4 mm^3, above the noise limit (1e-6) and below the blocking limit (1e-3).
    const SolidPtr plate = cube(0, 0, 0, 10, 10, 0.01);
    const planner::SweepOutcome o = sweep(plate, 1, {cube(9.995, -5, 5, 20, 20, 5)});
    QVERIFY2(o.verification == MasterVerification::Unverified, qPrintable(QString("%1 mm^3: %2").arg(o.overlapMm3).arg(masterVerificationName(o.verification))));
    QVERIFY(o.overlapMm3 > profile_.clearVolumeMm3 && o.overlapMm3 < profile_.blockedVolumeMm3);
  }
};

QTEST_APPLESS_MAIN(TstMasterVerificationSemantics)
#include "tst_master_verification_semantics.moc"
