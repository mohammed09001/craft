// Where flat planning spends its time (Phase 4, steps 033 to 045): the stage timeline of a plan on shapes of growing triangle counts, from the stage events the planner already emits, and the cost of
// the flat-axis scan on its own. This is the baseline the later steps are compared with; it prints and it checks a few bounds, it does not time-gate a build machine.

#include <QtTest>

#include <bit>
#include <chrono>
#include <cmath>
#include <map>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterAxisSearch.h"
#include "master/MasterCoverage.h"
#include "master/MasterVoxels.h"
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

/// The direction sweep as it was before step 042: every voxel's neighbours by full index arithmetic and bounds tests. The reference the faster one is held to, voxel for voxel.
std::vector<std::uint8_t> referenceFreeAlong(const voxels::Grid& g, const std::vector<std::uint8_t>& solid, const std::array<double, 3>& d) {
  int major = 0;
  for (int a = 1; a < 3; ++a)
    if (std::fabs(d[static_cast<std::size_t>(a)]) > std::fabs(d[static_cast<std::size_t>(major)])) major = a;
  const int minorA = (major + 1) % 3, minorB = (major + 2) % 3;
  const int sign = d[static_cast<std::size_t>(major)] > 0 ? 1 : -1;
  const double slopeA = d[static_cast<std::size_t>(minorA)] / std::fabs(d[static_cast<std::size_t>(major)]), slopeB = d[static_cast<std::size_t>(minorB)] / std::fabs(d[static_cast<std::size_t>(major)]);
  const int offA[2] = {static_cast<int>(std::floor(slopeA)), static_cast<int>(std::ceil(slopeA))}, offB[2] = {static_cast<int>(std::floor(slopeB)), static_cast<int>(std::ceil(slopeB))};
  const int countA = offA[0] == offA[1] ? 1 : 2, countB = offB[0] == offB[1] ? 1 : 2;
  std::vector<std::uint8_t> freeVox(g.count(), 0);
  const int start = sign > 0 ? g.n[major] - 1 : 0, stop = sign > 0 ? -1 : g.n[major];
  for (int k = start; k != stop; k -= sign)
    for (int b = 0; b < g.n[minorB]; ++b)
      for (int a = 0; a < g.n[minorA]; ++a) {
        int c[3];
        c[major] = k;
        c[minorA] = a;
        c[minorB] = b;
        const std::size_t here = g.index(c[0], c[1], c[2]);
        if (solid[here]) continue;
        const int nk = k + sign;
        bool freeRay = nk < 0 || nk >= g.n[major];
        for (int ia = 0; ia < countA && !freeRay; ++ia)
          for (int ib = 0; ib < countB && !freeRay; ++ib) {
            const int na = a + offA[ia], nb = b + offB[ib];
            if (na < 0 || na >= g.n[minorA] || nb < 0 || nb >= g.n[minorB]) { freeRay = true; break; }
            int n[3];
            n[major] = nk;
            n[minorA] = na;
            n[minorB] = nb;
            if (freeVox[g.index(n[0], n[1], n[2])]) freeRay = true;
          }
        if (freeRay) freeVox[here] = 1;
      }
  return freeVox;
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

  void theCurvedSeamSearchSubstages() {
    // The same plans, every stage event on its own line: what the curved-seam path does with its time.
    for (const int n : {24, 60}) {
      const MeshPayload mesh = wavyPlate(20, n, 4, 6, 3);
      const Timeline t = run(mesh, "wavy " + std::to_string(n));
      qInfo("wavy plate, %zu triangles: %s, %.0f ms", mesh.triangleCount(), t.verdict.c_str(), t.totalMs);
      for (const auto& [stage, ms] : t.stages)
        if (ms >= 20) qInfo("   %6.0f ms  %s", ms, stage.substr(0, 110).c_str());
    }
  }

  void theCensusOnThreadsGivesTheCensusOnOneThread() {
    // The voxel census that ranks release axes when no flat seam exists (102 directions swept over the voxels): on one thread and on the job's default, the same answer to the last figure,
    // and the time of each.
    struct Shape {
      std::string name;
      MeshPayload mesh;
    };
    std::vector<Shape> shapes;
    shapes.push_back({"wavy plate", wavyPlate(20, 24, 4, 6, 3)});
    shapes.push_back({"sphere", sphere(25, 24, 48)});
    shapes.push_back({"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 96)});
    shapes.push_back({"torus", torus(25, 8, 48, 24)});
    for (const Shape& shape : shapes) {
      const std::vector<float> pos(shape.mesh.positions.begin(), shape.mesh.positions.end());
      MasterMoldEngineHooks one;
      one.maxThreads = 1;
      const auto t0 = std::chrono::steady_clock::now();
      const CoverageAnalysis a = analyzeTwoDirectionCoverage(pos, shape.mesh.indices, 14, 128, 96, one);
      const double oneMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      const auto t1 = std::chrono::steady_clock::now();
      const CoverageAnalysis b = analyzeTwoDirectionCoverage(pos, shape.mesh.indices, 14, 128, 96, {});
      const double manyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
      QCOMPARE(b.pairs, a.pairs);
      QCOMPARE(b.moldVolumeMm3, a.moldVolumeMm3);
      QCOMPARE(b.best.trappedMm3, a.best.trappedMm3);
      QCOMPARE(b.best.first.x, a.best.first.x);
      QCOMPARE(b.bestOpposing.trappedMm3, a.bestOpposing.trappedMm3);
      QCOMPARE(b.bestOpposing.first.z, a.bestOpposing.first.z);
      QCOMPARE(b.opposing.size(), a.opposing.size());
      for (std::size_t i = 0; i < a.opposing.size(); ++i) {
        QCOMPARE(b.opposing[i].trappedMm3, a.opposing[i].trappedMm3);
        QCOMPARE(b.opposing[i].first.x, a.opposing[i].first.x);
        QCOMPARE(b.opposing[i].first.y, a.opposing[i].first.y);
        QCOMPARE(b.opposing[i].first.z, a.opposing[i].first.z);
      }
      QCOMPARE(b.trappedComponents, a.trappedComponents);
      qInfo("%-10s census: one thread %6.0f ms, default threads %6.0f ms (%.1f times), the same answer", shape.name.c_str(), oneMs, manyMs, oneMs / manyMs);
    }
  }

  void theFasterDirectionSweepMarksExactlyTheVoxelsTheOldOneDid() {
    // Grids of several shapes and sizes (not cubes, so that the three strides differ), and directions in every octant, along an axis, on a diagonal and between: every voxel, both ways.
    struct Shape {
      MeshPayload mesh;
      int resolution;
    };
    std::vector<Shape> shapes = {{sphere(25, 24, 48), 40}, {box(30, 20, 40), 33}, {torus(25, 8, 48, 24), 64}, {lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48), 57}, {wavyPlate(20, 24, 4, 6, 3), 48}};
    std::size_t checked = 0, freeVoxels = 0;
    for (const Shape& shape : shapes) {
      const std::vector<float> pos(shape.mesh.positions.begin(), shape.mesh.positions.end());
      Bounds3 b = emptyBounds();
      for (std::size_t i = 0; i < shape.mesh.vertexCount(); ++i)
        for (int a = 0; a < 3; ++a) {
          b.min[a] = std::min(b.min[a], shape.mesh.positions[3 * i + static_cast<std::size_t>(a)]);
          b.max[a] = std::max(b.max[a], shape.mesh.positions[3 * i + static_cast<std::size_t>(a)]);
        }
      voxels::Grid g;
      const double margin = 5, longest = std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z}) + 2 * margin;
      g.voxel = longest / shape.resolution;
      for (int a = 0; a < 3; ++a) {
        g.origin[a] = b.min[a] - margin;
        g.n[a] = std::max(1, static_cast<int>(std::ceil((b.max[a] - b.min[a] + 2 * margin) / g.voxel)));
      }
      const std::vector<std::uint8_t> solid = voxels::voxelise(g, pos, shape.mesh.indices, {});
      std::vector<std::array<double, 3>> dirs = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {1, 1, 1}, {-1, 1, -1}, {0.3, -0.8, 0.5}, {-0.62, 0.1, -0.77}, {0.9, 0.9, 0.2}, {0.01, 0.02, -1}};
      for (int i = 0; i < 24; ++i) {
        const double z = 1 - (i + 0.5) / 12, r = std::sqrt(std::max(0.0, 1 - z * z)), phi = 2.399963 * i;
        dirs.push_back({r * std::cos(phi), r * std::sin(phi), z});
      }
      for (const auto& d : dirs) {
        const std::vector<std::uint8_t> now = voxels::freeAlong(g, solid, d), before = referenceFreeAlong(g, solid, d);
        QVERIFY2(now == before, "a voxel is marked differently from the old sweep");
        checked += now.size();
        for (const std::uint8_t v : now) freeVoxels += v;
      }
    }
    QVERIFY(freeVoxels > 0 && freeVoxels < checked);  // the comparison had both kinds of voxel in it
    qInfo("%zu voxel marks compared with the old sweep, all identical (%zu of them free)", checked, freeVoxels);
  }

  void whereTheCensusSpendsItsTimeOnOneThread() {
    const MeshPayload mesh = sphere(25, 24, 48);
    const std::vector<float> pos(mesh.positions.begin(), mesh.positions.end());
    voxels::Grid g;
    const double margin = 14, longest = 50 + 2 * margin;
    g.voxel = longest / 128;
    for (int a = 0; a < 3; ++a) {
      g.origin[a] = -25 - margin;
      g.n[a] = std::max(1, static_cast<int>(std::ceil((50 + 2 * margin) / g.voxel)));
    }
    const auto lap = [](std::chrono::steady_clock::time_point since) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count(); };
    auto t = std::chrono::steady_clock::now();
    const std::vector<std::uint8_t> solid = voxels::voxelise(g, pos, mesh.indices, {});
    const double voxeliseMs = lap(t);
    t = std::chrono::steady_clock::now();
    double sink = 0;
    for (int k = 0; k < 10; ++k) {
      const std::vector<std::uint8_t> freeVox = voxels::freeAlong(g, solid, {0.3 + 0.05 * k, 0.5, 0.8});
      sink += static_cast<double>(freeVox[1000 + k]);
    }
    const double sweepMs = lap(t) / 10;
    const std::size_t total = g.count(), words = (total + 63) / 64;
    std::vector<std::uint64_t> bits(words, 0x0123456789ABCDEFull), bits2(words, 0xFEDCBA9876543210ull);
    t = std::chrono::steady_clock::now();
    std::uint64_t n = 0;
    for (int k = 0; k < 1000; ++k)
      for (std::size_t w = 0; w < words; ++w) n += static_cast<std::uint64_t>(std::popcount(bits[w] & bits2[w]));
    const double popMs = lap(t) / 1000;
    qInfo("grid %d x %d x %d = %zu voxels: voxelise %.1f ms; one direction's sweep %.1f ms (x102 = %.0f ms); one pair's popcount %.3f ms (x5,400 pairs = %.0f ms) [%g %llu]", g.n[0], g.n[1], g.n[2], total, voxeliseMs, sweepMs, 102 * sweepMs, popMs, 5400 * popMs, sink, static_cast<unsigned long long>(n));
  }

  void theReadBackOfAnExportedPlanOperationByOperation() {
    // Step 070 for the read-back stage (curved seams): each solid built from an exported mesh and each intersection the stage makes, with the size of what goes in and what the kernel takes to do it.
    // The same operations in the same order as MasterConstruction's read-back; nothing here changes a verdict.
    for (const int n : {24, 60}) {
      const MeshPayload part = wavyPlate(20, n, 4, 6, 3);
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(part, "readback"));
      QVERIFY2(o.success(), describe(o).c_str());
      const auto lap = [](std::chrono::steady_clock::time_point since) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count(); };
      double total = 0;
      const auto report = [&](const char* what, std::size_t triangles, double ms, double result) {
        total += ms;
        qInfo("   %-40s %8zu triangles %8.1f ms  -> %.6g", what, triangles, ms, result);
      };
      qInfo("wavy plate, %zu triangles, read-back operation by operation:", part.triangleCount());
      auto t = std::chrono::steady_clock::now();
      const SolidPtr product = engine_->solidFromMesh(part, 5e-7, "Product read back");
      report("solid from the product", part.triangleCount(), lap(t), product->volume());
      SolidPtr halves[2];
      for (std::size_t i = 0; i < 2; ++i) {
        t = std::chrono::steady_clock::now();
        halves[i] = engine_->solidFromMesh(o.plan->halves[i].mesh, 5e-7, "half");
        report("solid from a working half", o.plan->halves[i].mesh.triangleCount(), lap(t), halves[i]->volume());
        t = std::chrono::steady_clock::now();
        const SolidPtr both = engine_->intersect(halves[i], product);
        report("half  x product", o.plan->halves[i].mesh.triangleCount() + part.triangleCount(), lap(t), both->isEmpty() ? 0.0 : both->volume());
        t = std::chrono::steady_clock::now();
        const SolidPtr master = engine_->solidFromMesh(o.plan->masters[i].mesh, 5e-7, "master");
        report("solid from a master", o.plan->masters[i].mesh.triangleCount(), lap(t), master->volume());
        t = std::chrono::steady_clock::now();
        // the cast half is judged where it is poured: in the master's own (print) frame
        MeshPayload inPrint = o.plan->halves[i].mesh;
        const std::array<double, 16>& m = o.plan->masters[i].printFromModel;  // column-major
        for (std::size_t v = 0; v < inPrint.vertexCount(); ++v) {
          const double x = inPrint.positions[3 * v], y = inPrint.positions[3 * v + 1], z = inPrint.positions[3 * v + 2];
          inPrint.positions[3 * v] = m[0] * x + m[4] * y + m[8] * z + m[12];
          inPrint.positions[3 * v + 1] = m[1] * x + m[5] * y + m[9] * z + m[13];
          inPrint.positions[3 * v + 2] = m[2] * x + m[6] * y + m[10] * z + m[14];
        }
        const SolidPtr cast = engine_->solidFromMesh(inPrint, 5e-7, "cast half");
        report("solid from the cast half (as the stage does)", o.plan->halves[i].mesh.triangleCount(), lap(t), cast->volume());
        t = std::chrono::steady_clock::now();
        const SolidPtr mc = engine_->intersect(master, cast);
        report("master x cast half", o.plan->masters[i].mesh.triangleCount() + o.plan->halves[i].mesh.triangleCount(), lap(t), mc->isEmpty() ? 0.0 : mc->volume());
      }
      t = std::chrono::steady_clock::now();
      const SolidPtr hh = engine_->intersect(halves[0], halves[1]);
      report("half A x half B", o.plan->halves[0].mesh.triangleCount() + o.plan->halves[1].mesh.triangleCount(), lap(t), hh->isEmpty() ? 0.0 : hh->volume());
      qInfo("   total of the operations %.0f ms", total);
    }
  }

  void theReadBackOnThreadsGivesTheSamePlanAsOnOneThread() {
    // The read-back's five overlaps on up to three threads or on one: the same verdict, the same pieces to the last coordinate, and the time of each. Curved seams only (that is where the read-back is made).
    for (const int n : {24, 60}) {
      const MeshPayload part = wavyPlate(20, n, 4, 6, 3);
      const auto plan = [&](int maxThreads, double& ms) {
        MasterMoldEngineHooks hooks;
        hooks.maxThreads = maxThreads;
        const auto t0 = std::chrono::steady_clock::now();
        MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(part, "readback threads"), {}, hooks);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return o;
      };
      double oneMs = 0, manyMs = 0;
      const MasterMoldOutcome one = plan(1, oneMs), many = plan(0, manyMs);
      QVERIFY2(one.success() && many.success(), (describe(one) + " | " + describe(many)).c_str());
      for (std::size_t i = 0; i < 2; ++i) {
        QVERIFY(one.plan->halves[i].mesh.positions == many.plan->halves[i].mesh.positions);
        QVERIFY(one.plan->halves[i].mesh.indices == many.plan->halves[i].mesh.indices);
        QVERIFY(one.plan->masters[i].mesh.positions == many.plan->masters[i].mesh.positions);
        QCOMPARE(one.plan->masters[i].fillVolumeMm3, many.plan->masters[i].fillVolumeMm3);
      }
      QCOMPARE(one.plan->warnings.size(), many.plan->warnings.size());
      qInfo("wavy plate, %zu triangles: whole plan on one thread %.0f ms, default threads %.0f ms, the same pieces", part.triangleCount(), oneMs, manyMs);
    }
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
