// Step 072: the interpenetration at the start of a release motion, which the continuous translation check assumes absent. Analytic cases with known answers (touching of every kind, containment,
// coincident and nested bodies, a pin in a hole with and without interference), random boxes against their exact overlap, and random rotated solids against the kernel's own intersection volume as
// the independent oracle.

#include <QtTest>

#include <random>

#include "InitialOverlap.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "TranslationClearance.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterInitialOverlap : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload cube(double x, double y, double z, double sx = 1, double sy = 1, double sz = 1) { return engine_->meshFromSolid(engine_->box({{x, y, z}, {x + sx, y + sy, z + sz}}), {}, "cube"); }
  StartOverlap verdict(const MeshPayload& a, const MeshPayload& b) {
    const StartOverlap ab = bodiesOverlapAtStart(a, b).verdict, ba = bodiesOverlapAtStart(b, a).verdict;
    if (ab != ba) qWarning("the two argument orders disagree");
    return ab == ba ? ab : StartOverlap::Unresolved;
  }

  // The two predicates together are the continuous release check of one translation: the bodies must not overlap at the start (`bodiesOverlapAtStart`), and then no obstacle may lie ahead of the
  // moving body on any line along the motion (`translationClearance`). 0: released; 1: blocked at the start; 2: blocked along the way.
  int release(const MeshPayload& moving, const MeshPayload& obstacle, double direction) {
    if (bodiesOverlapAtStart(moving, obstacle).verdict != StartOverlap::Clear) return 1;
    const TranslationClearance c = translationClearance(moving, {&obstacle}, direction, 1e-5);
    return c.depthMm > 1e-6 ? 2 : 0;
  }

 private slots:
  void aMotionIsReleasedOrBlockedAtTheStartOrAlongTheWay() {
    const SolidPtr holeBlock = engine_->subtract(engine_->box({{-10, -10, 0}, {10, 10, 10}}), engine_->cylinder(3, 12, 64, {0, 0, 1}, {0, 0, -1}));
    const MeshPayload through = engine_->meshFromSolid(holeBlock, {}, "through");
    const auto pin = [&](double radius) { return engine_->meshFromSolid(engine_->cylinder(radius, 6, 64, {0, 0, 1}, {0, 0, 2}), {}, "pin"); };
    QCOMPARE(release(pin(2.9), through, +1), 0);   // a pin in a through hole leaves along the axis
    QCOMPARE(release(pin(3.1), through, +1), 1);   // interference: blocked before it moves
    const SolidPtr pocketBlock = engine_->subtract(engine_->box({{-10, -10, 0}, {10, 10, 10}}), engine_->cylinder(3, 8, 64, {0, 0, 1}, {0, 0, 2}));
    const MeshPayload pocket = engine_->meshFromSolid(pocketBlock, {}, "pocket");  // a blind hole open at the top, floor at z = 2
    const MeshPayload peg = engine_->meshFromSolid(engine_->cylinder(2.9, 4, 64, {0, 0, 1}, {0, 0, 2}), {}, "peg");  // standing on the floor
    QCOMPARE(release(peg, pocket, +1), 0);          // out of the open top
    QCOMPARE(release(peg, pocket, -1), 2);          // into the floor
    const SolidPtr shell = engine_->subtract(engine_->box({{-5, -5, -5}, {5, 5, 5}}), engine_->box({{-2, -2, -2}, {2, 2, 2}}));
    QCOMPARE(release(cube(-1, -1, -1, 2, 2, 2), engine_->meshFromSolid(shell, {}, "shell"), +1), 2);  // sealed in a cavity: contained, nothing crosses, the wall is ahead
    QCOMPARE(release(cube(0, 0, 0), cube(1, 0, 0), +1), 0);   // a wall alongside it: grazing along a shared face
    QCOMPARE(release(cube(0, 0, 0), cube(1, 1, 0), +1), 0);   // an edge alongside it
    QCOMPARE(release(cube(0, 0, 0), cube(0, 0, -1), +1), 0);  // standing on a body: leaving a shared face
    QCOMPARE(release(cube(0, 0, 0), cube(0, 0, 1), +1), 2);   // a body on top of it, face against face: the face ahead stops it at once (touching, not overlapping)
    QCOMPARE(release(cube(0, 0, 0), cube(0.5, 0.5, 4, 1, 1, 1), +1), 2);  // a body above and off to a side, still over part of it
  }

  void touchingOfEveryKindIsNotAnOverlap() {
    QCOMPARE(verdict(cube(0, 0, 0), cube(5, 0, 0)), StartOverlap::Clear);       // apart
    QCOMPARE(verdict(cube(0, 0, 0), cube(1, 0, 0)), StartOverlap::Clear);       // a shared face
    QCOMPARE(verdict(cube(0, 0, 0), cube(1, 0.5, 0.25)), StartOverlap::Clear);  // a face against part of a face
    QCOMPARE(verdict(cube(0, 0, 0), cube(1, 1, 0)), StartOverlap::Clear);       // an edge against an edge
    QCOMPARE(verdict(cube(0, 0, 0), cube(1, 1, 1)), StartOverlap::Clear);       // a corner against a corner
    QCOMPARE(verdict(cube(0, 0, 0, 2, 2, 2), cube(0.5, 0.5, 2, 1, 1, 1)), StartOverlap::Clear);  // a small body standing on a face
    QCOMPARE(verdict(cube(0, 0, 0, 2, 2, 2), cube(2, 0.5, 0.5, 1, 0.25, 0.25)), StartOverlap::Clear);
  }

  void interpenetrationOfEveryKindIsAnOverlap() {
    QCOMPARE(verdict(cube(0, 0, 0), cube(0.9, 0.9, 0.9)), StartOverlap::Overlap);      // a corner by 0.1
    QCOMPARE(verdict(cube(0, 0, 0), cube(0.5, 0.5, 0.5)), StartOverlap::Overlap);      // half way
    QCOMPARE(verdict(cube(0, 0, 0), cube(0.99, 0, 0)), StartOverlap::Overlap);         // a slab 0.01 thick
    QCOMPARE(verdict(cube(0, 0, 0, 4, 4, 4), cube(1, 1, 1, 1, 1, 1)), StartOverlap::Overlap);  // containment, nothing crosses
    QCOMPARE(verdict(cube(0, 0, 0), cube(0, 0, 0)), StartOverlap::Overlap);            // identical
    QCOMPARE(verdict(cube(0, 0, 0, 2, 2, 2), cube(0, 0, 0, 1, 1, 1)), StartOverlap::Overlap);  // nested, sharing three walls
    QCOMPARE(verdict(cube(0, 0, 0, 2, 2, 2), cube(0, 0.5, 0.5, 1, 1, 1)), StartOverlap::Overlap);  // nested, sharing one wall
    QCOMPARE(verdict(cube(0, 0, 0, 2, 2, 2), cube(0, 0, 0, 2, 2, 1)), StartOverlap::Overlap);  // a half of it
  }

  void aPinInAHoleIsClearWithClearanceAndOverlapsWithInterference() {
    const auto block = [&] { return engine_->subtract(engine_->box({{-10, -10, 0}, {10, 10, 10}}), engine_->cylinder(3, 12, 64, {0, 0, 1}, {0, 0, -1})); };
    const MeshPayload holed = engine_->meshFromSolid(block(), {}, "block");
    const auto pin = [&](double radius) { return engine_->meshFromSolid(engine_->cylinder(radius, 14, 64, {0, 0, 1}, {0, 0, -2}), {}, "pin"); };
    QCOMPARE(verdict(holed, pin(2.99)), StartOverlap::Clear);   // 0.01 of clearance all round
    QCOMPARE(verdict(holed, pin(3.0)), StartOverlap::Clear);    // exactly the hole: touching all round
    QCOMPARE(verdict(holed, pin(3.01)), StartOverlap::Overlap);  // 0.01 of interference
    QCOMPARE(verdict(holed, pin(1.0)), StartOverlap::Clear);
  }

  void anOverlapThinnerThanTheProbeWithNoCrossingIsTheDocumentedBlindSpot() {
    // Two coincident faces with a sheet of 1e-5 between a cube and a slightly larger cube that contains it: nothing crosses, every corner is on or in, and the probe (1e-4) is deeper than the overlap.
    // The check says Overlap here (the inward probe of the shared faces lies inside the larger cube): the blind spot is an overlap that is thinner than the probe AND has no crossing AND no corner strictly inside.
    const MeshPayload a = cube(0, 0, 0, 1, 1, 1), b = cube(0, 0, 0, 1, 1, 1.00001);
    QCOMPARE(verdict(a, b), StartOverlap::Overlap);
    // a thin shell lying on a face (thickness 1e-5 on a unit face): touching, not interpenetrating, and Clear
    QCOMPARE(verdict(cube(0, 0, 0), cube(0, 0, 1, 1, 1, 0.00001)), StartOverlap::Clear);
  }

  void randomBoxesOnAGridAgreeWithTheirExactOverlap() {
    std::mt19937 rng(7);
    const auto grid = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng) * 0.5; };
    int overlapping = 0, touching = 0, apart = 0;
    for (int i = 0; i < 1500; ++i) {
      const double ax = grid(0, 6), ay = grid(0, 6), az = grid(0, 6), as = grid(1, 4), bx = grid(0, 6), by = grid(0, 6), bz = grid(0, 6), bs = grid(1, 4);
      const double bsx = grid(1, 4), bsy = grid(1, 4);
      const auto ov = [](double a0, double a1, double b0, double b1) { return std::min(a1, b1) - std::max(a0, b0); };
      const double ox = ov(ax, ax + as, bx, bx + bsx), oy = ov(ay, ay + as, by, by + bsy), oz = ov(az, az + as, bz, bz + bs);
      const bool exact = ox > 0 && oy > 0 && oz > 0;
      const bool touchesOrApart = !exact;
      const StartOverlap v = verdict(cube(ax, ay, az, as, as, as), cube(bx, by, bz, bsx, bsy, bs));
      if (exact) ++overlapping; else if (ox >= 0 && oy >= 0 && oz >= 0) ++touching; else ++apart;
      QVERIFY2((v == StartOverlap::Overlap) == exact && v != StartOverlap::Unresolved, qPrintable(QString("case %1: A (%2,%3,%4,%5) B (%6,%7,%8,%9x%10x%11): exact %12, found %13").arg(i).arg(ax).arg(ay).arg(az).arg(as).arg(bx).arg(by).arg(bz).arg(bsx).arg(bsy).arg(bs).arg(exact).arg(static_cast<int>(v))));
      Q_UNUSED(touchesOrApart);
    }
    qInfo("1500 box pairs on a half-millimetre grid: %d overlapping, %d touching, %d apart: all agree with the exact overlap", overlapping, touching, apart);
    QVERIFY(overlapping > 100 && touching > 100 && apart > 100);
  }

  void randomRotatedSolidsAgreeWithTheKernelsIntersection() {
    // The independent oracle: the geometry kernel's volume of the intersection. Pairs whose overlap is clearly positive (> 1e-3 mm^3) or exactly absent must be called as the kernel says.
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> u(-1, 1);
    int overlapping = 0, clear = 0, ambiguous = 0;
    for (int i = 0; i < 120; ++i) {
      const auto body = [&](int kind) {
        MeshPayload m = kind == 0 ? box(3 + 2 * std::fabs(u(rng)), 3 + 2 * std::fabs(u(rng)), 3 + 2 * std::fabs(u(rng))) : kind == 1 ? cylinder(1.5 + std::fabs(u(rng)), 4, 24) : frustum(2, 1, 4, 24);
        rotate(m, u(rng), u(rng), u(rng) + 1.5, 180 * u(rng));
        const double dx = 2.5 * u(rng), dy = 2.5 * u(rng), dz = 2.5 * u(rng);
        for (std::size_t k = 0; k < m.vertexCount(); ++k) {
          m.positions[3 * k] += dx;
          m.positions[3 * k + 1] += dy;
          m.positions[3 * k + 2] += dz;
        }
        return m;
      };
      const MeshPayload a = body(i % 3), b = body((i / 3) % 3);
      const SolidPtr sa = engine_->solidFromMesh(a, 5e-7, "a"), sb = engine_->solidFromMesh(b, 5e-7, "b");
      const SolidPtr both = engine_->intersect(sa, sb);
      const double volume = both->isEmpty() ? 0.0 : both->volume();
      const StartOverlap v = verdict(a, b);
      if (volume > 1e-3) {
        ++overlapping;
        QVERIFY2(v == StartOverlap::Overlap, qPrintable(QString("pair %1: the kernel says %2 mm^3 of overlap").arg(i).arg(volume)));
      } else if (volume == 0) {
        ++clear;
        QVERIFY2(v == StartOverlap::Clear, qPrintable(QString("pair %1: the kernel says no overlap, found %2").arg(i).arg(static_cast<int>(v))));
      } else {
        ++ambiguous;
      }
    }
    qInfo("120 rotated pairs: %d overlap by more than 1e-3 mm^3 (all found), %d have none (all clear), %d in between (not judged)", overlapping, clear, ambiguous);
    QVERIFY(overlapping > 10 && clear > 10);
  }
};

QTEST_GUILESS_MAIN(TstMasterInitialOverlap)
#include "tst_master_initial_overlap.moc"
