// Step 057: does what the planner supports hold on a set it was not tuned on, and does it say plainly what it does not support? A set made for this step from a seed of its own, with labels from
// construction and not from the planner, in five groups: asymmetric products turned and moved off the axes, products that need a curved seam, direction-pair controls (a hole opening on each of two
// faces), thin features, and products that are trapped on purpose. For each: the outcome against the label, the exact number of outputs, the fidelity the plan reports, and the independent
// re-verification of the finished solids. Nothing is read from the planner to set a threshold: the process profile is the default and the labels are fixed before the run.
//
// Classes of motion, supported and not, are listed at the end with the evidence for each.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "SideCoreFixtures.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Prng {
  std::uint64_t s;
  double next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return static_cast<double>(s >> 11) / 9007199254740992.0;
  }
  double between(double lo, double hi) { return lo + (hi - lo) * next(); }
};

enum class Label { TwoMasters, ThreePieces, Trapped, NoInlet };

struct Case {
  std::string group, name;
  Label label;
  MeshPayload mesh;
};

void place(MeshPayload& m, Prng& prng) {
  rotate(m, prng.between(-1, 1), prng.between(-1, 1), prng.between(0.2, 1), prng.between(10, 170));
  const double dx = prng.between(-120, 120), dy = prng.between(-120, 120), dz = prng.between(-120, 120);
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    m.positions[3 * i] += dx;
    m.positions[3 * i + 1] += dy;
    m.positions[3 * i + 2] += dz;
  }
}

}  // namespace

class TstMasterGeneralization : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload fromSolid(const SolidPtr& s, const char* name) { return engine_->meshFromSolid(s, {}, name); }

  std::vector<Case> makeSet() {
    Prng prng{0x57A11CE5D00DF00Dull};
    std::vector<Case> set;
    const auto add = [&](const char* group, const char* name, Label label, MeshPayload m, bool turned = true) {
      if (turned) place(m, prng);
      set.push_back({group, name, label, std::move(m)});
    };
    // --- asymmetric products, turned and moved: a seam exists along one axis (labelled by construction)
    {
      SolidPtr l = engine_->unionOf({engine_->box({{0, 0, 0}, {40, 12, 10}}), engine_->box({{0, 12, 0}, {14, 30, 10}})});  // an L, thick 10
      add("asymmetric", "L bracket", Label::TwoMasters, fromSolid(l, "L"));
      SolidPtr plate = engine_->box({{0, 0, 0}, {50, 30, 8}});
      plate = engine_->subtract(plate, engine_->cylinder(5, 9, 32, {0, 0, 1}, {11, 8, -0.5}));  // an eccentric through hole along the thickness
      plate = engine_->unionOf({plate, engine_->cylinder(6, 7, 32, {0, 0, 1}, {38, 20, 8})});    // and an eccentric boss
      add("asymmetric", "plate, eccentric hole and boss", Label::TwoMasters, fromSolid(plate, "plate"));
      SolidPtr stepped = engine_->unionOf({engine_->box({{0, 0, 0}, {40, 25, 6}}), engine_->box({{0, 0, 6}, {25, 25, 14}}), engine_->box({{0, 0, 14}, {10, 25, 22}})});
      add("asymmetric", "three steps", Label::TwoMasters, fromSolid(stepped, "steps"));
      add("asymmetric", "offset cone and cylinder", Label::TwoMasters, lathe({{0, 0}, {14, 0}, {14, 8}, {6, 8}, {6, 26}, {0, 26}}, 40));
      MeshPayload tall = box(8, 14, 60);
      add("asymmetric", "tall bar", Label::TwoMasters, tall);
    }
    // --- products that need a curved seam
    add("curved seam", "wavy plate, long period", Label::TwoMasters, wavyPlate(24, 28, 3, 9, 4));
    add("curved seam", "wavy plate, short period", Label::TwoMasters, wavyPlate(18, 26, 2.5, 4.5, 3));
    add("curved seam", "wavy plate, large", Label::TwoMasters, wavyPlate(30, 36, 4, 8, 5));
    // --- direction pairs: a hole opening on each of two faces: a pair of directions covers the mold, no single axis does
    for (const bool xz : {false, true}) {
      SolidPtr b = engine_->box({{-15, -15, -15}, {15, 15, 15}});
      b = engine_->subtract(b, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
      b = engine_->subtract(b, xz ? engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}) : engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
      add("direction pair", xz ? "holes +x and +z, turned and moved" : "holes +x and +y, turned and moved", Label::TwoMasters, fromSolid(b, "pair"));  // step 053: two halves, turned and moved off the origin by up to 120 mm
      MeshPayload square = fromSolid(b, "pair");
      add("direction pair", xz ? "holes +x and +z, in axis" : "holes +x and +y, in axis", Label::TwoMasters, square, false);  // step 053: two halves in two directions make it with no side core
    }
    // a product that still needs a side core: holes on +x, -x and +z
    add("direction pair", "holes +x, -x and +z, in axis", Label::ThreePieces, blockWithHolesInThreeDirections(*engine_), false);
    add("direction pair", "holes +x, -x and +z, turned and moved", Label::ThreePieces, blockWithHolesInThreeDirections(*engine_));  // it used to get no plan once turned
    // --- thin features
    {
      SolidPtr rib = engine_->unionOf({engine_->box({{0, 0, 0}, {40, 30, 3}}), engine_->box({{10, 14.5, 3}, {30, 15.5, 13}})});  // a rib 1 mm thick on a plate 3 mm thick
      add("thin features", "plate with a 1 mm rib", Label::TwoMasters, fromSolid(rib, "rib"));
      SolidPtr pin = engine_->unionOf({engine_->box({{0, 0, 0}, {30, 30, 8}}), engine_->cylinder(0.6, 6, 16, {0, 0, 1}, {12, 18, 8})});  // a pin 1.2 mm across
      add("thin features", "block with a 1.2 mm pin", Label::TwoMasters, fromSolid(pin, "pin"));
      SolidPtr cup = engine_->subtract(engine_->cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(7, 21, 48, {0, 0, 1}, {0, 0, 1.5}));  // a wall 7 mm thick, a floor 1.5 mm
      add("thin features", "cup with a 7 mm wall", Label::TwoMasters, fromSolid(cup, "cup"));
      // A product every part of which is thinner than the final-cast inlet (a channel of radius 3 mm at the least, whose base disc must lie wholly inside the product) has no place for one: a
      // refusal by construction, whatever the seam. (A first version of this set labelled it as supported; the planner was right.)
      SolidPtr thinCup = engine_->subtract(engine_->cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(12.5, 21, 48, {0, 0, 1}, {0, 0, 1.5}));  // a wall 1.5 mm thick
      add("thin features", "cup with a 1.5 mm wall", Label::NoInlet, fromSolid(thinCup, "thin cup"));
    }
    // --- trapped on purpose
    {
      add("trapped", "hollow ball", Label::Trapped, fromSolid(engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0})), "ball"));
      SolidPtr three = engine_->box({{-15, -15, -15}, {15, 15, 15}});
      three = engine_->subtract(three, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
      three = engine_->subtract(three, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
      three = engine_->subtract(three, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));
      add("direction pair", "holes on three faces (cores in two directions)", Label::ThreePieces, fromSolid(three, "three"));  // it was refused as trapped: half A and two cores that leave along different directions free it
      SolidPtr cavity = engine_->subtract(engine_->box({{0, 0, 0}, {40, 40, 40}}), engine_->box({{12, 12, 12}, {28, 28, 28}}));
      add("trapped", "block with a closed cavity", Label::Trapped, fromSolid(cavity, "cavity"));
    }
    return set;
  }

 private slots:
  void theSupportedClassesPassAndTheTrappedOnesAreRefusedWithoutAFalseSuccess() {
    const std::vector<Case> set = makeSet();
    int failures = 0, checked = 0;
    std::string log;
    for (const Case& c : set) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
      std::string verdict;
      bool ok = false;
      if (c.label == Label::Trapped) {
        ok = !o.success() && o.code == MasterOutcomeCode::WitnessedObstruction;
        verdict = o.success() ? "SUCCESS (a false success)" : describe(o).substr(0, 60);
      } else if (c.label == Label::NoInlet) {
        ok = !o.success() && o.failure && o.failure->code == MasterOutcomeCode::ConstructionFailure && o.failure->subcode == "no_inlet";
        verdict = o.success() ? "SUCCESS" : describe(o).substr(0, 70);
      } else if (!o.success()) {
        verdict = "refused: " + describe(o).substr(0, 90);
      } else {
        const std::size_t pieces = o.plan->masters.size();
        const bool count = c.label == Label::TwoMasters ? pieces == 2 && o.plan->halves.size() == 2 : pieces >= 3 && pieces <= 5 && o.plan->halves.size() == pieces;
        const bool fidelity = o.plan->fidelity.measured && o.plan->fidelity.meanDeviationMm <= o.plan->fidelity.toleranceMm;
        const std::string check = independentCheck(*engine_, c.mesh, o);
        ok = count && fidelity && check.empty();
        verdict = std::to_string(pieces) + " pieces, " + o.plan->seam.kind + (fidelity ? "" : ", FIDELITY") + (check.empty() ? "" : ", independent check: " + check.substr(0, 60)) + (count ? "" : ", WRONG COUNT");
      }
      ++checked;
      if (!ok) ++failures;
      log += c.group + " / " + c.name + ": " + (ok ? "ok" : "NOT AS LABELLED") + " (" + verdict + ")\n";
      qInfo("%-16s %-34s %s: %s", c.group.c_str(), c.name.c_str(), ok ? "ok          " : "NOT AS LABELLED", verdict.c_str());
    }
    qInfo("%d cases, %d not as labelled", checked, failures);
    QVERIFY2(failures == 0, log.c_str());
  }

  void theMotionClassesThePlannerDoesNotImplementAreStatedAndNeverClaimed() {
    // What a plan can be is fixed by its contract: the releases are translations (a unit direction each), and `validateMasterPlan` refuses anything else. The classes below are the ones a product
    // might call for and this planner does not build; for each, the evidence that a plan never claims it.
    struct MotionClass {
      const char* name;
      bool implemented;
      const char* evidence;
    };
    const std::vector<MotionClass> classes{
        {"two halves, opposite translations along one axis, a flat seam", true, "tst_master_fixtures, tst_master_campaign, this set"},
        {"two halves, opposite translations along one axis, a curved (height-field) seam", true, "tst_master_fixtures (curved), this set"},
        {"two halves and one to three side cores, translations along their own directions (a pair of square directions)", true, "tst_master_twopart (three-piece), this set"},
        {"two halves and side cores that each leave along their own direction (up to three cores)", true, "tst_master_ordered_plan (holes on three faces, on four directions, six faces refused), this set"},
        {"two halves leaving in two different, non-opposite directions, one after the other", true, "step 053: tst_master_ordered_exact, tst_master_ordered_plan, the two 'in axis' pair cases above; products whose half B is more than 1200 faces, or not freed by any pair tried, still go to a side core or are refused"},
        {"a half that turns, slides along a curve or moves by a combined motion", false, "not attempted: the contract has a unit translation direction per half and nothing else"},
        {"a cavity closed on every side (any motion)", false, "no mold exists: reported as a witnessed obstruction (the three cases above)"},
        {"a product with no part thick enough for the final-cast inlet (a channel of radius 3 mm or more inside the product)", false, "refused as construction_failure/no_inlet (the cup with a 1.5 mm wall above)"}};
    for (const MotionClass& c : classes) qInfo("%-3s %-100s %s", c.implemented ? "yes" : "NO", c.name, c.evidence);
    // the contract refuses a release that is not a unit translation
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "box"));
    QVERIFY(o.success());
    MasterMoldPlan broken = *o.plan;
    broken.halves[0].releaseDirection = {0, 0, 0};
    QVERIFY(!validateMasterPlan(broken).empty());
  }
};

QTEST_GUILESS_MAIN(TstMasterGeneralization)
#include "tst_master_generalization.moc"
