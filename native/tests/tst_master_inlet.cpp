// Step 062: the final-cast inlet search. A site for the inlet is a point near the top of the product where a disc (a channel's base) lies wholly inside it; rays decide most sites before the
// Boolean (a point of the slab surely outside refuses it), and the Boolean accepts the one that is chosen. Audited and held to: controls (thin, small, tapered, turned, organic, a curved top) that
// all find an inlet and plan as valid, the Booleans of the inlet search counted (one intersection for a plan, whatever the product), products with no place for one that are refused and
// named, and the radii of the inlet written as the manufacturing constraints they are.

#include <QtTest>

#include "CountingMeshEngine.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTolerances.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterInlet : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  /// The intersections the planner asks of the kernel before the first working half is cut (the search for the inlet makes them, one for each site the rays did not refuse).
  std::uint64_t inletIntersections(const MeshPayload& mesh, MasterMoldOutcome* outcome = nullptr) {
    CountingMeshEngine counting(createManifoldMeshEngine());
    MasterMoldEngineHooks hooks;
    hooks.onStage = [&](const MasterMoldProgressStage& s) { counting.table()->setStage(s.stage); };
    MasterMoldOutcome o = planTwoPartMasters(counting, seedFor(mesh, "inlet"), MasterProcessProfile{}, hooks);
    std::uint64_t n = 0;
    for (const auto& [stage, row] : counting.table()->snapshot())
      if (stage == "choosing_seam") n += row[static_cast<std::size_t>(EngineOp::Intersect)].calls;
    if (outcome) *outcome = std::move(o);
    return n;
  }

 private slots:
  void theManufacturingConstraintIsNamedAndTheDefaultRadiusFollowsIt() {
    QCOMPARE(kInletRadiusShareOfExtent, 0.04);
    QCOMPARE(kInletRadiusMinMm, 3.0);
    QCOMPARE(kInletRadiusMaxMm, 8.0);
    QCOMPARE(kInletSmallestRadiusMm, 1.2);
    QVERIFY(kInletRadiusTries[0] == 1.0 && kInletRadiusTries[1] < kInletRadiusTries[0] && kInletRadiusTries[2] < kInletRadiusTries[1]);
  }

  void thinSmallTaperedTurnedAndOrganicProductsFindAnInletAndPlanAsValid() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    MeshPayload turned = frustum(18, 9, 30, 48);
    rotate(turned, 1, 2, 3, 47);
    const SolidPtr plate = engine_->box({{0, 0, 0}, {40, 30, 3.2}});
    const std::vector<Case> cases{{"thin plate, 3.2 mm", engine_->meshFromSolid(plate, {}, "plate")},
                                  {"small cube, 8 mm", box(8, 8, 8)},
                                  {"tapered, frustum", frustum(18, 9, 30, 48)},
                                  {"tapered, turned", turned},
                                  {"organic, dimpled blob", dimpledBlob(48)},
                                  {"curved top, wavy plate", wavyPlate(20, 24, 4, 6, 3)}};
    for (const Case& c : cases) {
      MasterMoldOutcome o;
      const std::uint64_t n = inletIntersections(c.mesh, &o);
      QVERIFY2(o.success(), (std::string(c.name) + ": " + describe(o)).c_str());
      QVERIFY2(independentCheck(*engine_, c.mesh, o).empty(), c.name);
      qInfo("%-26s planned; %llu intersection(s) made for the inlet (all candidates)", c.name, static_cast<unsigned long long>(n));
    }
  }

  void theBooleansOfAWavyPlateAreItsVentsAndNotItsInlet() {
    // The profile of step 058 showed 33 intersections in the construction of the wavy plate's halves and they were taken for the inlet's. They are the search for sites for air vents (one slab
    // check for each high point of the cavity, until the vents are full): with the vents off the same plan makes a handful, and the inlet's own search is one intersection either way.
    const MeshPayload wavy = wavyPlate(20, 24, 4, 6, 3);
    const auto count = [&](double ventRadius, std::uint64_t& inletStage, std::uint64_t& halvesStage) {
      CountingMeshEngine counting(createManifoldMeshEngine());
      MasterMoldEngineHooks hooks;
      hooks.onStage = [&](const MasterMoldProgressStage& s) { counting.table()->setStage(s.stage); };
      MasterProcessProfile profile;
      profile.ventRadiusMm = ventRadius;
      const MasterMoldOutcome o = planTwoPartMasters(counting, seedFor(wavy, "wavy"), profile, hooks);
      QVERIFY2(o.success(), describe(o).c_str());
      inletStage = halvesStage = 0;
      for (const auto& [stage, row] : counting.table()->snapshot()) {
        if (stage == "choosing_seam") inletStage += row[static_cast<std::size_t>(EngineOp::Intersect)].calls;
        if (stage == "building_working_halves") halvesStage += row[static_cast<std::size_t>(EngineOp::Intersect)].calls;
      }
    };
    std::uint64_t inletWith = 0, halvesWith = 0, inletWithout = 0, halvesWithout = 0;
    count(MasterProcessProfile{}.ventRadiusMm, inletWith, halvesWith);
    count(0.0, inletWithout, halvesWithout);
    qInfo("wavy plate: inlet search %llu intersection(s); halves %llu with vents, %llu without", static_cast<unsigned long long>(inletWith), static_cast<unsigned long long>(halvesWith), static_cast<unsigned long long>(halvesWithout));
    QCOMPARE(inletWith, std::uint64_t(1));
    QCOMPARE(inletWithout, std::uint64_t(1));
    QVERIFY(halvesWith >= 20);
    QVERIFY(halvesWithout <= 8);
  }

  void aProductWithNoPlaceForAnInletIsRefusedAndNamed() {
    // a needle 2 mm across (no disc of 1.2 mm radius fits wholly inside it), and a cup with a wall 1.5 mm thick
    const SolidPtr cup = engine_->subtract(engine_->cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(12.5, 21, 48, {0, 0, 1}, {0, 0, 1.5}));
    for (const auto& [name, mesh] : {std::pair<const char*, MeshPayload>{"needle, 2 mm across", cylinder(1.0, 40, 32)}, {"cup, wall 1.5 mm", engine_->meshFromSolid(cup, {}, "cup")}}) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, name));
      QVERIFY2(!o.success(), name);
      QVERIFY2(o.failure && o.failure->code == MasterOutcomeCode::ConstructionFailure && o.failure->subcode == "no_inlet", describe(o).c_str());
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterInlet)
#include "tst_master_inlet.moc"
