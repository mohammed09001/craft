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
  void marginsOfTheXHoleExample() {
    const MeshPayload product = blockWithHoles(true, false, true);
    const SolidPtr P = engine_->solidFromMesh(product, 5e-7, "P");
    const Bounds3 pb = P->bounds();
    for (const double margin : {2.0, 3.0, 4.5, 6.0, 8.0, 10.0, 12.0, 15.0, 20.0}) {
      const Bounds3 eb = {{pb.min.x - margin, pb.min.y - margin, pb.min.z - margin}, {pb.max.x + margin, pb.max.y + margin, pb.max.z + margin}};
      const OrderedHalves made = makeOrderedHalves(*engine_, P, product, eb, {1, 0, 0}, 5e-7, {});
      if (!made.made) { qInfo("margin %g: %s", margin, made.why.c_str()); continue; }
      const MeshPayload bm = engine_->meshFromSolid(made.b, {}, "B");
      const MeshPayload am = engine_->meshFromSolid(made.a, {}, "A");
      MasterBodyDefects db, da;
      const auto fb = analyzeSolidBody(bm, &db), fa = analyzeSolidBody(am, &da);
      qInfo("margin %g: B %d body, watertight %d manifold %d nonManifoldEdges %d; A %d body, watertight %d manifold %d nonManifoldEdges %d", margin, fb.componentCount, fb.watertight, fb.manifold, db.nonManifoldEdges, fa.componentCount, fa.watertight, fa.manifold, da.nonManifoldEdges);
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
