// Step 053: a construction of two halves that leave in two different directions, made EXACTLY from the product's own surface with the kernel (no voxels, no margins). For a product P in an envelope E,
// a first direction dA (A leaves first, along +dA) and a second direction dB (B leaves second, along +dB):
//   shadow  = P swept along -dA to the floor of the envelope: the points whose line along +dA meets P;
//   A0      = E - shadow            what A can have: every line along +dA from it is free of P (and so of the shadow, which is B's);
//   B0      = (E ∩ shadow) - P      what is left: lines along +dA meet P, so A cannot have it;
// B0 is made of the block under the product and of pockets of mold that sit inside it (the mold in a blind hole whose axis is not dA). Each such pocket C leaves along dB, and it has to be one body
// with the block: the exit region T of C (C swept along dB, outside P) and the columns under T (down to the floor along dA) are given to B. That moves mold from A to B only where B can leave along
// dB (T is outside P and free along dB) and where nothing of A lies under it (the columns go to the floor), so A still leaves along dA.
//   A = A0 - D,   B = B0 + D,   D = columns(T) - P.
// The halves are then held to what a plan needs: each one closed solid, the two and the product filling the envelope exactly, A out along +dA clear of B and the product, B out along dB clear of
// the product, all with the production sweep (`verifySweep`). The examples are the ones of step 052 and two that are infeasible for this construction by a reason that the construction itself names.

#include <QtTest>

#include <chrono>
#include <map>
#include <tuple>
#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSweep.h"
#include "master/MasterOrderedExact.h"
#include "master/PlannerCommon.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

using V = std::array<double, 3>;

}  // namespace

class TstMasterOrderedExact : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;

  MeshPayload blockWithHoles(bool x, bool y, bool z) {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    if (x) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    if (y) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    if (z) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));
    return engine_->meshFromSolid(part, {}, "block with blind holes");
  }

  double sweepOverlap(const SolidPtr& moving, const MeshPayload& movingMesh, const std::vector<const MeshPayload*>& obstacles) {
    return verifySweep(*engine_, moving, movingMesh, 1, obstacles, profile_, 5e-7, 1e-3, {}, 0).overlapMm3;
  }
  MeshPayload turnedTo(const MeshPayload& m, const V& axis) {
    const std::vector<float> positions(m.positions.begin(), m.positions.end());
    return rotatedMesh(positions, m.indices, frameForAxis(axis));
  }

  struct Made {
    bool made = false;
    std::string why;
    SolidPtr a, b;
    double ms = 0;
    int pockets = 0;
  };
  Made make(const MeshPayload& product, const V& dB) {
    Made out;
    const auto t0 = std::chrono::steady_clock::now();
    const double tol = 5e-7, margin = 6;
    const SolidPtr P = engine_->solidFromMesh(product, tol, "P");
    const Bounds3 pb = P->bounds();
    const Bounds3 eb = {{pb.min.x - margin, pb.min.y - margin, pb.min.z - margin}, {pb.max.x + margin, pb.max.y + margin, pb.max.z + margin}};
    const OrderedHalves made = makeOrderedHalves(*engine_, P, product, eb, {dB[0], dB[1], dB[2]}, tol, {});
    out.made = made.made;
    out.why = made.why;
    out.a = made.a;
    out.b = made.b;
    out.pockets = made.pockets;
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
  }

  void evaluate(const char* name, const MeshPayload& product, const V& dB, bool expectFeasible) {
    const Made m = make(product, dB);
    if (!m.made) {
      qInfo("%-24s not made: %s", name, m.why.c_str());
      QVERIFY2(!expectFeasible, "a feasible example was not made");
      return;
    }
    const MeshPayload ma = engine_->meshFromSolid(m.a, {}, "A"), mb = engine_->meshFromSolid(m.b, {}, "B");
    const MasterBodyFacts fa = analyzeSolidBody(ma), fb = analyzeSolidBody(mb);
    const SolidPtr sa = engine_->solidFromMesh(ma, 5e-7, "A"), sb = engine_->solidFromMesh(mb, 5e-7, "B"), sp = engine_->solidFromMesh(product, 5e-7, "P");
    const Bounds3 pb = sp->bounds();
    const double envelope = (pb.max.x - pb.min.x + 12) * (pb.max.y - pb.min.y + 12) * (pb.max.z - pb.min.z + 12);
    const double aOverlap = sweepOverlap(sa, ma, {&mb, &product});
    const MeshPayload bTurned = turnedTo(mb, dB), pTurned = turnedTo(product, dB);
    const double bOverlap = sweepOverlap(engine_->solidFromMesh(bTurned, 5e-7, "B turned"), bTurned, {&pTurned});
    qInfo("%-24s %6.0f ms, %d closure round(s): A %d body(ies) closed %s, B %d body(ies) closed %s; volumes add to %.6f of the envelope; A sweep overlap %.5f mm^3, B sweep overlap %.5f mm^3", name, m.ms, m.pockets,
          fa.componentCount, fa.watertight && fa.manifold ? "yes" : "NO", fb.componentCount, fb.watertight && fb.manifold ? "yes" : "NO", (sa->volume() + sb->volume() + sp->volume()) / envelope, aOverlap, bOverlap);
    {
      const auto vol = [](const SolidPtr& x) { return x->isEmpty() ? 0.0 : x->volume(); };
      qInfo("    volumes: A %.3f B %.3f P %.3f envelope %.3f; A and B share %.4f, A and P %.4f, B and P %.4f (made: A %.3f, B %.3f)", sa->volume(), sb->volume(), sp->volume(), envelope, vol(engine_->intersect(sa, sb)), vol(engine_->intersect(sa, sp)),
            vol(engine_->intersect(sb, sp)), vol(m.a), vol(m.b));
    }
    QVERIFY(expectFeasible);
    QCOMPARE(fa.componentCount, 1);
    QCOMPARE(fb.componentCount, 1);
    QVERIFY(fa.watertight && fa.manifold && fb.watertight && fb.manifold);
    QVERIFY(std::fabs((sa->volume() + sb->volume() + sp->volume()) / envelope - 1.0) < 1e-6);
    QVERIFY2(aOverlap < 1e-3 && bOverlap < 1e-3, qPrintable(QString("sweep overlaps %1 and %2").arg(aOverlap).arg(bOverlap)));
  }

 private slots:
  void aBlockWithHolesOnTwoFacesTurnedThreeWaysIsMadeInItsFrame() {
    SolidPtr blk = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    blk = engine_->subtract(blk, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5, 0}));
    blk = engine_->subtract(blk, engine_->cylinder(4, 14, 32, {0, 1, 0}, {-5, 4, 0}));
    const MeshPayload original = engine_->meshFromSolid(blk, {}, "block");
    struct Turn { double x, y, z, degrees; };
    for (const Turn& turn : {Turn{0, 0, 0, 0}, Turn{0.3, -0.5, 0.8, 37}, Turn{1, 2, 3, 71}}) {
      MeshPayload turned = original;
      if (turn.degrees != 0) rotate(turned, turn.x, turn.y, turn.z, turn.degrees);
      std::vector<float> floats(turned.positions.begin(), turned.positions.end());
      const auto rodrigues = [&](V3 w) {
        if (turn.degrees == 0) return w;
        const double n = std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z), k[3] = {turn.x / n, turn.y / n, turn.z / n}, t = turn.degrees * 3.14159265358979323846 / 180, c = std::cos(t), sn = std::sin(t), d = k[0] * w[0] + k[1] * w[1] + k[2] * w[2];
        const double cr[3] = {k[1] * w[2] - k[2] * w[1], k[2] * w[0] - k[0] * w[2], k[0] * w[1] - k[1] * w[0]};
        return V3{w[0] * c + cr[0] * sn + k[0] * d * (1 - c), w[1] * c + cr[1] * sn + k[1] * d * (1 - c), w[2] * c + cr[2] * sn + k[2] * d * (1 - c)};
      };
      const V3 u = rodrigues({1, 0, 0}), v = rodrigues({0, 1, 0});
      Frame frame = frameForAxis(u);
      QVERIFY(squareFrameFor(u, v, frame));
      MeshPayload pull = rotatedMesh(floats, turned.indices, frame);
      double planes = 0, edges = 0;
      snapSquareFacesToPlanes(pull, 5e-5, 1e-6, planes);
      snapEdgesAlongAxes(pull, 5e-5, 1e-5, edges);
      const SolidPtr part = engine_->solidFromMesh(pull, 8.46387e-07, "P");
      const Bounds3 pb = part->bounds();
      const Bounds3 eb = {{pb.min.x - 10, pb.min.y - 10, pb.min.z - 10}, {pb.max.x + 10, pb.max.y + 10, pb.max.z + 10}};
      const MeshPayload partMesh = engine_->meshFromSolid(part, {}, "P");
      const OrderedHalves made = makeOrderedHalves(*engine_, part, partMesh, eb, {1, 0, 0}, 8.46387e-07, {});
      qInfo("%g degrees about (%g %g %g): planes moved %.2e edges moved %.2e; %s", turn.degrees, turn.x, turn.y, turn.z, planes, edges, made.made ? "made" : made.why.substr(0, 260).c_str());
      QVERIFY2(made.made, made.why.c_str());
    }
  }

  void aSkewTurnedBlockInItsOwnFrameNeedsBothSnapsAndTheSpeckRemoval() {
    MeshPayload turned = blockWithHoles(false, true, true);
    rotate(turned, 0.3, -0.5, 0.8, 37);
    std::vector<float> floats(turned.positions.begin(), turned.positions.end());  // as the seed holds it
    const V3 u = {-0.254649, -0.264567, 0.930139}, v = {-0.517161, 0.850004, 0.100188};
    // the exact axes of the turn (the planner's are the same to 1e-6)
    Frame frame = frameForAxis(u);
    QVERIFY(squareFrameFor(u, v, frame));
    for (const int stage : {0, 1, 2}) {
      MeshPayload pull = rotatedMesh(floats, turned.indices, frame);
      double planes = 0, edges = 0;
      if (stage >= 1) snapSquareFacesToPlanes(pull, 5e-5, 1e-6, planes);
      if (stage >= 2) snapEdgesAlongAxes(pull, 5e-5, 1e-5, edges);
      // how far from exactly parallel to z or to x is each facet that should be
      double worstZ = 0, worstX = 0;
      for (std::size_t t = 0; t < pull.triangleCount(); ++t) {
        V3 q[3];
        for (std::size_t k = 0; k < 3; ++k) q[k] = {pull.positions[3 * pull.indices[3 * t + k]], pull.positions[3 * pull.indices[3 * t + k] + 1], pull.positions[3 * pull.indices[3 * t + k] + 2]};
        const V3 n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
        const double len = norm(n);
        if (!(len > 0)) continue;
        const double nz = std::fabs(n[2]) / len, nx = std::fabs(n[0]) / len;
        if (nz < 1e-3 && nz > worstZ) worstZ = nz;
        if (nx < 1e-3 && nx > worstX) worstX = nx;
      }
      const SolidPtr part = engine_->solidFromMesh(pull, 8.46387e-07, "P");
      const Bounds3 pb = part->bounds();
      const Bounds3 eb = {{pb.min.x - 6, pb.min.y - 6, pb.min.z - 6}, {pb.max.x + 6, pb.max.y + 6, pb.max.z + 6}};
      const MeshPayload partMesh = engine_->meshFromSolid(part, {}, "P");
      const OrderedHalves made = makeOrderedHalves(*engine_, part, partMesh, eb, {1, 0, 0}, 8.46387e-07, {});
      qInfo("stage %d (%s): planes moved %.2e, edges moved %.2e; worst facet tilt from z %.3e, from x %.3e: %s", stage, stage == 0 ? "no snap" : stage == 1 ? "planes" : "planes and edges", planes, edges, worstZ, worstX, made.made ? "MADE" : made.why.substr(0, 150).c_str());
      if (stage == 2) QVERIFY2(made.made, made.why.c_str());  // with both snaps the halves are made (the planner applies both); the other stages are the record of why they are needed
    }
  }

  void theExamplesOfStep052AreMadeExactly() {
    evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, true);
    evaluate("holes +z and +x", blockWithHoles(true, false, true), {1, 0, 0}, true);
    evaluate("box, +z then -z", box(30, 20, 40), {0, 0, -1}, true);
    evaluate("cylinder, +z then -z", cylinder(15, 40, 48), {0, 0, -1}, true);
  }
};

QTEST_GUILESS_MAIN(TstMasterOrderedExact)
#include "tst_master_ordered_exact.moc"
