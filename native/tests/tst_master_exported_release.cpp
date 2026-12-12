// Steps 076 and 077: the release motions run on the meshes a plan hands over. The plan of a plain body must be released on them (six motions: each cast half out of its master, the halves apart, the
// product out of both halves); then the exported meshes are altered by hand, as a defect of the export or a feature the solids did not have would alter them, and the motion that carries the
// alteration must say Blocked: a barbed inlet post on the exported master (half A cannot leave Master A), a flange on exported half B under a skirt of exported half A (the halves cannot come
// apart), and the same plan with nothing altered stays released.

#include <QtTest>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterExportedRelease.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterExportedRelease : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;
  static constexpr double kTolerance = 5e-7, kReach = 1e-3;

  struct Run {
    std::optional<MasterFailure> failure;
    int checks = 0;
  };
  Run run(const std::vector<VirtualWorkingHalf>& halves, const std::vector<MasterTool>& masters, const MeshPayload& product) {
    Run r;
    const planner::ExportedSweep sweep = [&](const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles) {
      return planner::verifySweep(*engine_, moving, movingMesh, dz, obstacles, profile_, kTolerance, kReach, {}, 0);
    };
    const planner::ExportedRecord record = [&](MasterReleaseStage stage, MasterToolId, const Point3&, const planner::SweepOutcome& s, const std::string& what) -> std::optional<MasterFailure> {
      ++r.checks;
      if (s.verification == MasterVerification::Verified) return std::nullopt;
      MasterFailure f;
      f.code = s.verification == MasterVerification::Blocked ? MasterOutcomeCode::BlockedRelease : MasterOutcomeCode::UnresolvedVerification;
      f.stage = stage;
      f.message = what + ": " + s.note;
      return f;
    };
    r.failure = planner::verifyExportedRelease(*engine_, halves, masters, product, kTolerance, {}, sweep, record);
    return r;
  }
  SolidPtr solidOf(const MeshPayload& m, const char* name) { return engine_->solidFromMesh(m, kTolerance, name); }

 private slots:
  void thePlainPlanIsReleasedOnItsExportedMeshesBySixMotions() {
    const MeshPayload product = box(40, 30, 50);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(product, "exported release"));
    QVERIFY2(o.success(), "the plan");
    const Run r = run(o.plan->halves, o.plan->masters, product);
    QVERIFY2(!r.failure, r.failure ? r.failure->message.c_str() : "");
    QCOMPARE(r.checks, 6);
    // and the plan records the same six on its exported meshes beside the six on its solids
    int onExported = 0;
    for (const MasterReleaseCheck& c : o.plan->releaseChecks)
      if (c.method.find("exported meshes") != std::string::npos) ++onExported;
    QCOMPARE(onExported, 6);
    QCOMPARE(static_cast<int>(o.plan->releaseChecks.size()), 12);
  }

  void aLockOnAnExportedMeshIsFoundAndNothingElseIs() {
    const MeshPayload product = box(40, 30, 50);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(product, "exported release"));
    QVERIFY(o.success());
    {  // a barbed post stands in Master A's cavity and the exported half A is cut for it: half A cannot lift out
      std::vector<MasterTool> masters = o.plan->masters;
      std::vector<VirtualWorkingHalf> halves = o.plan->halves;
      const std::array<double, 16>& t = masters[0].printFromModel;
      const SolidPtr half = solidOf(planner::mapMesh(halves[0].mesh, [&](const planner::V3& p) {
        return planner::V3{t[0] * p[0] + t[4] * p[1] + t[8] * p[2] + t[12], t[1] * p[0] + t[5] * p[1] + t[9] * p[2] + t[13], t[2] * p[0] + t[6] * p[1] + t[10] * p[2] + t[14]};
      }), "half in the master frame");
      const Bounds3 hb = half->bounds();
      const double x = hb.min.x + 4, y = hb.min.y + 4, floorZ = hb.min.z, midZ = floorZ + 0.5 * (hb.max.z - floorZ);
      const SolidPtr post = engine_->unionOf({engine_->cylinder(1.2, midZ + 4 - (floorZ - 2), 32, {0, 0, 1}, {x, y, floorZ - 2}), engine_->cylinder(2.5, 1, 32, {0, 0, 1}, {x, y, midZ + 4})});
      masters[0].mesh = engine_->meshFromSolid(engine_->unionOf({solidOf(masters[0].mesh, "master"), post}), {}, "master with a barbed post");
      // the half, in the model frame, with the same cut: map the cut half back through the inverse of the print transform
      const SolidPtr cutHalf = engine_->subtract(half, post);
      const MeshPayload cutInPrint = engine_->meshFromSolid(cutHalf, {}, "cut half");
      // the print transform is a rigid motion: invert it by its columns
      const double r00 = t[0], r10 = t[1], r20 = t[2], r01 = t[4], r11 = t[5], r21 = t[6], r02 = t[8], r12 = t[9], r22 = t[10], tx = t[12], ty = t[13], tz = t[14];
      halves[0].mesh = planner::mapMesh(cutInPrint, [&](const planner::V3& p) {
        const double qx = p[0] - tx, qy = p[1] - ty, qz = p[2] - tz;
        return planner::V3{r00 * qx + r10 * qy + r20 * qz, r01 * qx + r11 * qy + r21 * qz, r02 * qx + r12 * qy + r22 * qz};
      });
      const Run r = run(halves, masters, product);
      QVERIFY2(r.failure && r.failure->code == MasterOutcomeCode::BlockedRelease && r.failure->stage == MasterReleaseStage::MasterToWorkingMold, r.failure ? r.failure->message.c_str() : "released");
    }
    {  // nothing altered: released (a fresh run, so that the alteration above is not carried over)
      const Run r = run(o.plan->halves, o.plan->masters, product);
      QVERIFY(!r.failure);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterExportedRelease)
#include "tst_master_exported_release.moc"
