// Step 060: the faces of the product that lie ON the seam (the end face of a tapered body, the flat bottom or rim of a cup) are extended through the seam so that the kernel meets them
// transversally and no zero-thickness membrane is left over the footprint. They used to be extended one triangle at a time (a solid, an import and a place in the union for each: fifty for
// the end face of a tapered body); faces that share an edge are now one patch and a patch is one solid. Held to: the patch solid is the union of the separate prisms (their union has the
// same volume, to the kernel's rounding) for a disc, a ring, two patches, a pinched patch (which falls back to separate prisms) and a graph over a grid; and the plans of flat-ended, tapered,
// ringed and turned products are as valid as before, with the imports of the construction counted.

#include <QtTest>

#include <cmath>

#include "CountingMeshEngine.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"
#include "master/PlannerCommon.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

using Faces = std::vector<std::array<V3, 3>>;

/// A fan of `n` triangles over a disc of radius r (counter-clockwise from above), at height z.
Faces disc(int n, double r, double z, double cx = 0, double cy = 0) {
  Faces f;
  for (int i = 0; i < n; ++i) {
    const double a = 2 * craft::fixtures::kPi * i / n, b = 2 * craft::fixtures::kPi * (i + 1) / n;
    f.push_back({V3{cx, cy, z}, V3{cx + r * std::cos(a), cy + r * std::sin(a), z}, V3{cx + r * std::cos(b), cy + r * std::sin(b), z}});
  }
  return f;
}

/// A ring between radii r0 and r1 (counter-clockwise from above), at height z.
Faces ring(int n, double r0, double r1, double z) {
  Faces f;
  for (int i = 0; i < n; ++i) {
    const double a = 2 * craft::fixtures::kPi * i / n, b = 2 * craft::fixtures::kPi * (i + 1) / n;
    const V3 a0{r0 * std::cos(a), r0 * std::sin(a), z}, a1{r1 * std::cos(a), r1 * std::sin(a), z}, b0{r0 * std::cos(b), r0 * std::sin(b), z}, b1{r1 * std::cos(b), r1 * std::sin(b), z};
    f.push_back({a0, a1, b1});
    f.push_back({a0, b1, b0});
  }
  return f;
}

}  // namespace

class TstMasterSeamExtension : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  double unionVolume(const std::vector<MeshPayload>& meshes) {
    std::vector<SolidPtr> solids;
    for (const MeshPayload& m : meshes) solids.push_back(engine_->solidFromMesh(m, 5e-7, "prism"));
    return engine_->unionOf(solids)->volume();
  }

  std::vector<MeshPayload> separate(const Faces& faces, const V3& shift) {
    std::vector<MeshPayload> out;
    for (const auto& f : faces) out.push_back(prismMesh(f[0], f[1], f[2], shift));
    return out;
  }

  void sameSolid(const char* name, const Faces& faces, const V3& shift, std::size_t expectedPatches) {
    const std::vector<MeshPayload> patches = patchPrismMeshes(faces, shift), each = separate(faces, shift);
    const double a = unionVolume(patches), b = unionVolume(each);
    qInfo("%-22s %3zu faces: %zu solid(s) instead of %zu; union volume %.6f against %.6f mm^3 (%.2e apart)", name, faces.size(), patches.size(), each.size(), a, b, std::fabs(a - b) / b);
    QCOMPARE(patches.size(), expectedPatches);
    QVERIFY(std::fabs(a - b) <= 1e-9 * b + 1e-9);
  }

 private slots:
  void aPatchOfFacesIsTheUnionOfTheirPrisms() {
    sameSolid("disc (a tapered end)", disc(48, 9, 30), {0, 0, -4}, 1);
    sameSolid("ring (a washer's end)", ring(48, 8, 15, 6), {0, 0, -4}, 1);
    Faces two = disc(24, 5, 0, -10, 0);
    const Faces second = disc(24, 5, 0, 10, 0);
    two.insert(two.end(), second.begin(), second.end());
    sameSolid("two discs", two, {0, 0, 3}, 2);
    // two triangles that touch only at a corner: the boundary has a vertex with two loops, so no single solid: separate prisms
    const Faces pinched{{V3{0, 0, 0}, V3{1, 0, 0}, V3{0, 1, 0}}, {V3{0, 0, 0}, V3{-1, 0, 0}, V3{0, -1, 0}}};
    sameSolid("pinched at a corner", pinched, {0, 0, -2}, 2);
    // a graph over a grid of 6 x 6 squares (a curved seam's faces): z = 0.3 sin x cos y
    Faces graph;
    const auto h = [](double x, double y) { return 0.3 * std::sin(x) * std::cos(y); };
    for (int j = 0; j < 6; ++j)
      for (int i = 0; i < 6; ++i) {
        const V3 p00{i * 1.0, j * 1.0, h(i, j)}, p10{i + 1.0, j * 1.0, h(i + 1, j)}, p11{i + 1.0, j + 1.0, h(i + 1, j + 1)}, p01{i * 1.0, j + 1.0, h(i, j + 1)};
        graph.push_back({p00, p10, p11});
        graph.push_back({p00, p11, p01});
      }
    sameSolid("graph over a grid", graph, {0, 0, -3}, 1);
  }

  void theFacesOnTheSeamOfFlatEndedTaperedRingedAndTurnedProductsAreExtendedAndThePlansAreAsValid() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    MeshPayload washer = engine_->meshFromSolid(engine_->subtract(engine_->cylinder(15, 6, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(8, 8, 48, {0, 0, 1}, {0, 0, -1})), {}, "washer");
    MeshPayload turnedFrustum = frustum(18, 9, 30, 48);
    rotate(turnedFrustum, 1, 2, 3, 47);
    MeshPayload turnedWasher = washer;
    rotate(turnedWasher, -2, 1, 0.5, 118);
    for (std::size_t i = 0; i < turnedWasher.vertexCount(); ++i) turnedWasher.positions[3 * i] += 300;
    const std::vector<Case> cases{{"tapered (frustum)", frustum(18, 9, 30, 48)}, {"flat-ended (cylinder)", cylinder(15, 40, 48)}, {"ring (washer)", washer}, {"box", box(30, 20, 40)}, {"tapered, turned", turnedFrustum}, {"ring, turned and moved", turnedWasher}};
    for (const Case& c : cases) {
      CountingMeshEngine counting(createManifoldMeshEngine());
      const MasterMoldOutcome o = planTwoPartMasters(counting, seedFor(c.mesh, c.name));
      QVERIFY2(o.success(), (std::string(c.name) + ": " + describe(o)).c_str());
      for (const VirtualWorkingHalf& h : o.plan->halves) {
        QCOMPARE(h.facts.componentCount, 1);  // no sealed membrane, no second body
        QVERIFY(h.facts.watertight && h.facts.manifold);
      }
      QVERIFY2(independentCheck(*engine_, c.mesh, o).empty(), c.name);
      std::uint64_t imports = 0;
      for (const auto& [stage, row] : counting.table()->snapshot()) imports += row[static_cast<std::size_t>(EngineOp::SolidFromMesh)].calls;
      qInfo("%-24s planned, %zu masters, %llu imports in all", c.name, o.plan->masters.size(), static_cast<unsigned long long>(imports));
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterSeamExtension)
#include "tst_master_seam_extension.moc"
