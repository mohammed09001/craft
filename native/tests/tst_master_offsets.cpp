// The feasible seam interval along a release axis (step 037), checked on analytic solids and on full geometry.
//
// The planner's claim, for a release axis u: a flat seam at height c along u releases both halves of the mold exactly when lowerMm <= c <= upperMm, where lowerMm is the highest projection of any
// face of the product looking down u and upperMm the lowest projection of any face looking up u (the faces that would be undercuts for the mold half pulled the other way). Here:
//   1. the interval the planner reports is the one worked out by hand for each solid (analytic);
//   2. cutting the mold block around the product at offsets inside the interval gives two halves that the production sweep verifies, and at offsets clear of it a half that is blocked
//      (full geometry: the real kernel, the real sweep, nothing taken from the interval).
// What happens exactly at an end of the interval (faces that touch along the cut) is measured and reported, not asserted.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "master/MasterAxisSearch.h"
#include "master/MasterSweep.h"

using namespace craft;
using namespace craft::planner;

namespace {

constexpr double kTolerance = 5e-7, kReach = 1e-3;

struct Solid {
  std::string name;
  SolidPtr solid;
  double lower, upper;  // worked out by hand along +z
};

}  // namespace

class TstMasterOffsets : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;

  SolidPtr box(double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); }

  std::vector<Solid> solids() {
    std::vector<Solid> list;
    list.push_back({"block 30 x 20 x 40", box(0, 0, 0, 30, 20, 40), 0, 40});
    // A stem with a wider cap on it: the cap's underside looks down at 20, its top looks up at 28; the stem's top is inside the cap. Interval [20, 28].
    list.push_back({"stem and cap", engine_->unionOf({box(10, 10, 0, 20, 20, 20), box(0, 0, 20, 30, 30, 28)}), 20, 28});
    // Two tiers, the upper one smaller: nothing looks down but the base (0); the first thing looking up is the lower tier's top ring at 10. Interval [0, 10], off-centre in an extent of 20.
    list.push_back({"two tiers", engine_->unionOf({box(0, 0, 0, 20, 20, 10), box(5, 5, 10, 15, 15, 20)}), 0, 10});
    // An L: a base with a post at one end. Looking up: the base's top at 10 and the post's top at 40; looking down: the base's underside at 0. Interval [0, 10].
    list.push_back({"L bracket", engine_->unionOf({box(0, 0, 0, 40, 20, 10), box(0, 0, 10, 10, 20, 40)}), 0, 10});
    // A hook: a post with an arm out to one side near the top, whose underside looks down at 30 and whose top looks up at 38. Interval [30, 38].
    list.push_back({"post with an arm", engine_->unionOf({box(0, 0, 0, 10, 10, 38), box(0, 0, 30, 30, 10, 38)}), 30, 38});
    return list;
  }

  planner::SweepOutcome sweep(const SolidPtr& moving, int dz, const std::vector<SolidPtr>& obstacles) {
    const MeshPayload movingMesh = engine_->meshFromSolid(moving, {}, "moving");
    std::vector<MeshPayload> meshes;
    for (const SolidPtr& o : obstacles) meshes.push_back(engine_->meshFromSolid(o, {}, "obstacle"));
    std::vector<const MeshPayload*> pointers;
    for (const MeshPayload& m : meshes) pointers.push_back(&m);
    return planner::verifySweep(*engine_, moving, movingMesh, dz, pointers, profile_, kTolerance, kReach, {}, 0);
  }

  /// The two halves of the mold when the seam is at height c: the block around the product, hollowed by it, cut at c. The upper half is pulled up and the lower half down.
  /// Returns the worse of the two verdicts (Verified < Unverified < Blocked) and the overlap seen.
  std::pair<MasterVerification, double> release(const SolidPtr& product, const Bounds3& block, double c) {
    const SolidPtr cavity = engine_->subtract(engine_->box(block), product);
    const SolidPtr lower = engine_->intersect(cavity, engine_->box({{block.min.x, block.min.y, block.min.z}, {block.max.x, block.max.y, c}}));
    const SolidPtr upper = engine_->intersect(cavity, engine_->box({{block.min.x, block.min.y, c}, {block.max.x, block.max.y, block.max.z}}));
    const planner::SweepOutcome up = sweep(upper, 1, {product, lower}), down = sweep(lower, -1, {product, upper});
    const auto weight = [](MasterVerification v) { return v == MasterVerification::Blocked ? 2 : v == MasterVerification::Unverified ? 1 : 0; };
    const planner::SweepOutcome& worse = weight(up.verification) >= weight(down.verification) ? up : down;
    return {worse.verification, worse.overlapMm3};
  }

 private slots:
  void theIntervalTheAxisSearchReportsIsTheOneWorkedOutByHand() {
    for (const Solid& s : solids()) {
      const MeshPayload mesh = engine_->meshFromSolid(s.solid, {}, s.name);
      const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
      const TriSet tris = buildTriSet(positions, mesh.indices);
      const V3 u{0, 0, 1};
      const PlanarAxisEvaluation e = evaluateFromScan(scanAxis(tris, u, 1e-5, inputResolution(tris)), u, inputResolution(tris));
      QVERIFY2(e.feasible, s.name.c_str());
      QVERIFY2(std::fabs(e.lowerMm - s.lower) < 1e-6 && std::fabs(e.upperMm - s.upper) < 1e-6, qPrintable(QString("%1: [%2, %3] against [%4, %5]").arg(s.name.c_str()).arg(e.lowerMm).arg(e.upperMm).arg(s.lower).arg(s.upper)));
    }
  }

  void aSeamInsideTheIntervalReleasesBothHalvesAndOneClearOfItDoesNot() {
    std::size_t inside = 0, outside = 0;
    for (const Solid& s : solids()) {
      const Bounds3 pb = engine_->meshFromSolid(s.solid, {}, s.name).positions.empty() ? Bounds3{} : s.solid->bounds();
      const Bounds3 block{{pb.min.x - 10, pb.min.y - 10, pb.min.z - 10}, {pb.max.x + 10, pb.max.y + 10, pb.max.z + 10}};
      const double width = s.upper - s.lower;
      std::vector<double> in = {s.lower + 0.25 * width, 0.5 * (s.lower + s.upper), s.upper - 0.25 * width};
      // Clear of the interval by 1.5 mm (and inside the block): where an end of the interval is the end of the product itself there is nothing beyond it to test.
      std::vector<double> out;
      if (s.lower - 1.5 > pb.min.z + 0.01) out.push_back(s.lower - 1.5);
      if (s.upper + 1.5 < pb.max.z - 0.01) out.push_back(s.upper + 1.5);
      for (const double c : in) {
        const auto [verdict, overlap] = release(s.solid, block, c);
        QVERIFY2(verdict == MasterVerification::Verified, qPrintable(QString("%1: seam at %2 inside [%3, %4]: %5 (overlap %6)").arg(s.name.c_str()).arg(c).arg(s.lower).arg(s.upper).arg(masterVerificationName(verdict)).arg(overlap)));
        ++inside;
      }
      for (const double c : out) {
        const auto [verdict, overlap] = release(s.solid, block, c);
        QVERIFY2(verdict == MasterVerification::Blocked, qPrintable(QString("%1: seam at %2 clear of [%3, %4]: %5 (overlap %6)").arg(s.name.c_str()).arg(c).arg(s.lower).arg(s.upper).arg(masterVerificationName(verdict)).arg(overlap)));
        ++outside;
      }
      // The ends: reported, not asserted.
      for (const double c : {s.lower, s.upper}) {
        const auto [verdict, overlap] = release(s.solid, block, c);
        qInfo("%-18s seam exactly at %5.1f (an end of [%g, %g]): %s, overlap %.3g mm^3", s.name.c_str(), c, s.lower, s.upper, masterVerificationName(verdict), overlap);
      }
    }
    qInfo("%zu seams inside an interval released, %zu seams clear of one blocked", inside, outside);
  }
};

QTEST_APPLESS_MAIN(TstMasterOffsets)
#include "tst_master_offsets.moc"
