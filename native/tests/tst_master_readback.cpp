// The read-back of a plan's exported meshes (steps 076 and 077): each of the five overlaps, made to fail on its own, refuses the plan at the stage it belongs to with the words it has always had;
// the first refusal in the order of the checks is the one reported; a mesh that is not a solid is an error and is reported before a later refusal; and the volumes do not depend on the number of threads.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "master/MasterReadBack.h"

using namespace craft;
using namespace craft::planner;

namespace {

struct Layout {
  MeshPayload halves[2], masters[2], cast[2], product;
  double allowed[2] = {10.0, 10.0};
};

}  // namespace

class TstMasterReadBack : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload cube(double x) { return engine_->meshFromSolid(engine_->box({{x, 0, 0}, {x + 10, 10, 10}}), {}, "cube"); }
  /// Seven cubes 100 mm apart, so that no pair overlaps: half A at 0, half B at 100, the product at 200, master A at 300 and its cast half at 400, master B at 500 and its cast half at 600.
  Layout apart() {
    Layout l;
    l.halves[0] = cube(0);
    l.halves[1] = cube(100);
    l.product = cube(200);
    l.masters[0] = cube(300);
    l.cast[0] = cube(400);
    l.masters[1] = cube(500);
    l.cast[1] = cube(600);
    return l;
  }
  struct Judged {
    std::vector<double> volumes;
    std::vector<std::exception_ptr> errors;
    std::optional<ReadBackRefusal> refusal;
    bool threw = false;  // the judgment rethrew the error of the first pair that failed
  };
  Judged judge(const Layout& l, int maxThreads = 0) {
    Judged j;
    MasterMoldEngineHooks hooks;
    hooks.maxThreads = maxThreads;
    const std::vector<ReadBackOverlap> pairs = readBackOverlaps(l.halves, l.masters, l.product, l.cast, l.allowed);
    j.volumes = readBackOverlapVolumes(*engine_, pairs, 5e-7, hooks, j.errors);
    const std::string halfNames[2] = {"Working half A", "Working half B"}, masterNames[2] = {"Master A", "Master B"};
    try {
      j.refusal = judgeReadBack(pairs, j.volumes, j.errors, halfNames, masterNames);
    } catch (const CodedError&) {
      j.threw = true;
    }
    return j;
  }

 private slots:
  void pieceThatAreApartAreAsExported() {
    const Judged j = judge(apart());
    QVERIFY(!j.refusal);
    for (const double v : j.volumes) QCOMPARE(v, 0.0);
  }

  void eachOfTheFiveOverlapsRefusesAtItsOwnStageInItsOwnWords() {
    struct Case {
      const char* what;
      MasterReleaseStage stage;
      const char* words;
      double volume;
    };
    // k: which pair is made to overlap, by moving the second of its two meshes onto the first (a full cube: 1,000 mm^3).
    const Case cases[5] = {{"half A with the product", MasterReleaseStage::WorkingMoldAssembly, "Working half A as exported overlaps the product by 1000", 1000},
                           {"cast half A with master A", MasterReleaseStage::MasterToWorkingMold, "the cast Working half A overlaps Master A as exported by 1000 mm^3 (at most 10)", 1000},
                           {"half B with the product", MasterReleaseStage::WorkingMoldAssembly, "Working half B as exported overlaps the product by 1000", 1000},
                           {"cast half B with master B", MasterReleaseStage::MasterToWorkingMold, "the cast Working half B overlaps Master B as exported by 1000 mm^3 (at most 10)", 1000},
                           {"half A with half B", MasterReleaseStage::WorkingMoldAssembly, "the two working halves as exported overlap by 1000 mm^3.", 1000}};
    for (int k = 0; k < 5; ++k) {
      Layout l = apart();
      if (k == 0) l.product = cube(0);
      if (k == 1) l.cast[0] = cube(300);
      if (k == 2) l.product = cube(100);
      if (k == 3) l.cast[1] = cube(500);
      if (k == 4) l.halves[1] = cube(0);
      const Judged j = judge(l);
      QVERIFY2(j.refusal.has_value(), cases[k].what);
      QCOMPARE(j.refusal->stage, cases[k].stage);
      QVERIFY2(j.refusal->what.find(cases[k].words) != std::string::npos, (std::string(cases[k].what) + ": " + j.refusal->what).c_str());
      QVERIFY2(std::fabs(j.volumes[static_cast<std::size_t>(k)] - cases[k].volume) < 1e-3, cases[k].what);
    }
  }

  void aCastOverlapIsRefusedOnlyAboveWhatItIsAllowed() {
    Layout l = apart();
    l.cast[0] = engine_->meshFromSolid(engine_->box({{300, 0, 0}, {305, 10, 10}}), {}, "half a cube");  // 500 mm^3 of master A
    l.allowed[0] = 600;
    QVERIFY(!judge(l).refusal);
    l.allowed[0] = 400;
    const Judged j = judge(l);
    QVERIFY(j.refusal);
    QVERIFY2(j.refusal->what.find("(at most 400)") != std::string::npos, j.refusal->what.c_str());
  }

  void theFirstRefusalInTheOrderOfTheChecksIsTheOneReported() {
    Layout l = apart();
    l.cast[1] = cube(500);   // pair 3: cast half B with master B
    l.product = cube(100);   // pair 2: half B with the product (and nothing else: half A is at 0)
    const Judged j = judge(l);
    QVERIFY(j.refusal);
    QVERIFY2(j.refusal->what.find("Working half B as exported overlaps the product") != std::string::npos, j.refusal->what.c_str());
    QCOMPARE(j.refusal->stage, MasterReleaseStage::WorkingMoldAssembly);
  }

  void aMeshThatIsNotASolidIsAnErrorReportedBeforeALaterRefusal() {
    Layout l = apart();
    l.halves[0].positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};  // one triangle: not a closed solid
    l.halves[0].indices = {0, 1, 2};
    l.cast[1] = cube(500);  // a refusal at pair 3, later than the error at pair 0
    const Judged j = judge(l);
    QVERIFY(j.errors[0] != nullptr);
    QVERIFY2(j.threw && !j.refusal, "the error of the first pair must be rethrown, not the later refusal returned");
  }

  void theVolumesDoNotDependOnTheNumberOfThreads() {
    // Every pair overlapping by a different amount, so that a swapped pair or a lost one shows.
    Layout l = apart();
    l.product = engine_->meshFromSolid(engine_->box({{-3, 0, 0}, {7, 10, 10}}), {}, "product");  // 700 with half A; 0 with half B
    l.cast[0] = engine_->meshFromSolid(engine_->box({{300, 0, 0}, {304, 10, 10}}), {}, "cast");   // 400 with master A
    l.cast[1] = engine_->meshFromSolid(engine_->box({{500, 0, 0}, {502, 10, 10}}), {}, "cast");   // 200 with master B
    l.halves[1] = engine_->meshFromSolid(engine_->box({{-1, 0, 0}, {9, 10, 10}}), {}, "half B");  // 900 with half A; 600 with the product (product x from -3 to 7)
    const Judged one = judge(l, 1), many = judge(l, 0);
    QCOMPARE(one.volumes.size(), many.volumes.size());
    for (std::size_t k = 0; k < one.volumes.size(); ++k) {
      if (one.refusal && k > 0) break;  // pairs after the first refusal may be left unstarted
      QCOMPARE(one.volumes[k], many.volumes[k]);
    }
    QVERIFY(one.refusal && many.refusal);
    QCOMPARE(one.refusal->what, many.refusal->what);
    QCOMPARE(one.refusal->stage, many.refusal->stage);
  }
};

QTEST_APPLESS_MAIN(TstMasterReadBack)
#include "tst_master_readback.moc"
