// Step 066: the finished masters held to documented geometry criteria, measured on the output meshes (core/master/MasterPrintability.h): one closed body, standing on the bed, within the printer,
// a wall at least as thick as the plan declares and at least the thin-feature limit, and the overhang that needs support, reported. Real plans (flat, tapered, curved, three-piece, turned and moved,
// with and without a build volume) must meet them; masters made to break each criterion must be seen to.

#include <QtTest>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterPrintability.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

bool broken(const PrintabilityReport& r, const std::string& name) {
  for (const PrintCriterion& c : r.criteria)
    if (c.name == name) return !c.met;
  return false;
}

}  // namespace

class TstMasterPrintability : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload blockWithHoles() {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    MeshPayload block = engine_->meshFromSolid(part, {}, "block with two blind holes");
    rotate(block, 0.3, -0.5, 0.8, 37);  // turned: two halves in two directions no longer free it, so it still takes a side core (three pieces)
    return block;
  }

 private slots:
  void theFinishedMastersOfRealPlansMeetTheCriteria() {
    struct Case {
      const char* name;
      MeshPayload mesh;
      std::optional<Point3> printer;
    };
    MeshPayload turned = frustum(18, 9, 30, 48);
    rotate(turned, 1, 2, 3, 47);
    for (double& c : turned.positions) c += 150;
    const std::vector<Case> cases{{"box", box(30, 20, 40), std::nullopt},
                                  {"frustum", frustum(18, 9, 30, 48), Point3{250, 210, 210}},
                                  {"frustum, turned and moved", turned, Point3{250, 210, 210}},
                                  {"cylinder", cylinder(15, 40, 48), std::nullopt},
                                  {"wavy plate (curved)", wavyPlate(20, 24, 4, 6, 3), Point3{250, 210, 210}},
                                  {"block with two holes (three-piece)", blockWithHoles(), Point3{250, 210, 210}}};
    int masters = 0;
    for (const Case& c : cases) {
      MasterSeedSnapshot seed = seedFor(c.mesh, c.name);
      seed.printerBuildVolume = c.printer;
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed);
      QVERIFY2(o.success(), (std::string(c.name) + ": " + describe(o)).c_str());
      for (const MasterTool& tool : o.plan->masters) {
        const PrintabilityReport r = checkPrintability(tool, c.printer);
        qInfo("%-34s %s: %s", c.name, tool.name.c_str(), r.summary().c_str());
        QVERIFY2(r.met(), (std::string(c.name) + " " + tool.name + ": " + r.summary()).c_str());
        ++masters;
      }
      bool said = false;
      for (const std::string& l : o.plan->searchLog) said = said || l.find("printability, Master A") != std::string::npos;
      QVERIFY(said);
      for (const std::string& w : o.plan->warnings) QVERIFY2(w.find("printability criterion") == std::string::npos, w.c_str());
    }
    QVERIFY(masters >= 13);
  }

  void eachCriterionIsSeenToFailOnAMasterMadeToBreakIt() {
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "box"));
    QVERIFY(o.success());
    const MasterTool good = o.plan->masters[0];
    QVERIFY(checkPrintability(good, std::nullopt).met());

    MasterTool lifted = good;  // off the bed
    for (std::size_t i = 0; i < lifted.mesh.vertexCount(); ++i) lifted.mesh.positions[3 * i + 2] += 5;
    QVERIFY(broken(checkPrintability(lifted, std::nullopt), "stands on the bed"));

    const Point3 small{20, 20, 20};  // a printer too small
    QVERIFY(broken(checkPrintability(good, small), "fits the printer"));

    MasterTool twoBodies = good;  // a second body
    MeshPayload second = box(5, 5, 5);
    const std::uint32_t base = static_cast<std::uint32_t>(twoBodies.mesh.vertexCount());
    for (std::size_t i = 0; i < second.vertexCount(); ++i) {
      twoBodies.mesh.positions.push_back(second.positions[3 * i] + 500);
      twoBodies.mesh.positions.push_back(second.positions[3 * i + 1]);
      twoBodies.mesh.positions.push_back(second.positions[3 * i + 2] + 1);
    }
    for (const std::uint32_t idx : second.indices) twoBodies.mesh.indices.push_back(base + idx);
    QVERIFY(broken(checkPrintability(twoBodies, std::nullopt), "one closed body"));

    MasterTool thin = good;  // a wall that the plan declares thicker than it is
    thin.minimumWallMm = good.minimumWallMm * 3;
    QVERIFY(broken(checkPrintability(thin, std::nullopt), "wall as declared"));

    // a shell with a 0.5 mm wall: under the thin-feature limit
    SolidPtr shell = engine_->subtract(engine_->box({{0, 0, 0}, {40, 40, 30}}), engine_->box({{0.5, 0.5, 0.5}, {39.5, 39.5, 31}}));
    MasterTool thinShell = good;
    thinShell.mesh = engine_->meshFromSolid(shell, {}, "shell");
    thinShell.minimumWallMm = 0.5;
    const PrintabilityReport r = checkPrintability(thinShell, std::nullopt);
    QVERIFY(broken(r, "wall at least the thin-feature limit"));
    QVERIFY(!broken(r, "wall as declared"));

    // an overhang is reported and is not a failure
    SolidPtr table = engine_->unionOf({engine_->box({{0, 0, 0}, {40, 40, 3}}), engine_->box({{-10, -10, 3}, {50, 50, 8}})});  // a flange over a stem: a ledge facing down
    MasterTool ledge = good;
    ledge.mesh = engine_->meshFromSolid(table, {}, "ledge");
    ledge.minimumWallMm = 3;
    const PrintabilityReport t = checkPrintability(ledge, std::nullopt);
    QVERIFY2(t.overhangAreaMm2 > 1000, std::to_string(t.overhangAreaMm2).c_str());
    QVERIFY(t.met());
  }
};

QTEST_GUILESS_MAIN(TstMasterPrintability)
#include "tst_master_printability.moc"
