// Step 034: a coarse proxy for the axis search, measured against the original. The proxy is the scan of a subset of the triangles (the largest by area). A scan reads the highest projection of
// any face that opposes one half's pull (`lower`) and the lowest of any that opposes the other's (`upper`); a subset can only miss faces, so its `lower` is never higher and its `upper` never
// lower than the whole's, and its interval contains the whole's. An axis the subset already shows infeasible is therefore infeasible, certified by the faces it did read; an axis it shows
// feasible may still be refused by a face it did not read. So the proxy cannot reject a feasible axis, and what it costs is the axes it fails to reject. Here that is measured, and the
// containment is checked for every axis of every shape.

#include <QtTest>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterAxisSearch.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

TriSet largestByArea(const TriSet& t, double fraction) {
  const std::size_t n = t.count();
  std::vector<std::pair<double, std::size_t>> area(n);
  for (std::size_t i = 0; i < n; ++i) {
    const double* v = &t.v[9 * i];
    const double a[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, b[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
    const double c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    area[i] = {std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), i};
  }
  const std::size_t keep = std::min(n, std::max<std::size_t>(12, static_cast<std::size_t>(fraction * static_cast<double>(n))));
  std::partial_sort(area.begin(), area.begin() + static_cast<std::ptrdiff_t>(keep), area.end(), [](const auto& x, const auto& y) { return x.first > y.first || (x.first == y.first && x.second < y.second); });
  std::vector<std::size_t> pick(keep);
  for (std::size_t i = 0; i < keep; ++i) pick[i] = area[i].second;
  std::sort(pick.begin(), pick.end());
  TriSet out;
  for (const std::size_t i : pick) {
    out.v.insert(out.v.end(), t.v.begin() + static_cast<std::ptrdiff_t>(9 * i), t.v.begin() + static_cast<std::ptrdiff_t>(9 * i + 9));
    out.n.insert(out.n.end(), t.n.begin() + static_cast<std::ptrdiff_t>(3 * i), t.n.begin() + static_cast<std::ptrdiff_t>(3 * i + 3));
  }
  return out;
}

std::vector<AxisScan> scanAll(const TriSet& t, const std::vector<V3>& axes, double planeTol, double* seconds) {
  std::vector<AxisScan> scans(axes.size());
  const auto t0 = std::chrono::steady_clock::now();
  for (std::size_t first = 0; first < axes.size(); first += 8) scanAxisBlock(t, &axes[first], std::min<std::size_t>(8, axes.size() - first), 1e-5, planeTol, &scans[first]);
  *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return scans;
}

}  // namespace

class TstMasterProxy : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void aSubsetOfTheTrianglesNeverRejectsAnAxisTheWholeAccepts() {
    struct Shape {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Shape> shapes{{"box", box(30, 20, 40)},
                                    {"sphere", sphere(25, 24, 48)},
                                    {"cylinder", cylinder(15, 40, 48)},
                                    {"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)},
                                    {"frustum", frustum(18, 9, 30, 48)},
                                    {"wavy plate", wavyPlate(20, 24, 4, 6, 3)},
                                    {"torus", torus(20, 5, 48, 24)},
                                    {"sphere, 35k triangles", subdivided(sphere(25, 24, 48), 2)},
                                    {"wavy plate, 90k triangles", wavyPlate(30, 150, 4, 6, 3)}};
    std::size_t violations = 0;
    for (const Shape& s : shapes) {
      const std::vector<float> positions(s.mesh.positions.begin(), s.mesh.positions.end());
      const TriSet whole = buildTriSet(positions, s.mesh.indices);
      const double planeTol = inputResolution(whole);
      const std::vector<V3> axes = candidateAxes(whole, positions);
      double fullSeconds = 0;
      const std::vector<AxisScan> full = scanAll(whole, axes, planeTol, &fullSeconds);
      // the extent of the whole along each axis (the proxy must clamp to the part's extent, not the subset's)
      std::vector<double> lo(axes.size(), kInf), hi(axes.size(), -kInf);
      for (std::size_t v = 0; v < positions.size() / 3; ++v)
        for (std::size_t a = 0; a < axes.size(); ++a) {
          const double p = axes[a][0] * positions[3 * v] + axes[a][1] * positions[3 * v + 1] + axes[a][2] * positions[3 * v + 2];
          lo[a] = std::min(lo[a], p);
          hi[a] = std::max(hi[a], p);
        }
      std::size_t trulyFeasible = 0;
      for (const AxisScan& f : full) trulyFeasible += evaluateFromScan(f, axes[&f - &full[0]], planeTol).feasible ? 1 : 0;
      for (const double fraction : {0.01, 0.05, 0.20}) {
        const TriSet subset = largestByArea(whole, fraction);
        double subsetSeconds = 0;
        const std::vector<AxisScan> proxy = scanAll(subset, axes, planeTol, &subsetSeconds);
        std::size_t rejected = 0, falseFeasible = 0;
        for (std::size_t a = 0; a < axes.size(); ++a) {
          const PlanarAxisEvaluation e = evaluateFromScan(full[a], axes[a], planeTol);
          const double lowerP = std::max(proxy[a].lower, lo[a]), upperP = std::min(proxy[a].upper, hi[a]);
          const bool proxyFeasible = upperP - lowerP >= -planeTol;
          // containment: what the subset read can only be a part of what the whole read
          if (!(proxy[a].lower <= full[a].lower + 1e-12 && proxy[a].upper >= full[a].upper - 1e-12)) ++violations;
          if (e.feasible && !proxyFeasible) ++violations;
          if (!proxyFeasible) ++rejected;
          if (proxyFeasible && !e.feasible) ++falseFeasible;
        }
        const double rejectedShare = static_cast<double>(rejected) / static_cast<double>(axes.size());
        const double saved = rejectedShare * fullSeconds - subsetSeconds;
        qInfo("%-26s %6zu triangles, %3zu axes (%2zu feasible): subset %4.1f %% of the triangles rejects %3zu axes for certain (%3.0f %%), %2zu stay feasible that are not; scan %6.1f ms against %6.1f ms for the whole; net saving %+6.1f ms",
              s.name, whole.count(), axes.size(), trulyFeasible, 100.0 * static_cast<double>(subset.count()) / static_cast<double>(whole.count()), rejected, 100 * rejectedShare, falseFeasible, 1e3 * subsetSeconds,
              1e3 * fullSeconds, 1e3 * saved);
      }
    }
    QCOMPARE(violations, std::size_t(0));
  }
};

QTEST_GUILESS_MAIN(TstMasterProxy)
#include "tst_master_proxy.moc"
