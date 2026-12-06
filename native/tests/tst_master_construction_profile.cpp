// Step 058: what the construction asks of the geometry kernel. The engine is wrapped in a counting engine (engines/mesh/CountingMeshEngine.h) that counts every call by kind in the stage the planner
// reports, with its wall time and the triangles in and out; calls with at least as many triangles as the product are counted apart (the repeated imports and exports of the whole). The counting
// engine changes no result (tested: the same plan, the same masters). Cases: a flat seam, a flat seam with two candidates refused for want of an inlet, a curved seam, a three-piece mold.

#include <QtTest>

#include <chrono>

#include "CountingMeshEngine.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

std::uint64_t booleans(const std::array<EngineOpCount, static_cast<std::size_t>(EngineOp::kCount)>& row) {
  return row[static_cast<std::size_t>(EngineOp::Union)].calls + row[static_cast<std::size_t>(EngineOp::Intersect)].calls + row[static_cast<std::size_t>(EngineOp::Subtract)].calls;
}

}  // namespace

class TstMasterConstructionProfile : public QObject {
  Q_OBJECT

  MeshPayload blockWithHoles() {
    auto e = createManifoldMeshEngine();
    SolidPtr part = e->box({{-15, -15, -15}, {15, 15, 15}});
    part = e->subtract(part, e->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    part = e->subtract(part, e->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    return e->meshFromSolid(part, {}, "block with two blind holes");
  }

  struct Profile {
    MasterMoldOutcome outcome;
    std::map<std::string, std::array<EngineOpCount, static_cast<std::size_t>(EngineOp::kCount)>> rows;
    double ms = 0;
  };

  Profile profile(const MeshPayload& mesh, const std::string& name) {
    CountingMeshEngine engine(createManifoldMeshEngine());
    engine.table()->setLargeThreshold(mesh.triangleCount());
    MasterMoldEngineHooks hooks;
    hooks.onStage = [&](const MasterMoldProgressStage& s) { engine.table()->setStage(s.stage); };
    Profile p;
    const auto t0 = std::chrono::steady_clock::now();
    p.outcome = planTwoPartMasters(engine, seedFor(mesh, name), MasterProcessProfile{}, hooks);
    p.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    p.rows = engine.table()->snapshot();
    return p;
  }

  void print(const char* name, const MeshPayload& mesh, const Profile& p) {
    std::uint64_t calls = 0, large = 0, imports = 0, exports = 0, bools = 0;
    double kernelSeconds = 0;
    for (const auto& [stage, row] : p.rows) {
      for (const EngineOpCount& c : row) {
        calls += c.calls;
        large += c.large;
        kernelSeconds += c.seconds();
      }
      imports += row[static_cast<std::size_t>(EngineOp::SolidFromMesh)].calls;
      exports += row[static_cast<std::size_t>(EngineOp::MeshFromSolid)].calls;
      bools += booleans(row);
    }
    qInfo("%-24s %zu triangles: %s in %.0f ms; %llu kernel calls (%.0f ms in the kernel), %llu Booleans, %llu imports, %llu exports, %llu calls on a whole product's worth of triangles", name, mesh.triangleCount(),
          p.outcome.success() ? "planned" : "refused", p.ms, static_cast<unsigned long long>(calls), 1e3 * kernelSeconds, static_cast<unsigned long long>(bools), static_cast<unsigned long long>(imports),
          static_cast<unsigned long long>(exports), static_cast<unsigned long long>(large));
    for (const auto& [stage, row] : p.rows) {
      std::uint64_t c = 0;
      double s = 0;
      for (const EngineOpCount& op : row) {
        c += op.calls;
        s += op.seconds();
      }
      std::string detail;
      for (std::size_t k = 0; k < row.size(); ++k)
        if (row[k].calls > 0) detail += std::string(" ") + engineOpName(static_cast<EngineOp>(k)) + " " + std::to_string(row[k].calls) + (row[k].large > 0 ? "(" + std::to_string(row[k].large) + " large)" : "");
      qInfo("    %-26s %5llu calls, %7.1f ms:%s", stage.c_str(), static_cast<unsigned long long>(c), 1e3 * s, detail.c_str());
    }
  }

 private slots:
  void theCountsOfAFlatAFlatWithRefusedCandidatesACurvedAndAThreePiecePlan() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Case> cases{{"box (flat)", box(30, 20, 40)}, {"frustum (2 refused for an inlet)", frustum(18, 9, 30, 48)}, {"wavy plate (curved)", wavyPlate(20, 24, 4, 6, 3)}, {"block with holes (three-piece)", blockWithHoles()}};
    for (const Case& c : cases) {
      const Profile p = profile(c.mesh, c.name);
      QVERIFY2(p.outcome.success(), describe(p.outcome).c_str());
      print(c.name, c.mesh, p);
      std::uint64_t calls = 0;
      for (const auto& [stage, row] : p.rows)
        for (const EngineOpCount& op : row) calls += op.calls;
      QVERIFY(calls > 0);
    }
  }

  void theCountingEngineChangesNoResult() {
    // What a plan is, compared by what it holds: the number, the volume and the triangle count of every master and half, the fingerprint and the log. The order of the triangles in a mesh is NOT the
    // same through the counting engine as through the plain one (two plain engines agree with each other: printed below); the cause was not found, so the meshes are not compared triangle by
    // triangle, and the claim is the narrower one the assertions make.
    const MeshPayload m = frustum(18, 9, 30, 48);
    auto plain = createManifoldMeshEngine();
    const MasterMoldOutcome a = planTwoPartMasters(*plain, seedFor(m, "frustum"));
    const MasterMoldOutcome again = planTwoPartMasters(*plain, seedFor(m, "frustum"));
    qInfo("two runs on the same plain engine: the triangle lists of Master A are %s", a.plan->masters[0].mesh.indices == again.plan->masters[0].mesh.indices ? "identical" : "different");
    auto fresh = createManifoldMeshEngine();
    const MasterMoldOutcome other = planTwoPartMasters(*fresh, seedFor(m, "frustum"));
    qInfo("a second, fresh plain engine: the triangle lists of Master A are %s", a.plan->masters[0].mesh.indices == other.plan->masters[0].mesh.indices ? "identical" : "different");
    CountingMeshEngine counting(createManifoldMeshEngine());
    const MasterMoldOutcome b = planTwoPartMasters(counting, seedFor(m, "frustum"));
    QVERIFY(a.success() && b.success());
    QCOMPARE(b.plan->masters.size(), a.plan->masters.size());
    for (std::size_t i = 0; i < a.plan->masters.size(); ++i) {
      QCOMPARE(b.plan->masters[i].facts.volumeMm3, a.plan->masters[i].facts.volumeMm3);
      QCOMPARE(b.plan->masters[i].facts.triangleCount, a.plan->masters[i].facts.triangleCount);
      QCOMPARE(b.plan->halves[i].facts.volumeMm3, a.plan->halves[i].facts.volumeMm3);
    }
    QCOMPARE(b.plan->fingerprint, a.plan->fingerprint);
    QCOMPARE(b.plan->searchLog.size(), a.plan->searchLog.size());
  }
};

QTEST_GUILESS_MAIN(TstMasterConstructionProfile)
#include "tst_master_construction_profile.moc"
