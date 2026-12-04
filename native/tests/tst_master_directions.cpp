// Direction prioritisation (step 036): whether a flat seam is found must not depend on how the shape happens to be turned, or which way up it is. For shapes whose flat-seam axes are known
// (a box, a cylinder, a frustum, a mushroom, a ring, a sphere, a bolt-like prism), every turn of the shape (seeded random ones, the half turns about each axis, and one far from the origin) goes
// through the planner's own axis search (candidate axes, one scan of every triangle, the four best refined) and must give the same verdict, and a feasible seam of the same relative width.

#include <QtTest>

#include <cmath>
#include <cstdint>

#include "MasterFixtureMeshes.h"
#include "master/MasterAxisSearch.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

struct Verdict {
  bool feasible = false;
  double relativeWidth = 0;  // the best feasible interval over the shape's extent along that axis (the planner's own ranking figure)
  std::size_t feasibleAxes = 0;
  std::size_t judged = 0;
};

/// The planner's search at the level of the axes: every candidate axis scanned, ranked, the four best refined, the feasible ones counted.
Verdict search(const MeshPayload& mesh) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  const TriSet tris = buildTriSet(positions, mesh.indices);
  const double planeTol = inputResolution(tris);
  const std::vector<V3> axes = candidateAxes(tris, positions);
  std::vector<AxisCandidate> candidates(axes.size());
  for (std::size_t i = 0; i < axes.size(); ++i) candidates[i] = {axes[i], evaluateFromScan(scanAxis(tris, axes[i], 1e-5, planeTol), axes[i], planeTol), static_cast<int>(i)};
  const auto rank = [](const AxisCandidate& a, const AxisCandidate& b) {
    const double ea = std::max(1e-12, a.e.maxProjectionMm - a.e.minProjectionMm), eb = std::max(1e-12, b.e.maxProjectionMm - b.e.minProjectionMm);
    const double na = std::round(a.e.widthMm / ea * 1e6) / 1e6, nb = std::round(b.e.widthMm / eb * 1e6) / 1e6;
    if (na != nb) return na > nb;
    return a.order < b.order;
  };
  std::stable_sort(candidates.begin(), candidates.end(), rank);
  for (std::size_t i = 0; i < std::min<std::size_t>(4, candidates.size()); ++i) candidates[i] = refineAxis(tris, candidates[i], 1e-5, planeTol);
  std::stable_sort(candidates.begin(), candidates.end(), rank);
  Verdict v;
  v.judged = candidates.size();
  for (const AxisCandidate& c : candidates)
    if (c.e.feasible) {
      if (!v.feasible) v.relativeWidth = c.e.widthMm / std::max(1e-12, c.e.maxProjectionMm - c.e.minProjectionMm);
      v.feasible = true;
      ++v.feasibleAxes;
    }
  return v;
}

struct Shape {
  std::string name;
  MeshPayload mesh;
};

std::vector<Shape> shapes() {
  std::vector<Shape> list;
  list.push_back({"box", box(30, 20, 40)});
  list.push_back({"cylinder", cylinder(15, 40, 48)});
  list.push_back({"frustum", frustum(18, 9, 30, 48)});
  list.push_back({"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)});
  list.push_back({"ring", torus(25, 8, 48, 24)});
  list.push_back({"sphere", sphere(25, 24, 48)});
  list.push_back({"prism", threadedPrism(6, 12, 30)});
  return list;
}

struct Turn {
  std::string name;
  double ax, ay, az, degrees, tx, ty, tz;
};

/// Seeded turns (a small linear congruential generator, so that every run turns the shapes the same way), the half turns about each axis, and a turn far from the origin.
std::vector<Turn> turns() {
  std::vector<Turn> list = {{"half turn about x", 1, 0, 0, 180, 0, 0, 0}, {"half turn about y", 0, 1, 0, 180, 0, 0, 0}, {"half turn about z", 0, 0, 1, 180, 0, 0, 0}, {"far from the origin", 0, 0, 1, 0, 800, -500, 300}};
  std::uint64_t state = 0x9E3779B97F4A7C15ull;
  const auto next = [&] {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<double>(state >> 11) / static_cast<double>(1ull << 53);
  };
  for (int i = 0; i < 20; ++i) {
    const double ax = next() * 2 - 1, ay = next() * 2 - 1, az = next() * 2 - 1;
    if (ax * ax + ay * ay + az * az < 1e-3) continue;
    list.push_back({"random turn " + std::to_string(i), ax, ay, az, 5 + 170 * next(), 0, 0, 0});
  }
  return list;
}

}  // namespace

class TstMasterDirections : public QObject {
  Q_OBJECT

 private slots:
  void aFlatSeamIsFoundWhicheverWayTheShapeIsTurned() {
    std::size_t runs = 0, changed = 0;
    double widest = 0;
    for (const Shape& shape : shapes()) {
      const Verdict base = search(shape.mesh);
      std::string widths;
      double worst = 0;
      for (const Turn& t : turns()) {
        MeshPayload moved = shape.mesh;
        if (t.degrees != 0) rotate(moved, t.ax, t.ay, t.az, t.degrees);
        for (std::size_t i = 0; i < moved.vertexCount(); ++i) {
          moved.positions[3 * i] += t.tx;
          moved.positions[3 * i + 1] += t.ty;
          moved.positions[3 * i + 2] += t.tz;
        }
        const Verdict v = search(moved);
        ++runs;
        if (v.feasible != base.feasible) {
          ++changed;
          qWarning("%s, %s: feasible %d against %d as made", shape.name.c_str(), t.name.c_str(), v.feasible, base.feasible);
        }
        if (base.feasible && v.feasible) worst = std::max(worst, std::fabs(v.relativeWidth - base.relativeWidth));
        widest = std::max(widest, worst);
      }
      qInfo("%-9s as made: %s (width %.4f of its extent, %zu feasible axes of %zu); worst change of width over %zu turns: %.4f", shape.name.c_str(), base.feasible ? "feasible" : "no flat seam", base.relativeWidth, base.feasibleAxes, base.judged, turns().size(), worst);
    }
    QVERIFY2(changed == 0, qPrintable(QString("%1 of %2 turns changed whether a flat seam is found").arg(changed).arg(runs)));
    QVERIFY2(widest < 1e-3, qPrintable(QString("a turn changed a seam's relative width by %1").arg(widest)));
  }

  void theNormalOfAFlatFaceIsExactEvenWhereACurvedSurfaceLeavesItTangentially() {
    // A lens with a flat underside: the dome springs from the rim at a fraction of a degree to the flat face, so the triangles of the dome next to the rim fall in the same 2-degree cell as the face.
    // The direction of that cell used to be the mean of everything in it, a fraction of a degree off the face's own normal, and a seam along an axis off by more than 1e-5 is not a zero-draft seam.
    // The first direction the shape suggests must be the normal of the flat face to better than 1e-6 radian, as made and turned.
    const MeshPayload lens = lathe({{0, 0}, {40, 0}, {39.95, 0.03}, {39.7, 0.12}, {39, 0.4}, {37, 1.2}, {33, 2.6}, {26, 4.2}, {16, 5.4}, {0, 6}}, 96);
    for (const double degrees : {0.0, 8.0, 37.0, 113.0}) {
      MeshPayload turned = lens;
      V3 flat{0, 0, 1};
      if (degrees != 0) {
        rotate(turned, 0.3, 1, 0.2, degrees);
        MeshPayload carrier;
        carrier.positions = {0, 0, 1};
        rotate(carrier, 0.3, 1, 0.2, degrees);
        flat = {carrier.positions[0], carrier.positions[1], carrier.positions[2]};
      }
      const std::vector<float> positions(turned.positions.begin(), turned.positions.end());
      const TriSet tris = buildTriSet(positions, turned.indices);
      const std::vector<V3> structural = structuralAxes(tris, positions, 0.0);
      QVERIFY(!structural.empty());
      const double angle = std::acos(std::min(1.0, std::fabs(dot(structural.front(), flat))));
      QVERIFY2(angle < 1e-6, qPrintable(QString("turn %1 degrees: the flat face's direction is off by %2 rad").arg(degrees).arg(angle)));
    }
  }

  void bothSensesOfAnAxisGiveTheSameSeamMirrored() {
    // Tooling orientation: the planner scans half the directions of the sphere because pulling half A along u and half B along -u is the same seam as the opposite way round. Held here:
    // for every candidate axis of every shape, the scan along -u is the scan along u mirrored (the lower face limit becomes minus the upper one), so the verdict and the width are the same.
    std::size_t compared = 0;
    for (const Shape& shape : shapes()) {
      const std::vector<float> positions(shape.mesh.positions.begin(), shape.mesh.positions.end());
      const TriSet tris = buildTriSet(positions, shape.mesh.indices);
      const double planeTol = inputResolution(tris);
      for (const V3& u : candidateAxes(tris, positions)) {
        const V3 w{-u[0], -u[1], -u[2]};
        const AxisScan a = scanAxis(tris, u, 1e-5, planeTol), b = scanAxis(tris, w, 1e-5, planeTol);
        const PlanarAxisEvaluation ea = evaluateFromScan(a, u, planeTol), eb = evaluateFromScan(b, w, planeTol);
        QCOMPARE(ea.feasible, eb.feasible);
        QVERIFY(std::fabs(ea.widthMm - eb.widthMm) <= 1e-9 * std::max(1.0, std::fabs(ea.widthMm)));
        QCOMPARE(a.minProj, -b.maxProj);
        QCOMPARE(a.maxProj, -b.minProj);
        ++compared;
      }
    }
    qInfo("%zu axes compared with their opposites", compared);
  }
};

QTEST_APPLESS_MAIN(TstMasterDirections)
#include "tst_master_directions.moc"
