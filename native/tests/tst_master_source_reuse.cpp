// Step 059: how much of a plan's work is the same source imported again, measured before anything is cached. The counting engine fingerprints every import (coordinates, triangles, tolerance) and
// counts those that repeat an earlier import of the same plan, with the time they took: the work that a cache of source solids within a job could spare. Products: the flat, tapered, ringed,
// curved and three-piece ones, and a flanged body whose flat candidates fail in the release sweep on one axis (the case in which several candidates share a frame).

#include <QtTest>

#include <chrono>

#include "CountingMeshEngine.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterSourceReuse : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void theImportsThatRepeatAnEarlierOneAreCountedAndTimed() {
    struct Case {
      std::string name;
      MeshPayload mesh;
    };
    const SolidPtr washer = engine_->subtract(engine_->cylinder(15, 6, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(8, 8, 48, {0, 0, 1}, {0, 0, -1}));
    SolidPtr holes = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    MeshPayload flange = lathe({{0, 0}, {6, 0}, {6, 24}, {16, 24}, {16, 28}, {0, 28}}, 48);
    scale(flange, 0.5, 0.5, 0.5);  // half size: its flat seam along its own axis is refused by the sweep at every offset
    MeshPayload turned = frustum(18, 9, 30, 48);
    rotate(turned, 1, 2, 3, 47);
    const std::vector<Case> cases{{"box", box(30, 20, 40)},
                                  {"frustum", frustum(18, 9, 30, 48)},
                                  {"frustum, turned", turned},
                                  {"cylinder", cylinder(15, 40, 48)},
                                  {"washer", engine_->meshFromSolid(washer, {}, "washer")},
                                  {"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)},
                                  {"dimpled blob", dimpledBlob(48)},
                                  {"wavy plate", wavyPlate(20, 24, 4, 6, 3)},
                                  {"half-size flange (several offsets on one axis)", flange},
                                  {"block with two holes (three-piece)", engine_->meshFromSolid(holes, {}, "holes")}};
    std::uint64_t imports = 0, repeats = 0, largeRepeats = 0;
    double importSeconds = 0, repeatSeconds = 0, largeRepeatSeconds = 0, planSeconds = 0;
    for (const Case& c : cases) {
      CountingMeshEngine counting(createManifoldMeshEngine());
      counting.table()->setLargeThreshold(c.mesh.triangleCount());
      MasterMoldEngineHooks hooks;
      hooks.onStage = [&](const MasterMoldProgressStage& s) { counting.table()->setStage(s.stage); };
      const auto t0 = std::chrono::steady_clock::now();
      const MasterMoldOutcome o = planTwoPartMasters(counting, seedFor(c.mesh, c.name), MasterProcessProfile{}, hooks);
      const double plan = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      std::uint64_t n = 0;
      double secs = 0;
      for (const auto& [stage, row] : counting.table()->snapshot()) {
        n += row[static_cast<std::size_t>(EngineOp::SolidFromMesh)].calls;
        secs += row[static_cast<std::size_t>(EngineOp::SolidFromMesh)].seconds();
      }
      qInfo("%-48s %s in %.2f s: %llu imports (%.0f ms), %llu repeat an earlier one (%.1f ms), of them %llu of the product's size or more (%.1f ms)", c.name.c_str(), o.success() ? "planned" : "refused", plan,
            static_cast<unsigned long long>(n), 1e3 * secs, static_cast<unsigned long long>(counting.table()->repeatedImports()), 1e3 * counting.table()->repeatedImportSeconds(),
            static_cast<unsigned long long>(counting.table()->repeatedLargeImports()), 1e3 * counting.table()->repeatedLargeImportSeconds());
      for (const auto& [stage, count] : counting.table()->repeatStages()) qInfo("    %llu product-sized import(s) repeated in %s", static_cast<unsigned long long>(count), stage.c_str());
      imports += n;
      importSeconds += secs;
      repeats += counting.table()->repeatedImports();
      repeatSeconds += counting.table()->repeatedImportSeconds();
      largeRepeats += counting.table()->repeatedLargeImports();
      largeRepeatSeconds += counting.table()->repeatedLargeImportSeconds();
      planSeconds += plan;
    }
    qInfo("in all: %llu imports (%.0f ms); %llu repeats (%.1f ms, %.2f %% of %.1f s of plans); %llu repeats of the product's size or more (%.1f ms)", static_cast<unsigned long long>(imports), 1e3 * importSeconds,
          static_cast<unsigned long long>(repeats), 1e3 * repeatSeconds, 100 * repeatSeconds / planSeconds, planSeconds, static_cast<unsigned long long>(largeRepeats), 1e3 * largeRepeatSeconds);
    QVERIFY(imports > 0);
  }
};

QTEST_GUILESS_MAIN(TstMasterSourceReuse)
#include "tst_master_source_reuse.moc"
