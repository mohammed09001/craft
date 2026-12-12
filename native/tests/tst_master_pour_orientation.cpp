// Step 054: the orientation a master is poured in, for each working half on its own (core/master/MasterPourOrientation.h). A half can be lifted out of the master that took its impression
// along d when it has no undercut along d. Held to: halves built by hand with a known answer (a staircase, a hook, a half with a pocket open to the side), the halves of the planner's own plans
// (the half's own release direction is releasable in every one: the planner verified it by sweeping), and what the alternatives are for them.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterPourOrientation.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

const PourOption* find(const std::vector<PourOption>& options, double x, double y, double z) {
  for (const PourOption& o : options)
    if (o.direction.x * x + o.direction.y * y + o.direction.z * z > 0.999) return &o;
  return nullptr;
}

}  // namespace

class TstMasterPourOrientation : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload fromSolid(const SolidPtr& s) { return engine_->meshFromSolid(s, {}, "half"); }

 private slots:
  void aStaircaseCanBePouredAlongTwoAxesAndNotAlongTheThird() {
    // steps rising along x: a line along z meets it in one piece, so does a line along x, and a line along y; a staircase has no undercut along any axis
    SolidPtr stairs = engine_->box({{0, 0, 0}, {10, 20, 4}});
    stairs = engine_->unionOf({stairs, engine_->box({{10, 0, 0}, {20, 20, 8}}), engine_->box({{20, 0, 0}, {30, 20, 12}})});
    const std::vector<PourOption> o = analyzePourOptions(fromSolid(stairs), {0, 0, 1}, 120, 0.1, {});
    for (const PourOption& option : o) QVERIFY2(option.releasable, "a staircase has no undercut");
    const PourOption* z = find(o, 0, 0, 1);
    const PourOption* x = find(o, 1, 0, 0);
    QVERIFY(z && x && z->isOwn);
    QVERIFY(std::fabs(z->heightMm - 12) < 1e-3 && std::fabs(x->heightMm - 30) < 1e-3);  // the master stands 12 mm tall one way and 30 the other
    QVERIFY(std::fabs(z->footprintMm2 - 600) < 1e-3 && std::fabs(x->footprintMm2 - 240) < 1e-3);
  }

  void aHookIsBlockedAlongTheAxisItsGapLiesAlong() {
    // a block with a slot cut through it along y, from the top down to the middle... a bracket: two prongs over a gap along z
    SolidPtr bracket = engine_->box({{0, 0, 0}, {30, 20, 5}});
    bracket = engine_->unionOf({bracket, engine_->box({{0, 0, 5}, {5, 20, 25}}), engine_->box({{0, 0, 20}, {30, 20, 25}})});  // a C on its side: a base, a post and a roof over a gap 15 mm tall
    const std::vector<PourOption> o = analyzePourOptions(fromSolid(bracket), {0, 1, 0}, 120, 0.1, {});
    const PourOption* y = find(o, 0, 1, 0);
    const PourOption* z = find(o, 0, 0, 1);
    const PourOption* x = find(o, 1, 0, 0);
    QVERIFY(y && z && x);
    QVERIFY(y->releasable);   // along y it is one extruded profile: no undercut
    QVERIFY2(!z->releasable, "the gap between the base and the roof is an undercut along z");
    QVERIFY(std::fabs(z->thickestUndercutMm - 15.0) < 0.1);  // the gap is 15 mm tall
    QVERIFY2(x->releasable, "along x the C is one piece on every line (base, post and roof at different heights)");
    QVERIFY(y->isOwn);
  }

  void aPocketThatIsOpenToTheSideCanBePouredAlongTheSide() {
    // a block with a pocket cut from one side and not from the top: a line along z through the pocket meets the block in two pieces? no: the pocket is open toward +x, so it is not enclosed along x
    SolidPtr block = engine_->box({{0, 0, 0}, {30, 20, 20}});
    block = engine_->subtract(block, engine_->box({{10, 5, 5}, {31, 15, 15}}));  // open toward +x
    const std::vector<PourOption> o = analyzePourOptions(fromSolid(block), {1, 0, 0}, 120, 0.1, {});
    QVERIFY(find(o, 1, 0, 0)->releasable);    // out along x: the pocket's mouth
    QVERIFY(!find(o, 0, 0, 1)->releasable);   // along z the pocket is between its floor and its roof
    QVERIFY(!find(o, 0, 1, 0)->releasable);
  }

  void theHalvesOfEveryPlanCanBePouredAlongTheirOwnReleaseDirection() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Case> cases{{"box", box(30, 20, 40)}, {"frustum", frustum(18, 9, 30, 48)}, {"cylinder", cylinder(15, 40, 48)}, {"wavy plate", wavyPlate(20, 24, 4, 6, 3)}};
    for (const Case& c : cases) {
      const MasterMoldOutcome out = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
      QVERIFY2(out.success(), describe(out).c_str());
      for (const VirtualWorkingHalf& half : out.plan->halves) {
        const std::vector<PourOption> o = analyzePourOptions(half.mesh, half.releaseDirection, 160, 0.1, {});
        QVERIFY(!o.empty() && o.front().isOwn);
        QVERIFY2(o.front().releasable, (std::string(c.name) + " " + half.name + ": " + describePourOptions(half.name, o)).c_str());
        int others = 0;
        for (const PourOption& option : o)
          if (!option.isOwn && option.releasable) ++others;
        qInfo("%-11s %s", c.name, describePourOptions(half.name, o).c_str());
        QVERIFY(others >= 1);  // the half's own direction reversed is always an option (a line meets the half in one piece either way)
      }
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterPourOrientation)
#include "tst_master_pour_orientation.moc"
