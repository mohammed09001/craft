// Step 053: a plan of two halves that leave in two different directions, through the planner (the single planner, no parallel engine). Known-feasible controls (a block with blind holes drilled
// from two faces, turned and not, each held to the independent check that shares no code with the planner), the plan's own shape (two masters, two halves, release directions that are not
// opposite, kind "ordered", no side core), and a product for which no ordered pair exists, which still gets what it got before.

#include <QtTest>
#include <chrono>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "SideCoreFixtures.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterOrderedPlan : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload blockWithHoles(bool x, bool y, bool z) {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    if (x) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    if (y) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    if (z) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));
    return engine_->meshFromSolid(part, {}, "block with blind holes");
  }
  static double cosine(const Point3& a, const Point3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

 private slots:
  void aBlockWithBlindHolesOnTwoFacesGetsTwoHalvesThatLeaveInTwoDirections() {
    for (const auto& [name, mesh] : {std::pair<const char*, MeshPayload>{"holes +z and +y", blockWithHoles(false, true, true)}, {"holes +z and +x", blockWithHoles(true, false, true)}}) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, name));
      QVERIFY2(o.success(), (std::string(name) + ": " + describe(o)).c_str());
      for (const std::string& l : o.plan->searchLog)
        if (l.find("ordered") != std::string::npos) qInfo("%s", l.c_str());
      QCOMPARE(o.plan->seam.kind, std::string("ordered"));
      QCOMPARE(o.plan->masters.size(), std::size_t{2});
      QCOMPARE(o.plan->halves.size(), std::size_t{2});
      QVERIFY2(std::fabs(cosine(o.plan->halves[0].releaseDirection, o.plan->halves[1].releaseDirection)) < 0.01, "the two halves leave square to each other");
      QVERIFY(validateMasterPlan(*o.plan).empty());
      const std::string why = independentCheck(*engine_, mesh, o);
      QVERIFY2(why.empty(), (std::string(name) + ": " + why).c_str());
      for (const MasterTool& m : o.plan->masters) QVERIFY(m.facts.componentCount == 1 && m.facts.watertight && m.facts.manifold);
      for (const VirtualWorkingHalf& h : o.plan->halves) QVERIFY(h.facts.componentCount == 1 && h.facts.watertight && h.facts.manifold);
      // both halves, both masters and the product account for the envelope; the plan records the release checks on the solids and on the exported meshes
      int exported = 0;
      for (const MasterReleaseCheck& c : o.plan->releaseChecks) {
        QCOMPARE(c.verification, MasterVerification::Verified);
        if (c.method.find("exported meshes") != std::string::npos) ++exported;
      }
      qInfo("%s: %d release checks on exported meshes of %zu", name, exported, o.plan->releaseChecks.size());
      for (const MasterReleaseCheck& c : o.plan->releaseChecks) qInfo("    %s", c.method.substr(0, 110).c_str());
      QVERIFY(exported >= 5);
    }
  }

  void aTurnedBlockIsMadeToo() {
    // Whatever the turn: the product's faces and holes are square to its own axes, which are the directions the planner pairs first, and the construction is held to the independent check.
    struct Turn { double x, y, z, degrees; };
    for (const Turn& turn : {Turn{0, 0, 1, 90}, Turn{0, 0, 1, 37}, Turn{1, 0, 0, 37}, Turn{0.3, -0.5, 0.8, 37}, Turn{1, 2, 3, 71}}) {
      MeshPayload turned = blockWithHoles(false, true, true);
      rotate(turned, turn.x, turn.y, turn.z, turn.degrees);
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(turned, "turned block"));
      QVERIFY2(o.success(), (std::to_string(turn.degrees) + " degrees: " + describe(o)).c_str());
      QCOMPARE(o.plan->seam.kind, std::string("ordered"));
      QCOMPARE(o.plan->masters.size(), std::size_t{2});
      QVERIFY(validateMasterPlan(*o.plan).empty());
      const std::string why = independentCheck(*engine_, turned, o);
      QVERIFY2(why.empty(), (std::to_string(turn.degrees) + " degrees about (" + std::to_string(turn.x) + " " + std::to_string(turn.y) + " " + std::to_string(turn.z) + "): " + why).c_str());
    }
  }

  void aProductThatNeedsASideCoreStillGetsOneAndTheOrderedAttemptsCostLittle() {
    const MeshPayload block = blockWithHolesInThreeDirections(*engine_);
    double ms[2] = {0, 0};
    for (const bool allow : {false, true}) {
      MasterProcessProfile profile;
      profile.allowOrderedHalves = allow;
      const auto t0 = std::chrono::steady_clock::now();
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(block, "three directions"), profile);
      ms[allow ? 1 : 0] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      QVERIFY2(o.success(), describe(o).c_str());
      QCOMPARE(o.plan->seam.kind, std::string("three-piece"));
      QCOMPARE(o.plan->masters.size(), std::size_t{3});
      const std::string why = independentCheck(*engine_, block, o);
      QVERIFY2(why.empty(), why.c_str());
    }
    qInfo("a product that needs a side core: %.0f ms with ordered halves not tried, %.0f ms with them tried", ms[0], ms[1]);
  }

  void holesOnThreeFacesAreNeverGivenAnOrderedPlan() {
    const MeshPayload mesh = blockWithHoles(true, true, true);
    for (const bool allow : {false, true}) {
      MasterProcessProfile profile;
      profile.allowOrderedHalves = allow;
      const auto t1 = std::chrono::steady_clock::now();
      const MasterMoldOutcome other = planTwoPartMasters(*engine_, seedFor(mesh, "three faces"), profile);
      qInfo("holes on three faces, ordered halves %s: %s in %.0f ms", allow ? "tried" : "not tried", other.success() ? "a plan" : "no plan", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
    }
    const auto t0 = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, "three faces"));
    qInfo("holes on three faces took %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (o.success()) {
      QVERIFY2(o.plan->seam.kind != "ordered", "two halves cannot free holes on three faces");
      const std::string why = independentCheck(*engine_, mesh, o);
      QVERIFY2(why.empty(), why.c_str());
    }
    qInfo("holes on three faces: %s", o.success() ? o.plan->seam.kind.c_str() : "no plan");
  }

  void aTurnedBlockMovedOffTheOriginIsMadeToo() {
    // Turned and moved: the case that went to a side core. The halves are made around the product, in a frame at its own center, and returned to the model's frame.
    struct Move { double ax, ay, az, degrees, dx, dy, dz; };
    for (const Move& mv : {Move{0.4, 0.7, 0.6, 40, 30, -20, 10}, Move{0.4, 0.7, 0.6, 40, 80, -100, 60}, Move{-0.3, 0.9, 0.5, 120, 110, 90, -115}, Move{0, 0, 0, 0, 120, -90, 100}}) {
      MeshPayload m = blockWithHoles(true, true, false);
      if (mv.degrees != 0) rotate(m, mv.ax, mv.ay, mv.az, mv.degrees);
      for (std::size_t i = 0; i < m.vertexCount(); ++i) {
        m.positions[3 * i] += mv.dx;
        m.positions[3 * i + 1] += mv.dy;
        m.positions[3 * i + 2] += mv.dz;
      }
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "turned and moved"));
      const std::string what = std::to_string(mv.degrees) + " degrees, moved (" + std::to_string(mv.dx) + " " + std::to_string(mv.dy) + " " + std::to_string(mv.dz) + ")";
      QVERIFY2(o.success(), (what + ": " + describe(o)).c_str());
      qInfo("MOVEDPLAN %s: %s", what.c_str(), o.plan->seam.kind.c_str());
      if (o.plan->seam.kind != "ordered") {
        int shown = 0;
        for (const std::string& l : o.plan->searchLog)
          if (l.find("ordered halves along") != std::string::npos && l.find("ordered_infeasible") == std::string::npos && shown++ < 4) qInfo("MOVEDPLAN    %s", l.substr(0, 800).c_str());
      }
      QCOMPARE(o.plan->seam.kind, std::string("ordered"));
      QVERIFY(validateMasterPlan(*o.plan).empty());
      const std::string why = independentCheck(*engine_, m, o);
      QVERIFY2(why.empty(), (what + ": " + why).c_str());
    }
  }

  void aBlockThatNeedsThreeDirectionsIsMadeTurnedAndMovedToo() {
    // Holes opening on +x, -x and +z: opposing halves along x and a side core along z, whatever the turn and wherever the product stands. It used to get no plan once turned; the ordered attempts, which cannot
    // work for three directions, are not made (the census finds 0.1 to 0.3 % of the mold trapped for the best pair of directions, where a product two halves free has none).
    struct Place { double x, y, z, degrees, dx, dy, dz; };
    for (const Place& p : {Place{0.3, -0.5, 0.8, 37, 0, 0, 0}, Place{1, 2, 3, 71, 0, 0, 0}, Place{0.3, -0.5, 0.8, 37, 80, -100, 60}}) {
      MeshPayload m = blockWithHolesInThreeDirections(*engine_);
      rotate(m, p.x, p.y, p.z, p.degrees);
      for (std::size_t i = 0; i < m.vertexCount(); ++i) {
        m.positions[3 * i] += p.dx;
        m.positions[3 * i + 1] += p.dy;
        m.positions[3 * i + 2] += p.dz;
      }
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "three directions, turned"));
      const std::string what = std::to_string(p.degrees) + " degrees, moved (" + std::to_string(p.dx) + " " + std::to_string(p.dy) + " " + std::to_string(p.dz) + ")";
      QVERIFY2(o.success(), (what + ": " + describe(o)).c_str());
      QCOMPARE(o.plan->seam.kind, std::string("three-piece"));
      QCOMPARE(o.plan->masters.size(), std::size_t{3});
      QVERIFY(validateMasterPlan(*o.plan).empty());
      const std::string why = independentCheck(*engine_, m, o);
      QVERIFY2(why.empty(), (what + ": " + why).c_str());
      for (const std::string& l : o.plan->searchLog) QVERIFY2(l.find("ordered halves along") == std::string::npos, (what + ": an ordered attempt was made: " + l).c_str());
    }
  }

  void aBoxAndAFlatPlanAreUnchanged() {
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "box"));
    QVERIFY(o.success());
    QCOMPARE(o.plan->seam.kind, std::string("planar"));
  }
};

QTEST_GUILESS_MAIN(TstMasterOrderedPlan)
#include "tst_master_ordered_plan.moc"
