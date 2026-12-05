// Step 043: a candidate that cannot be built should be refused before the expensive Booleans are spent on it. The cheap checks that depend only on the product, the axis and the profile (the
// registration keys' room, the printer's build volume, a final-cast inlet whose base lies wholly inside the product) are made before the two working halves are cut. Only a check that is exact
// refuses a candidate: the same check as before, in another place, so the same candidates are refused for the same reasons and the others reach the same Booleans.

#include <QtTest>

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
  }

  void aMasterThatCannotFitThePrinterIsRefusedBeforeAnythingIsCut() {
    const Run r = plan(box(30, 20, 40), "box on a small printer", MasterProcessProfile{}, Point3{20, 20, 20});
    QVERIFY(!r.outcome.success());
    QVERIFY2(describe(r.outcome).find("build volume") != std::string::npos, describe(r.outcome).c_str());
    QCOMPARE(r.halvesStages, 0);
  }
};

QTEST_GUILESS_MAIN(TstMasterEarlyRejection)
#include "tst_master_early_rejection.moc"
