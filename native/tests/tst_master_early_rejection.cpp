// Step 043: a candidate that cannot be built should be refused before the expensive Booleans are spent on it. The cheap checks that depend only on the product, the axis and the profile (the
// registration keys' room, the printer's build volume, a final-cast inlet whose base lies wholly inside the product) are made before the two working halves are cut. Only a check that is exact
// refuses a candidate: the same check as before, in another place, so the same candidates are refused for the same reasons and the others reach the same Booleans.

#include <QtTest>

#include <algorithm>
#include <chrono>
#include <map>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Run {
  MasterMoldOutcome outcome;
  double ms = 0;
  int halvesStages = 0;           // candidates that reached the cutting of the working halves
  double firstHalvesMs = 0;       // when the first of them started
  std::vector<double> halvesAt;   // when each of them started
  std::vector<std::string> noInlet;  // search-log lines of candidates refused for want of an inlet
};

}  // namespace

class TstMasterEarlyRejection : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  Run plan(const MeshPayload& mesh, const std::string& name, const MasterProcessProfile& profile = MasterProcessProfile{}, std::optional<Point3> printer = std::nullopt) {
    Run run;
    MasterSeedSnapshot seed = seedFor(mesh, name);
    seed.printerBuildVolume = printer;
    MasterMoldEngineHooks hooks;
    hooks.onStage = [&](const MasterMoldProgressStage& s) {
      if (s.stage == "building_working_halves" && s.detail && s.detail->find("working-mold halves") != std::string::npos) {
        if (run.halvesStages++ == 0) run.firstHalvesMs = s.elapsedMs;
        run.halvesAt.push_back(s.elapsedMs);
      }
    };
    const auto t0 = std::chrono::steady_clock::now();
    run.outcome = planTwoPartMasters(*engine_, seed, profile, hooks);
    run.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const std::vector<std::string>& log = run.outcome.success() ? run.outcome.plan->searchLog : run.outcome.failure->diagnostics;
    for (const std::string& line : log)
      if (line.find("built candidate") != std::string::npos && line.find("no_inlet") != std::string::npos) run.noInlet.push_back(line);
    return run;
  }

  /// Every triangle split in four by its edge midpoints, `levels` times: the same surface (the new vertices lie on the old faces), more triangles for the Booleans to work through.
  static MeshPayload subdivided(MeshPayload m, int levels) {
    for (int level = 0; level < levels; ++level) {
      std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> mid;
      const auto midpoint = [&](std::uint32_t a, std::uint32_t b) {
        const auto key = std::make_pair(std::min(a, b), std::max(a, b));
        const auto it = mid.find(key);
        if (it != mid.end()) return it->second;
        const std::uint32_t id = static_cast<std::uint32_t>(m.vertexCount());
        for (int k = 0; k < 3; ++k) m.positions.push_back(0.5 * (m.positions[3 * a + static_cast<std::size_t>(k)] + m.positions[3 * b + static_cast<std::size_t>(k)]));
        mid[key] = id;
        return id;
      };
      std::vector<std::uint32_t> next;
      for (std::size_t t = 0; t < m.indices.size(); t += 3) {
        const std::uint32_t a = m.indices[t], b = m.indices[t + 1], c = m.indices[t + 2];
        const std::uint32_t ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
        next.insert(next.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
      }
      m.indices = std::move(next);
    }
    return m;
  }

 private slots:
  void aCandidateWithoutAnInletIsRefusedAndTheViableOneIsStillReached() {
    // A frustum (base radius 18, top radius 9, 30 mm tall, 48 facets): released along its axis it has a flat seam with an inlet; released across, the 3 mm channel cannot stand wholly inside the
    // narrow top, so two of its three candidates have no inlet. Subdivided, the same surface with more triangles.
    for (const int levels : {0, 1, 2}) {
      const MeshPayload mesh = subdivided(frustum(18, 9, 30, 48), levels);
      const Run r = plan(mesh, "frustum subdivided " + std::to_string(levels));
      qInfo("frustum subdivided %d times (%zu triangles): %s in %.0f ms; %d candidate(s) reached the working halves (the first at %.0f ms); %zu refused for want of an inlet", levels, mesh.indices.size() / 3,
            r.outcome.success() ? "planned" : describe(r.outcome).substr(0, 60).c_str(), r.ms, r.halvesStages, r.firstHalvesMs, r.noInlet.size());
      std::string at;
      for (const double t : r.halvesAt) at += " " + std::to_string(static_cast<int>(t));
      qInfo("   working halves started at (ms):%s", at.c_str());
      QVERIFY2(r.outcome.success(), describe(r.outcome).c_str());
      QVERIFY(independentCheck(*engine_, mesh, r.outcome).empty());
      QCOMPARE(r.noInlet.size(), std::size_t(2));  // the shape was chosen for having two candidates without an inlet
      QCOMPARE(r.halvesStages, 1);                 // and only the viable one is given the Booleans
    }
  }

  void aKeyTooTallForItsDraftIsRefusedBeforeAnythingIsCut() {
    MasterProcessProfile profile;
    profile.keyHeightMm = 60;
    profile.keyDraftDeg = 15;
    const Run r = plan(box(30, 20, 40), "box with impossible keys", profile);
    QVERIFY(!r.outcome.success());
    QVERIFY2(describe(r.outcome).find("registration keys are too tall") != std::string::npos || (r.outcome.failure && r.outcome.failure->subcode == "registration_keys"), describe(r.outcome).c_str());
    QCOMPARE(r.halvesStages, 0);
    QCOMPARE(r.outcome.failure->subcode, std::string("registration_keys"));
    for (const std::string& line : r.outcome.failure->diagnostics) QVERIFY2(line.find("orientations:") == std::string::npos, "nothing was searched: the refusal is the same for every axis");
  }

  void aMasterThatCannotFitThePrinterIsRefusedBeforeAnythingIsCut() {
    const Run r = plan(box(30, 20, 40), "box on a small printer", MasterProcessProfile{}, Point3{20, 20, 20});
    QVERIFY(!r.outcome.success());
    QVERIFY2(describe(r.outcome).find("build volume") != std::string::npos, describe(r.outcome).c_str());
    QCOMPARE(r.halvesStages, 0);
  }
  /// The wavy plate of the fixtures clipped flat at top and bottom: a thin-column seam, so a curved search that goes on to the refinement of an axis.
  MeshPayload clippedWavyPlate() {
    const SolidPtr wavy = engine_->solidFromMesh(wavyPlate(20, 24, 4, 6, 3), 1e-4, "wavy plate");
    MeshPayload m = engine_->meshFromSolid(engine_->intersect(wavy, engine_->box({{-30, -30, -2}, {30, 30, 5}})), {}, "clipped wavy plate");
    rotate(m, 0.4, -0.6, 0.5, 63);  // as the fixtures place it: turned, so that no axis of the world is the release axis
    return m;
  }

  static bool logHas(const MasterMoldOutcome& o, const std::string& text) {
    const std::vector<std::string>& log = o.success() ? o.plan->searchLog : o.failure->diagnostics;
    return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
  }

  void anOffsetOnAnAxisRefusedForWantOfAnInletIsSkippedNotBuilt() {
    // An inlet no profile radius can satisfy: every oriented axis is refused. Each axis has up to three offsets in the build order; the refusal does not depend on the offset, so only the first
    // of each oriented axis is built, and the others are said to be skipped and do not use up the cap on constructed candidates.
    MasterProcessProfile profile;
    profile.sprueRadiusMm = 500;
    const Run r = plan(box(30, 20, 40), "box without an inlet", profile);
    QVERIFY(!r.outcome.success());
    const std::vector<std::string>& log = r.outcome.failure->diagnostics;
    std::vector<std::string> built, skipped;
    for (const std::string& l : log) {
      if (l.find("built candidate") != std::string::npos) built.push_back(l.substr(l.find("axis")));
      if (l.find("skipped candidate") != std::string::npos) skipped.push_back(l);
    }
    QVERIFY2(!skipped.empty(), "no offset was skipped");
    for (std::size_t i = 0; i < built.size(); ++i)
      for (std::size_t j = i + 1; j < built.size(); ++j) QVERIFY2(built[i].substr(0, built[i].find(", offset")) != built[j].substr(0, built[j].find(", offset")), (built[i] + " | " + built[j]).c_str());
    QVERIFY(logHas(r.outcome, "schedule: flat construction"));
    qInfo("built %zu, skipped %zu", built.size(), skipped.size());
  }

  void aRefinementDoesNotStartInTheReserveAtTheEndOfTheBudget() {
    const MeshPayload mesh = clippedWavyPlate();
    MasterMoldEngineHooks hooks;
    hooks.deadline = std::chrono::steady_clock::now() + std::chrono::hours(1);
    MasterProcessProfile roomy;  // an hour of budget and the default reserve: the refinement starts and the plan is found
    const MasterMoldOutcome found = planTwoPartMasters(*engine_, seedFor(mesh, "clipped wavy plate"), roomy, hooks);
    QVERIFY2(found.success(), describe(found).c_str());
    QVERIFY2(logHas(found, "axis refinement from"), "the shape was chosen for needing a refinement");
    QVERIFY(logHas(found, "schedule: flat construction"));
    MasterProcessProfile tight;  // the same hour, but a reserve larger than the whole of it: nothing may start once the flat search is over
    tight.validationReserveMs = 2 * 3600 * 1000.0;
    const MasterMoldOutcome refused = planTwoPartMasters(*engine_, seedFor(mesh, "clipped wavy plate"), tight, hooks);
    QVERIFY(!refused.success());
    QVERIFY2(logHas(refused, "of the budget (") && logHas(refused, "which a refinement needs to build and verify"), describe(refused).c_str());
    QVERIFY(!logHas(refused, "axis refinement from"));
  }
};

QTEST_GUILESS_MAIN(TstMasterEarlyRejection)
#include "tst_master_early_rejection.moc"
