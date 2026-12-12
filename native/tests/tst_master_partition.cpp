// Step 046: the partition contract (core/master/MasterPartition.h). Real plans (a flat seam, a tapered body, a curved seam, a three-piece mold) satisfy it, structurally and with the Boolean
// kernel; each rule is shown to fire by a plan made to break it.

#include <QtTest>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "SideCoreFixtures.h"
#include "master/MasterPartition.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

/// The first violation, or "none" (QVERIFY2 evaluates its message whether or not the check fails).
std::string first(const std::vector<std::string>& v) { return v.empty() ? std::string("none") : v.front(); }

bool mentions(const std::vector<std::string>& v, const std::string& text) {
  return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(text) != std::string::npos; });
}

}  // namespace

class TstMasterPartition : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MasterMoldOutcome planOf(const MeshPayload& m, const std::string& name) { return planTwoPartMasters(*engine_, seedFor(m, name)); }

  static MeshPayload turned(MeshPayload m) {
    rotate(m, 0.3, -0.5, 0.8, 37);
    return m;
  }
  MeshPayload blockWithBlindHoles() {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5, 0}));
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {-5, 4, 0}));
    return engine_->meshFromSolid(part, {}, "block with two blind holes");
  }

 private slots:
  void aFlatSeamATaperedBodyACurvedSeamAndAThreePieceMoldAllMakeThePartitionTheContractDescribes() {
    struct Case {
      const char* name;
      MeshPayload mesh;
      const char* kind;
      std::size_t pieces;
    };
    const std::vector<Case> cases{{"box", box(30, 20, 40), "planar", 2},
                                  {"frustum", frustum(18, 9, 30, 48), "planar", 2},
                                  {"wavy plate", wavyPlate(20, 24, 4, 6, 3), "height-field", 2},
                                  {"block with blind holes", blockWithBlindHoles(), "ordered", 2},
                                  {"turned block with blind holes", turned(blockWithBlindHoles()), "ordered", 2},
                                  {"block with holes in three directions", blockWithHolesInThreeDirections(*engine_), "three-piece", 3}};
    for (const Case& c : cases) {
      const MasterMoldOutcome o = planOf(c.mesh, c.name);
      QVERIFY2(o.success(), (std::string(c.name) + ": " + describe(o)).c_str());
      QCOMPARE(o.plan->seam.kind, std::string(c.kind));
      const MasterPartition p = partitionOf(*o.plan);
      QCOMPARE(p.domains.size(), c.pieces);
      QCOMPARE(p.releases.size(), c.pieces);
      QCOMPARE(p.frames.size(), c.pieces);
      const std::vector<std::string> structural = checkPartition(*o.plan);
      QVERIFY2(structural.empty(), (std::string(c.name) + ": " + first(structural)).c_str());
      if (p.twoPart()) {
        if (std::string(c.kind) == "ordered")
          QVERIFY(!p.orderIndependent);  // two directions: half A leaves first and half B after it, so the order is part of the plan
        else
          QVERIFY(p.orderIndependent);  // opposing translation: neither half waits for the other
        QCOMPARE(p.releases[0].rank, 0);
        QCOMPARE(p.releases[1].rank, 1);
      }
      const std::vector<std::string> geometric = checkPartitionGeometry(*engine_, *o.plan, c.mesh);
      QVERIFY2(geometric.empty(), (std::string(c.name) + ": " + first(geometric)).c_str());
      qInfo("%-24s %-12s %zu domains, %zu frames, release directions (%.2f, %.2f, %.2f) and (%.2f, %.2f, %.2f), order independent %s", c.name, c.kind, p.domains.size(), p.frames.size(), p.releases[0].direction.x,
            p.releases[0].direction.y, p.releases[0].direction.z, p.releases[1].direction.x, p.releases[1].direction.y, p.releases[1].direction.z, p.orderIndependent ? "yes" : "no");
    }
  }

  void theLayersAreKeptApartAndEachMasterHasItsOwnPourFrame() {
    const MeshPayload m = frustum(18, 9, 30, 48);
    const MasterMoldOutcome o = planOf(m, "frustum");
    QVERIFY(o.success());
    const MasterPartition p = partitionOf(*o.plan);
    QVERIFY(!p.sourceGeometryVersion.empty());
    QCOMPARE(p.seamKind, std::string("planar"));
    // the two masters are cast and printed each in its own frame: both lift the half out along their own +Z, whatever the release direction in the model is
    for (const PartitionPourFrame& f : p.frames) QVERIFY(std::fabs(f.releaseInPrintFrame.x * f.pourDirection.x + f.releaseInPrintFrame.y * f.pourDirection.y + f.releaseInPrintFrame.z * f.pourDirection.z - 1.0) < 1e-6);
    QVERIFY(p.frames[0].printFromModel != p.frames[1].printFromModel);  // not one frame for both
  }

  void eachRuleOfTheContractFiresWhenItIsBroken() {
    const MasterMoldOutcome o = planOf(box(30, 20, 40), "box");
    QVERIFY(o.success());
    const MasterMoldPlan good = *o.plan;
    QVERIFY(checkPartition(good).empty());

    MasterMoldPlan oneHalf = good;  // exactly two outputs
    oneHalf.halves.pop_back();
    QVERIFY(mentions(checkPartition(oneHalf), "exactly two domains") || mentions(checkPartition(oneHalf), "one to one"));
    MasterMoldPlan threeHalves = good;
    threeHalves.halves.push_back(good.halves[0]);
    threeHalves.masters.push_back(good.masters[0]);
    QVERIFY(mentions(checkPartition(threeHalves), "exactly two domains"));

    MasterMoldPlan swapped = good;  // order of the ids
    std::swap(swapped.halves[0], swapped.halves[1]);
    QVERIFY(mentions(checkPartition(swapped), "id order"));

    MasterMoldPlan notUnit = good;
    notUnit.halves[1].releaseDirection = {0, 0, 2};
    QVERIFY(mentions(checkPartition(notUnit), "not a unit vector"));

    MasterMoldPlan sameWay = good;  // two halves leaving the same way are not opposing translation
    sameWay.halves[1].releaseDirection = good.halves[0].releaseDirection;
    QVERIFY(!checkPartition(sameWay).empty());

    MasterMoldPlan skewed = good;  // a pour frame that is not rigid
    skewed.masters[0].printFromModel[0] *= 1.5;
    QVERIFY(mentions(checkPartition(skewed), "not a rigid transform"));

    MasterMoldPlan mirrored = good;  // a mirror is not a rigid motion either
    for (int k : {0, 1, 2}) mirrored.masters[1].printFromModel[static_cast<std::size_t>(k)] *= -1;
    QVERIFY(mentions(checkPartition(mirrored), "not a rigid transform"));

    MasterMoldPlan wrongLift = good;  // the cast half would not lift out of its master along the pour direction
    wrongLift.masters[0].pourDirection = {0, 0, -1};
    QVERIFY(mentions(checkPartition(wrongLift), "does not lift out"));
  }

  void theGeometryCheckFindsHalvesThatOverlapOrLeaveAGap() {
    const MeshPayload m = box(30, 20, 40);
    const MasterMoldOutcome o = planOf(m, "box");
    QVERIFY(o.success());
    QVERIFY(checkPartitionGeometry(*engine_, *o.plan, m).empty());
    // half B slid 3 mm into half A and the product
    MasterMoldPlan moved = *o.plan;
    for (std::size_t i = 0; i < moved.halves[1].mesh.vertexCount(); ++i) moved.halves[1].mesh.positions[3 * i] += 3.0;
    const std::vector<std::string> v = checkPartitionGeometry(*engine_, moved, m);
    QVERIFY2(!v.empty(), "an overlapping half was not found");
    // half B moved 30 mm away: a gap, and the parts are no longer one body
    MasterMoldPlan apart = *o.plan;
    for (std::size_t i = 0; i < apart.halves[1].mesh.vertexCount(); ++i) apart.halves[1].mesh.positions[3 * i + 1] += 300.0;
    const std::vector<std::string> w = checkPartitionGeometry(*engine_, apart, m);
    QVERIFY2(mentions(w, "not one connected whole"), first(w).c_str());
  }
};

QTEST_GUILESS_MAIN(TstMasterPartition)
#include "tst_master_partition.moc"
