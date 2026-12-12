// Step 073: the direct query that decides a release sweep's opposing faces before any prism is built. A face whose footprint has no moving material under it cannot be touched by the motion and is
// resolved clear; every other face is resolved by the kernel, exactly as before. The test holds the query to "no missed collision": on random scenes (boxes, cylinders and tapered bodies in
// random positions, some under each other, some far apart) the sweep with the query and the sweep without it must give the same verdict, the same overlap volume and the same film, and the query
// must have resolved something on the scenes that leave faces out of the way. Then the same on the plans of three products with the query switched off and on.

#include <QtTest>
#include <chrono>

#include <random>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSweep.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterDirectQuery : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  SolidPtr bodyOf(std::mt19937& rng, int kind) {
    std::uniform_real_distribution<double> u(-1, 1);
    MeshPayload m = kind == 0 ? box(3 + 3 * std::fabs(u(rng)), 3 + 3 * std::fabs(u(rng)), 3 + 3 * std::fabs(u(rng))) : kind == 1 ? cylinder(1.5 + std::fabs(u(rng)) * 2, 3 + 3 * std::fabs(u(rng)), 24) : frustum(3, 1.5, 5, 24);
    const double dx = 6 * u(rng), dy = 6 * u(rng), dz = 8 * u(rng);
    for (std::size_t i = 0; i < m.vertexCount(); ++i) {
      m.positions[3 * i] += dx;
      m.positions[3 * i + 1] += dy;
      m.positions[3 * i + 2] += dz;
    }
    return engine_->solidFromMesh(m, 5e-7, "body");
  }
  planner::SweepOutcome sweep(const SolidPtr& moving, int dz, const std::vector<SolidPtr>& obstacles, bool query) {
    MasterProcessProfile profile;
    profile.directReachQuery = query;
    const MeshPayload movingMesh = engine_->meshFromSolid(moving, {}, "moving");
    std::vector<MeshPayload> meshes;
    for (const SolidPtr& o : obstacles) meshes.push_back(engine_->meshFromSolid(o, {}, "obstacle"));
    std::vector<const MeshPayload*> pointers;
    for (const MeshPayload& m : meshes) pointers.push_back(&m);
    return planner::verifySweep(*engine_, moving, movingMesh, dz, pointers, profile, 5e-7, 1e-3, {}, 0);
  }

 private slots:
  void theQueryNeverChangesAVerdictOrAVolumeOnRandomScenes() {
    std::mt19937 rng(23);
    int scenes = 0, resolvedSome = 0, blocked = 0, clear = 0;
    long long resolved = 0, prismsWith = 0, prismsWithout = 0;
    for (int i = 0; i < 160; ++i) {
      const SolidPtr moving = bodyOf(rng, i % 3);
      const std::vector<SolidPtr> obstacles{bodyOf(rng, (i / 3) % 3), bodyOf(rng, (i / 9) % 3)};
      const int dz = (i % 2) ? 1 : -1;
      const planner::SweepOutcome with = sweep(moving, dz, obstacles, true), without = sweep(moving, dz, obstacles, false);
      ++scenes;
      QVERIFY2(with.verification == without.verification, qPrintable(QString("scene %1: verdict %2 with the query, %3 without").arg(i).arg(static_cast<int>(with.verification)).arg(static_cast<int>(without.verification))));
      QVERIFY2(std::fabs(with.overlapMm3 - without.overlapMm3) <= 1e-9 + 1e-9 * without.overlapMm3, qPrintable(QString("scene %1: overlap %2 against %3").arg(i).arg(with.overlapMm3).arg(without.overlapMm3)));
      QVERIFY2(std::fabs(with.filmContactMm3 - without.filmContactMm3) <= 1e-9, "film");
      QCOMPARE(with.opposingFaces, without.opposingFaces);
      QCOMPARE(without.resolvedByQuery, 0);
      QVERIFY(with.prisms <= without.prisms);
      resolved += with.resolvedByQuery;
      prismsWith += with.prisms;
      prismsWithout += without.prisms;
      if (with.resolvedByQuery > 0) ++resolvedSome;
      if (without.verification == MasterVerification::Blocked) ++blocked;
      if (without.verification == MasterVerification::Verified) ++clear;
    }
    qInfo("%d random scenes: %d blocked and %d clear (the rest not certified), the query resolved %lld faces on %d of them: %lld prisms built against %lld", scenes, blocked, clear, resolved, resolvedSome, prismsWith, prismsWithout);
    QVERIFY(blocked > 15 && clear > 15 && resolvedSome > 10);
  }

  void theQueryResolvesFacesThatSitOutsideTheFootprintAndKeepsTheOnesOverIt() {
    const SolidPtr moving = engine_->box({{0, 0, 0}, {10, 10, 10}});
    const SolidPtr far = engine_->box({{50, 0, 12}, {60, 10, 14}});             // above, but not over it: its underside is outside the footprint
    const SolidPtr over = engine_->box({{4, 4, 12}, {6, 6, 14}});               // right over it
    const planner::SweepOutcome a = sweep(moving, 1, {far}, true);
    QCOMPARE(a.verification, MasterVerification::Verified);
    QVERIFY(a.opposingFaces == 0 || a.resolvedByQuery == a.opposingFaces);
    QCOMPARE(a.prisms, 0);
    const planner::SweepOutcome b = sweep(moving, 1, {far, over}, true);
    QCOMPARE(b.verification, MasterVerification::Blocked);
    QVERIFY(b.prisms >= 1);
    QVERIFY(std::fabs(b.overlapMm3 - 10 * 10 * 0 - 4 * 10 * 0 - 2 * 2 * 10) < 1e-6);  // the 2 x 2 column of the body under the block, 10 mm tall
  }

  void aPlanIsTheSameWithTheQueryOffAndOn() {
    const MeshPayload meshes[] = {box(30, 20, 40), subdivided(frustum(18, 9, 30, 48), 2), wavyPlate(20, 24, 4, 6, 3), wavyPlate(30, 36, 4, 8, 5)};
    for (const MeshPayload& mesh : meshes) {
      MasterProcessProfile on, off;
      off.directReachQuery = false;
      const auto timed = [&](const MasterProcessProfile& profile, double& ms) {
        const auto t0 = std::chrono::steady_clock::now();
        MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, "query"), profile);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return o;
      };
      double msOn = 0, msOff = 0;
      const MasterMoldOutcome b = timed(off, msOff), a = timed(on, msOn);
      qInfo("%zu triangles: a plan with the query off %.0f ms, on %.0f ms", mesh.triangleCount(), msOff, msOn);
      QCOMPARE(a.code, b.code);
      QVERIFY(a.success());
      QCOMPARE(a.plan->fingerprint, b.plan->fingerprint);
      QCOMPARE(a.plan->releaseChecks.size(), b.plan->releaseChecks.size());
      for (std::size_t k = 0; k < a.plan->releaseChecks.size(); ++k) QCOMPARE(a.plan->releaseChecks[k].verification, b.plan->releaseChecks[k].verification);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterDirectQuery)
#include "tst_master_direct_query.moc"
