// Step 084: what a plan builds more than once. The triangle trees (the structure for ray and distance queries) are the costly derived data of a mesh; the ledger of `TriangleTreeLedger` counts every
// tree a plan builds, by its triangle count and a hash of its first triangles, so that the same mesh built again shows as a repeat. The test plans a set of products, prints for each the trees built,
// the distinct meshes they were built over, the repeats and the triangles of the repeats against all that were built, and the time a tree of that size takes, and pins that a plan builds no mesh's
// tree more than the number of times found here (a change that makes a plan build more trees shows).

#include <QtTest>

#include <chrono>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "geometry/TriangleTree.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterRepetition : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void theTreesAPlanBuildsAreCountedAndTheRepeatsNamed() {
    SolidPtr holes = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    MeshPayload turnedBlock = engine_->meshFromSolid(holes, {}, "block");
    rotate(turnedBlock, 0.3, -0.5, 0.8, 37);  // turned, so that it still takes a side core: three pieces
    struct Case {
      const char* name;
      MeshPayload mesh;
      std::uint64_t maxRepeatsOfOneMesh;
    };
    const std::vector<Case> cases{{"box", box(30, 20, 40), 1},
                                  {"frustum, 12k triangles", subdivided(frustum(18, 9, 30, 48), 3), 1},
                                  {"wavy plate (curved)", wavyPlate(20, 24, 4, 6, 3), 1},
                                  {"block with two holes (three-piece)", turnedBlock, 3}};  // 3: the product's own tree is built by each of the three searches it passes through (opposing halves, two-direction halves, side core), 0.2 ms each
    TriangleTreeLedger::enabled() = true;
    std::uint64_t allBuilds = 0, allRepeats = 0;
    for (const Case& c : cases) {
      TriangleTreeLedger::clear();
      const auto t0 = std::chrono::steady_clock::now();
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
      const double planMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      TriangleTreeLedger::enabled() = false;  // the timing below is not a plan's tree
      const std::vector<float> pf(c.mesh.positions.begin(), c.mesh.positions.end());
      const auto t1 = std::chrono::steady_clock::now();
      for (int k = 0; k < 5; ++k) {
        const TriangleTree<float> tree(pf.data(), c.mesh.indices.data(), c.mesh.triangleCount());
        QVERIFY(tree.triangleCount() > 0);
      }
      const double treeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / 5;
      TriangleTreeLedger::enabled() = true;
      QVERIFY2(o.success(), c.name);
      std::uint64_t builds = 0, repeats = 0, builtTriangles = 0, repeatedTriangles = 0, worst = 0;
      std::size_t distinct = 0, worstTriangles = 0;
      {
        const std::lock_guard<std::mutex> lock(TriangleTreeLedger::mutex());
        for (const auto& [hash, e] : TriangleTreeLedger::entries()) {
          ++distinct;
          builds += e.builds;
          builtTriangles += e.builds * e.triangles;
          repeats += e.builds - 1;
          repeatedTriangles += (e.builds - 1) * e.triangles;
          if (e.builds > worst) {
            worst = e.builds;
            worstTriangles = e.triangles;
          }
        }
      }
      qInfo("%-36s %llu trees built over %zu distinct meshes: %llu repeats (%llu of %llu triangles built are repeats); the most built: one mesh of %zu triangles %llu times", c.name, static_cast<unsigned long long>(builds),
            distinct, static_cast<unsigned long long>(repeats), static_cast<unsigned long long>(repeatedTriangles), static_cast<unsigned long long>(builtTriangles), worstTriangles, static_cast<unsigned long long>(worst));
      const double scaled = treeMs * static_cast<double>(builtTriangles) / static_cast<double>(std::max<std::size_t>(c.mesh.triangleCount(), 1));  // all the trees built, at the cost per triangle of the product's own
      qInfo("%-36s a tree of the product itself: %.2f ms; a plan: %.0f ms; all the trees it built, at that cost per triangle: about %.1f ms = %.1f %% of the plan", c.name, treeMs, planMs, scaled, 100 * scaled / planMs);
      QVERIFY2(worst <= c.maxRepeatsOfOneMesh, c.name);
      allBuilds += builds;
      allRepeats += repeats;
    }
    TriangleTreeLedger::enabled() = false;
    QVERIFY(allBuilds > 0);
    qInfo("all: %llu trees, %llu repeats", static_cast<unsigned long long>(allBuilds), static_cast<unsigned long long>(allRepeats));
  }

  void theLedgerCostsNothingWhenOff() {
    TriangleTreeLedger::enabled() = false;
    TriangleTreeLedger::clear();
    const MeshPayload m = box(10, 10, 10);
    const std::vector<float> p(m.positions.begin(), m.positions.end());
    const TriangleTree<float> tree(p.data(), m.indices.data(), m.triangleCount());
    QVERIFY(TriangleTreeLedger::entries().empty());
  }
};

QTEST_GUILESS_MAIN(TstMasterRepetition)
#include "tst_master_repetition.moc"
