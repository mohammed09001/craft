// Step 074: a lock that a FEATURE induces (a key with a head, a barbed inlet post, a flange locked under a skirt of the mating wall) must be found by the release checks the planner runs on the final
// solids. The six checks are rebuilt here from the plan's own output with the production sweep (`planner::verifySweep`) in the planner's arguments (steps 011, 070): a plan of a plain body is checked
// whole and found clear; then each feature is altered on the final solids in the two bodies it joins (the socket is cut as the key is, so that the halves still fit at rest) and the check that
// carries it must say Blocked, while a control feature without the lock must be Verified. A release check that skipped a feature, a key, the sprue or the mating wall would pass a lock here.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSweep.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {
constexpr double kTolerance = 5e-7, kReach = 1e-3;

std::array<double, 12> rotationOf(const Point3& from, const Point3& to) {
  // a rotation taking the unit vector `from` to `to`, column-major 3x4 (Rodrigues)
  const double c = from.x * to.x + from.y * to.y + from.z * to.z;
  double vx = from.y * to.z - from.z * to.y, vy = from.z * to.x - from.x * to.z, vz = from.x * to.y - from.y * to.x;
  double R[3][3];
  if (c > 1 - 1e-12) {
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) R[i][j] = i == j ? 1 : 0;
  } else if (c < -1 + 1e-12) {
    const double d[3][3] = {{1, 0, 0}, {0, -1, 0}, {0, 0, -1}};  // a half turn about x
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) R[i][j] = d[i][j];
  } else {
    const double k = 1 / (1 + c);
    const double K[3][3] = {{0, -vz, vy}, {vz, 0, -vx}, {-vy, vx, 0}};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        double kk = 0;
        for (int m = 0; m < 3; ++m) kk += K[i][m] * K[m][j];
        R[i][j] = (i == j ? 1 : 0) + K[i][j] + kk * k;
      }
  }
  return {R[0][0], R[1][0], R[2][0], R[0][1], R[1][1], R[2][1], R[0][2], R[1][2], R[2][2], 0, 0, 0};
}
}  // namespace

class TstMasterFeatureLocks : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;

  planner::SweepOutcome sweep(const SolidPtr& moving, int dz, const std::vector<SolidPtr>& obstacles) {
    const MeshPayload movingMesh = engine_->meshFromSolid(moving, {}, "moving");
    std::vector<MeshPayload> meshes;
    for (const SolidPtr& o : obstacles) meshes.push_back(engine_->meshFromSolid(o, {}, "obstacle"));
    std::vector<const MeshPayload*> pointers;
    for (const MeshPayload& m : meshes) pointers.push_back(&m);
    return planner::verifySweep(*engine_, moving, movingMesh, dz, pointers, profile_, kTolerance, kReach, {}, 0);
  }
  SolidPtr pin(double radius, double height, double x, double y, double z) { return engine_->cylinder(radius, height, 32, {0, 0, 1}, {x, y, z}); }

  /// A place in the wall of the mold where half B has neither a key above the seam nor a socket under it (the planner puts both in the corners): a probe above the seam must meet nothing of half B and a
  /// probe under it must meet at least 85 % of what a plain wall would give (a socket takes much more; the outer wall of the block is drafted, which takes a little).
  std::pair<double, double> freeSpotInTheWall(const SolidPtr& b, const Bounds3& boundsB, double seamZ) {
    const double plain = 3.14159265358979 * 16 * 3 * 0.9936;
    for (int ix = 0; ix < 8; ++ix)
      for (int iy = 0; iy < 8; ++iy) {
        const double x = boundsB.min.x + 4 + 3.5 * ix, y = boundsB.min.y + 4 + 3.5 * iy;
        if (x > boundsB.max.x - 4 || y > boundsB.max.y - 4) continue;
        const SolidPtr above = engine_->intersect(b, pin(4, 3.9, x, y, seamZ + 0.1));
        const SolidPtr below = engine_->intersect(b, pin(4, 3, x, y, seamZ - 3));
        if ((above->isEmpty() || above->volume() < 1e-6) && !below->isEmpty() && below->volume() > 0.85 * plain) return {x, y};
      }
    QTest::qFail("no free spot in the wall of half B", __FILE__, __LINE__);
    return {boundsB.min.x + 4, boundsB.min.y + 4};
  }

  struct Parts {
    SolidPtr a, b, product;  // in the pull frame: half A pulls along +z, half B along -z
    double seamZ = 0;
    Bounds3 boundsA, boundsB;
    MasterMoldPlan plan;
  };
  Parts partsOfAPlan() {
    const MeshPayload product = box(40, 30, 50);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(product, "feature locks"));
    Parts p;
    if (!o.success()) return p;
    p.plan = *o.plan;
    const std::array<double, 12> toPull = rotationOf(o.plan->seam.pullAxis, {0, 0, 1});
    const auto place = [&](const MeshPayload& m, const char* name) { return engine_->transform(engine_->solidFromMesh(m, kTolerance, name), toPull); };
    p.a = place(o.plan->halves[0].mesh, "half A");
    p.b = place(o.plan->halves[1].mesh, "half B");
    p.product = place(product, "product");
    p.seamZ = o.plan->seam.planeOffsetMm;
    p.boundsA = p.a->bounds();
    p.boundsB = p.b->bounds();
    return p;
  }

 private slots:
  void thePlainPlanPassesAllFourSweepsOfTheHalvesAndTheProduct() {
    const Parts p = partsOfAPlan();
    QVERIFY(p.a && p.b);
    QCOMPARE(p.plan.seam.kind, std::string("planar"));
    QCOMPARE(sweep(p.a, +1, {p.b, p.product}).verification, MasterVerification::Verified);  // half A off half B and the product
    QCOMPARE(sweep(p.b, -1, {p.a, p.product}).verification, MasterVerification::Verified);  // half B off half A and the product
    QCOMPARE(sweep(p.product, +1, {p.b}).verification, MasterVerification::Verified);        // the product up out of half B
    QCOMPARE(sweep(p.product, -1, {p.a}).verification, MasterVerification::Verified);        // the product down out of half A
  }

  void aKeyWithAHeadLocksTheHalvesAndAPlainKeyDoesNot() {
    const Parts p = partsOfAPlan();
    QVERIFY(p.a && p.b);
    const auto [x, y] = freeSpotInTheWall(p.b, p.boundsB, p.seamZ);  // in the wall of the mold, clear of the product and of the plan's own keys
    const double z = p.seamZ;
    const SolidPtr neck = pin(1.2, 6, x, y, z - 0.5);
    const SolidPtr headed = engine_->unionOf({neck, pin(2.5, 1, x, y, z + 5)});
    {  // the socket is cut as the key is, so the halves fit at rest: only the head locks them
      const SolidPtr a = engine_->subtract(p.a, headed), b = engine_->unionOf({p.b, headed});
      QCOMPARE(sweep(a, +1, {b, p.product}).verification, MasterVerification::Blocked);
    }
    {  // the control: a key with a draft (narrower toward its tip, as the planner makes them), cut and set the same way
      const SolidPtr tapered = engine_->transform(engine_->solidFromMesh(frustum(1.6, 1.0, 6, 32), kTolerance, "tapered key"), {1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, z - 0.5});
      const SolidPtr a = engine_->subtract(p.a, tapered), b = engine_->unionOf({p.b, tapered});
      const planner::SweepOutcome o = sweep(a, +1, {b, p.product});
      QCOMPARE(o.verification, MasterVerification::Verified);
    }
  }

  void aFlangeLockedUnderASkirtOfTheMatingWallBlocksHalfBAndWithoutTheSkirtItDoesNot() {
    const Parts p = partsOfAPlan();
    QVERIFY(p.a && p.b);
    const double c = p.seamZ, x1 = p.boundsB.max.x, y0 = p.boundsB.min.y, y1 = p.boundsB.max.y;
    const SolidPtr flange = engine_->box({{x1, y0, c - 4}, {x1 + 3, y1, c - 1}});
    {
      // half B carries a flange on its side wall; half A a skirt that comes down outside it and turns in under it (touching its underside)
      const SolidPtr skirt = engine_->unionOf({engine_->box({{x1 + 3, y0, c - 6}, {x1 + 5, y1, c + 1}}), engine_->box({{x1, y0, c - 6}, {x1 + 5, y1, c - 4}})});
      const SolidPtr a = engine_->unionOf({p.a, skirt}), b = engine_->unionOf({p.b, flange});
      QCOMPARE(sweep(b, -1, {a, p.product}).verification, MasterVerification::Blocked);
    }
    {
      const SolidPtr b = engine_->unionOf({p.b, flange});  // the flange alone: nothing is below it
      QCOMPARE(sweep(b, -1, {p.a, p.product}).verification, MasterVerification::Verified);
    }
  }

  void aBarbOnTheInletPostLocksHalfAInItsMasterAndAPlainPostDoesNot() {
    const Parts p = partsOfAPlan();
    QVERIFY(p.a && p.b);
    // The sweep of half A out of Master A, in Master A's own frame (the pour frame): the half and the master as the plan delivers them.
    std::array<double, 12> toPrint{};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) toPrint[static_cast<std::size_t>(3 * j + i)] = p.plan.masters[0].printFromModel[static_cast<std::size_t>(4 * j + i)];
    for (int i = 0; i < 3; ++i) toPrint[static_cast<std::size_t>(9 + i)] = p.plan.masters[0].printFromModel[static_cast<std::size_t>(12 + i)];
    const SolidPtr half = engine_->transform(engine_->solidFromMesh(p.plan.halves[0].mesh, kTolerance, "half A"), toPrint);
    const SolidPtr master = engine_->solidFromMesh(p.plan.masters[0].mesh, kTolerance, "Master A");
    QCOMPARE(sweep(half, +1, {master}).verification, MasterVerification::Verified);
    const Bounds3 hb = half->bounds();
    const double x = hb.min.x + 4, y = hb.min.y + 4, floorZ = hb.min.z, midZ = hb.min.z + 0.5 * (hb.max.z - hb.min.z);
    const SolidPtr stem = pin(1.2, midZ + 4 - (floorZ - 2), x, y, floorZ - 2);  // from inside the master's floor up past the middle of the half
    {
      const SolidPtr post = engine_->unionOf({stem, pin(2.5, 1, x, y, midZ + 4)});  // with a barb
      QCOMPARE(sweep(engine_->subtract(half, post), +1, {engine_->unionOf({master, post})}).verification, MasterVerification::Blocked);
    }
    {
      QCOMPARE(sweep(engine_->subtract(half, stem), +1, {engine_->unionOf({master, stem})}).verification, MasterVerification::Verified);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterFeatureLocks)
#include "tst_master_feature_locks.moc"
