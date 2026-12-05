// Step 033: the per-job geometry context. Ownership (the context owns the prepared mesh and keeps the received one apart), immutability, lifetime (it outlives the seeds it was made from),
// invalidation (it describes exactly the mesh it was made from) and the build-once contract of what it derives.

#include <QtTest>

#include <thread>
#include <type_traits>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterContext.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterContext : public QObject {
  Q_OBJECT

 private slots:
  void aContextIsNeitherCopiedNorAssigned() {
    static_assert(!std::is_copy_constructible_v<PlanningContext>);
    static_assert(!std::is_copy_assignable_v<PlanningContext>);
    static_assert(!std::is_move_constructible_v<PlanningContext>);
    QVERIFY(true);
  }

  void theReceivedMeshAndThePreparedMeshAreKeptApart() {
    const MasterSeedSnapshot received = seedFor(box(30, 20, 40), "received");
    MasterSeedSnapshot prepared = received;
    // a repair that moves no point: one face turned inward
    std::swap(prepared.sourceMesh.indices[1], prepared.sourceMesh.indices[2]);
    const auto context = PlanningContext::create(received, prepared);
    QVERIFY(context->repaired());
    QCOMPARE(context->received().triangleCount, received.sourceMesh.indices.size() / 3);
    QCOMPARE(context->received().fingerprint, PlanningContext::fingerprintOf(received.sourceMesh.positions, received.sourceMesh.indices));
    QVERIFY(context->fingerprint() != context->received().fingerprint);
    QVERIFY(context->indices() == prepared.sourceMesh.indices);
    QVERIFY(context->indices() != received.sourceMesh.indices);
    // and when nothing was repaired they are one mesh
    const auto same = PlanningContext::create(received, received);
    QVERIFY(!same->repaired());
    QCOMPARE(same->fingerprint(), same->received().fingerprint);
  }

  void theContextOwnsItsMeshAndOutlivesTheSeedsItWasMadeFrom() {
    std::shared_ptr<const PlanningContext> context;
    std::vector<float> positions;
    std::vector<std::uint32_t> indices;
    {
      MasterSeedSnapshot seed = seedFor(sphere(25, 12, 24), "short lived");
      positions = seed.sourceMesh.positions;
      indices = seed.sourceMesh.indices;
      context = PlanningContext::create(seed, seed);
      // the caller changes its seed afterwards: the context is not affected
      for (float& p : seed.sourceMesh.positions) p += 1.0f;
      seed.sourceMesh.indices.clear();
    }
    QVERIFY(context->describes(positions, indices));
    QCOMPARE(context->triangleCount(), indices.size() / 3);
    const planner::TriSet& triangles = context->triangles();  // built after the seed is gone
    QCOMPARE(triangles.count(), indices.size() / 3);
  }

  void aMeshThatDiffersInAnyWayIsNotDescribed() {
    const MasterSeedSnapshot seed = seedFor(box(30, 20, 40), "box");
    const auto context = PlanningContext::create(seed, seed);
    QVERIFY(context->describes(seed.sourceMesh.positions, seed.sourceMesh.indices));
    std::vector<float> nudged = seed.sourceMesh.positions;
    nudged[4] = std::nextafter(nudged[4], 1e9f);  // one unit in the last place of one coordinate
    QVERIFY(!context->describes(nudged, seed.sourceMesh.indices));
    std::vector<std::uint32_t> reordered = seed.sourceMesh.indices;
    for (int k = 0; k < 3; ++k) std::swap(reordered[static_cast<std::size_t>(k)], reordered[static_cast<std::size_t>(3 + k)]);  // the first two triangles exchanged
    QVERIFY(!context->describes(seed.sourceMesh.positions, reordered));
    std::vector<std::uint32_t> shorter = seed.sourceMesh.indices;
    shorter.resize(shorter.size() - 3);
    QVERIFY(!context->describes(seed.sourceMesh.positions, shorter));
    QVERIFY(PlanningContext::fingerprintOf(nudged, seed.sourceMesh.indices) != context->fingerprint());
  }

  void whatIsDerivedIsBuiltOnceWhicheverThreadsAsk() {
    const MasterSeedSnapshot seed = seedFor(sphere(25, 24, 48), "sphere");
    const auto context = PlanningContext::create(seed, seed);
    QCOMPARE(context->triangleBuilds(), 0);
    QCOMPARE(context->treeBuilds(), 0);
    QCOMPARE(context->thinFeatureBuilds(), 0);
    std::vector<const void*> triangleAddress(8), treeAddress(8), thinAddress(8);
    std::vector<std::thread> threads;
    for (std::size_t t = 0; t < 8; ++t)
      threads.emplace_back([&, t] {
        triangleAddress[t] = &context->triangles();
        treeAddress[t] = &context->tree();
        thinAddress[t] = &context->thinFeatures();
      });
    for (std::thread& t : threads) t.join();
    QCOMPARE(context->triangleBuilds(), 1);
    QCOMPARE(context->treeBuilds(), 1);
    QCOMPARE(context->thinFeatureBuilds(), 1);
    for (std::size_t t = 1; t < 8; ++t) {
      QCOMPARE(triangleAddress[t], triangleAddress[0]);
      QCOMPARE(treeAddress[t], treeAddress[0]);
      QCOMPARE(thinAddress[t], thinAddress[0]);
    }
    (void)context->triangles();
    QCOMPARE(context->triangleBuilds(), 1);
  }

  void whatItKnowsIsTheMeshes() {
    const MasterSeedSnapshot seed = seedFor(box(30, 20, 40), "box");
    const auto context = PlanningContext::create(seed, seed);
    QCOMPARE(context->triangleCount(), std::size_t(12));
    QCOMPARE(context->triangles().count(), std::size_t(12));
    const auto& c = context->centroid();
    QVERIFY(std::fabs(c[0] - 15) < 1e-4 && std::fabs(c[1] - 10) < 1e-4 && std::fabs(c[2] - 20) < 1e-4);
    QCOMPARE(context->featureScaleMm(), 1.2);  // nothing thinner than the limit
    const MasterSeedSnapshot slab = seedFor(box(30, 30, 0.6), "slab");
    const auto thin = PlanningContext::create(slab, slab);
    QVERIFY2(thin->featureScaleMm() < 1.2 && thin->featureScaleMm() > 0.3, qPrintable(QString::number(thin->featureScaleMm())));
  }
};

QTEST_GUILESS_MAIN(TstMasterContext)
#include "tst_master_context.moc"
