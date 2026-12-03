// Where flat planning spends its time (Phase 4, steps 033 to 045): the stage timeline of a plan on shapes of growing triangle counts, from the stage events the planner already emits, and the cost of
// the flat-axis scan on its own. This is the baseline the later steps are compared with; it prints and it checks a few bounds, it does not time-gate a build machine.

#include <QtTest>

#include <chrono>
#include <cmath>
#include <map>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterAxisSearch.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

struct Timeline {
  std::vector<std::pair<std::string, double>> stages;  // stage (and detail) -> milliseconds until the next one
  double totalMs = 0;
  std::string verdict;
};

/// The scan as it was before step 035 (one axis, branches and all), kept here as the reference the faster one is held to: exactly the same figures, bit for bit.
AxisScan referenceScan(const TriSet& t, const V3& u, double sine, double resolutionMm) {
  AxisScan s;
  const std::size_t tc = t.count();
  for (std::size_t i = 0; i < tc; ++i) {
    const double p0 = t.v[i * 9] * u[0] + t.v[i * 9 + 1] * u[1] + t.v[i * 9 + 2] * u[2];
    const double p1 = t.v[i * 9 + 3] * u[0] + t.v[i * 9 + 4] * u[1] + t.v[i * 9 + 5] * u[2];
    const double p2 = t.v[i * 9 + 6] * u[0] + t.v[i * 9 + 7] * u[1] + t.v[i * 9 + 8] * u[2];
    const double lo = std::min({p0, p1, p2}), hi = std::max({p0, p1, p2});
    s.minProj = std::min(s.minProj, lo);
    s.maxProj = std::max(s.maxProj, hi);
    const double nu = t.n[3 * i] * u[0] + t.n[3 * i + 1] * u[1] + t.n[3 * i + 2] * u[2];
    if (resolutionMm > 0 && std::fabs(nu) < 0.1 && (hi - lo) * std::fabs(nu) <= resolutionMm) continue;
    if (nu < -sine) s.lower = std::max(s.lower, hi);
    else if (nu > sine) s.upper = std::min(s.upper, lo);
  }
  return s;
}

}  // namespace

class TstMasterPlanningBench : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  Timeline run(const MeshPayload& mesh, const std::string& name) {
    Timeline t;
    std::vector<std::pair<std::string, double>> marks;
    MasterMoldEngineHooks hooks;
    hooks.onStage = [&](const MasterMoldProgressStage& s) { marks.emplace_back(s.stage + (s.detail ? " (" + *s.detail + ")" : ""), s.elapsedMs); };
    const auto started = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, name), {}, hooks);
    t.totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    t.verdict = o.success() ? "success" : std::string(masterOutcomeCodeName(o.code)) + "/" + o.failure->subcode;
    for (std::size_t i = 0; i < marks.size(); ++i) t.stages.emplace_back(marks[i].first, (i + 1 < marks.size() ? marks[i + 1].second : t.totalMs) - marks[i].second);
    return t;
  }

 private slots:
  void theStageTimelineOfAFlatPlanAtGrowingSizes() {
    struct Shape {
      std::string name;
      MeshPayload mesh;
    };
    std::vector<Shape> shapes;
    shapes.push_back({"box (12 triangles)", box(30, 20, 40)});
    shapes.push_back({"sphere", sphere(25, 24, 48)});
    shapes.push_back({"sphere", sphere(25, 100, 200)});
    shapes.push_back({"sphere", sphere(25, 240, 480)});
    shapes.push_back({"torus", torus(25, 8, 96, 48)});
    shapes.push_back({"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 400)});
    for (const Shape& shape : shapes) {
      const Timeline t = run(shape.mesh, shape.name);
      std::string line;
      for (const auto& [stage, ms] : t.stages) line += stage.substr(0, 38) + " " + std::to_string(static_cast<int>(ms)) + " ms; ";
      qInfo("%-18s %7zu triangles: %-9s %7.0f ms | %s", shape.name.c_str(), shape.mesh.triangleCount(), t.verdict.c_str(), t.totalMs, line.c_str());
    }
  }

  void theStageTimelineWhereFlatPlanningFailsAndTheSearchGoesOn() {
    // Shapes with no flat seam: the curved-seam search, the census and the trapped-mold counting are what a plan then costs.
    struct Shape {
      std::string name;
      MeshPayload mesh;
    };
    std::vector<Shape> shapes;
    shapes.push_back({"wavy plate 20", wavyPlate(20, 24, 4, 6, 3)});
    shapes.push_back({"wavy plate 20 fine", wavyPlate(20, 60, 4, 6, 3)});
    shapes.push_back({"dimpled blob", dimpledBlob(48)});
    shapes.push_back({"threaded prism", threadedPrism(6, 12, 30)});
    for (const Shape& shape : shapes) {
      const Timeline t = run(shape.mesh, shape.name);
      std::map<std::string, double> byStage;
      for (const auto& [stage, ms] : t.stages) byStage[stage.substr(0, stage.find(" ("))] += ms;
      std::string line;
      for (const auto& [stage, ms] : byStage) line += stage + " " + std::to_string(static_cast<int>(ms)) + " ms; ";
      qInfo("%-20s %7zu triangles: %-24s %7.0f ms | %s", shape.name.c_str(), shape.mesh.triangleCount(), t.verdict.c_str(), t.totalMs, line.c_str());
    }
  }

  void theFasterScanGivesExactlyTheFiguresOfTheScanItReplaced() {
    // On shapes of every kind (smooth, flat-faced, walls, a model turned), with and without the input's resolution, at the planner's sine: every figure of every axis, bit for bit.
    std::vector<MeshPayload> meshes = {box(30, 20, 40), sphere(25, 24, 48), torus(25, 8, 48, 24), lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 96), wavyPlate(20, 24, 4, 6, 3), threadedPrism(6, 12, 30), dimpledBlob(48)};
    MeshPayload turned = box(30, 20, 40);
    rotate(turned, 1, 2, 3, 47);
    meshes.push_back(turned);
    MeshPayload turnedFar = torus(25, 8, 48, 24);
    rotate(turnedFar, -2, 1, 0.5, 118);
    for (std::size_t i = 0; i < turnedFar.vertexCount(); ++i) turnedFar.positions[3 * i] += 300, turnedFar.positions[3 * i + 1] -= 100;
    meshes.push_back(turnedFar);
    std::size_t compared = 0;
    for (const MeshPayload& mesh : meshes) {
      const std::vector<float> pos(mesh.positions.begin(), mesh.positions.end());
      const TriSet tris = buildTriSet(pos, mesh.indices);
      const std::vector<V3> axes = candidateAxes(tris, pos);
      for (const double resolution : {0.0, 1e-5, 7e-5}) {
        std::vector<AxisScan> blocked(axes.size());
        for (std::size_t first = 0; first < axes.size(); first += 8) scanAxisBlock(tris, &axes[first], std::min<std::size_t>(8, axes.size() - first), 1e-5, resolution, &blocked[first]);
        for (std::size_t k = 0; k < axes.size(); ++k) {
          const AxisScan ref = referenceScan(tris, axes[k], 1e-5, resolution);
          QVERIFY2(blocked[k].minProj == ref.minProj && blocked[k].maxProj == ref.maxProj && blocked[k].lower == ref.lower && blocked[k].upper == ref.upper, "a figure differs from the reference scan");
          const AxisScan alone = scanAxis(tris, axes[k], 1e-5, resolution);
          QVERIFY(alone.lower == ref.lower && alone.upper == ref.upper && alone.minProj == ref.minProj && alone.maxProj == ref.maxProj);
          ++compared;
        }
      }
    }
    qInfo("%zu axis scans compared with the reference, all identical", compared);
  }

  void theFlatAxisScanAlone() {
    // 173 candidate axes judged on every triangle: the scan's cost per (axis x triangle), at growing sizes, and per thread count of the planner (it is serial inside scanAxis).
    for (const int rings : {24, 100, 240, 480}) {
      const MeshPayload mesh = sphere(25, rings, 2 * rings);
      const std::vector<float> pos(mesh.positions.begin(), mesh.positions.end());
      const TriSet tris = buildTriSet(pos, mesh.indices);
      const std::vector<V3> axes = candidateAxes(tris, pos);
      const auto t0 = std::chrono::steady_clock::now();
      double sink = 0;
      for (const V3& a : axes) sink += scanAxis(tris, a, 1e-5, 1e-5).upper;
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      // The same axes, in blocks of eight over the triangles, as the planner now judges them: the result is exactly the single scan's, the time is what this step is for.
      const auto t1 = std::chrono::steady_clock::now();
      std::vector<AxisScan> blocked(axes.size());
      for (std::size_t first = 0; first < axes.size(); first += 8) scanAxisBlock(tris, &axes[first], std::min<std::size_t>(8, axes.size() - first), 1e-5, 1e-5, &blocked[first]);
      const double blockedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
      for (std::size_t k = 0; k < axes.size(); ++k) {
        const AxisScan one = scanAxis(tris, axes[k], 1e-5, 1e-5);
        QCOMPARE(blocked[k].minProj, one.minProj);
        QCOMPARE(blocked[k].maxProj, one.maxProj);
        QCOMPARE(blocked[k].lower, one.lower);
        QCOMPARE(blocked[k].upper, one.upper);
      }
      qInfo("%7zu triangles, %3zu axes: one at a time %8.1f ms (%.2f ns per axis-triangle) [%g]; in blocks of eight %8.1f ms (%.2f ns), %.1f times faster, the same figures", tris.count(), axes.size(), ms,
            1e6 * ms / (static_cast<double>(axes.size()) * static_cast<double>(tris.count())), sink, blockedMs, 1e6 * blockedMs / (static_cast<double>(axes.size()) * static_cast<double>(tris.count())), ms / blockedMs);
    }
  }
};

QTEST_APPLESS_MAIN(TstMasterPlanningBench)
#include "tst_master_planning_bench.moc"
