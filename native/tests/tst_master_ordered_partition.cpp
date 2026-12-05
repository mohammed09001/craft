// Step 051: the ordered two-domain search and its checker (core/master/MasterOrderedPartition.h), held to analytic examples: partitions the search must find and the checker accept, partitions
// the checker must reject for the obligation they break, an order the search must prove impossible (trapped mold), a problem whose mold cannot be joined into one second half (made directly
// from masks, to test the logic of the search and nothing else), and the case where nothing is trapped and still no two-body partition exists.

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterOrderedPartition.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

using V = std::array<double, 3>;

/// The first direction is +axis; the second any direction. Rays are exact.
OrderedProblem problemOf(const MeshPayload& mesh, int axis, bool positive, const V& second, int resolution) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Bounds3 bounds = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (int a = 0; a < 3; ++a) {
      bounds.min[a] = std::min(bounds.min[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
      bounds.max[a] = std::max(bounds.max[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
    }
  OrderedProblem p;
  const double margin = 6, longest = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z}) + 2 * margin;
  p.grid.voxel = longest / resolution;
  for (int a = 0; a < 3; ++a) {
    p.grid.origin[a] = bounds.min[a] - margin;
    p.grid.n[a] = std::max(1, static_cast<int>(std::ceil((bounds.max[a] - bounds.min[a] + 2 * margin) / p.grid.voxel)));
  }
  p.solid = voxels::voxelise(p.grid, positions, mesh.indices, {});
  V first{0, 0, 0};
  first[static_cast<std::size_t>(axis)] = positive ? 1 : -1;
  p.blockedFirst = exactBlockedMask(p.grid, p.solid, positions, mesh.indices, first);
  p.blockedSecond = exactBlockedMask(p.grid, p.solid, positions, mesh.indices, second);
  p.axis = axis;
  p.positive = positive;
  return p;
}

bool mentions(const std::vector<std::string>& v, const std::string& text) {
  return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(text) != std::string::npos; });
}
std::string first(const std::vector<std::string>& v) { return v.empty() ? std::string("none") : v.front(); }

}  // namespace

class TstMasterOrderedPartition : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload blockWithHoles(bool x, bool y, bool z) {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    if (x) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    if (y) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    if (z) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));
    return engine_->meshFromSolid(part, {}, "block with blind holes");
  }

 private slots:
  void theSearchFindsTwoConnectedHalvesWhereTheyExistAndTheCheckerAcceptsThem() {
    struct Case {
      const char* name;
      MeshPayload mesh;
      int axis;
      bool positive;
      V second;
    };
    const std::vector<Case> cases{{"holes +x and +y, +x first", blockWithHoles(true, true, false), 0, true, {0, 1, 0}},
                                  {"holes +x and +z, +x first", blockWithHoles(true, false, true), 0, true, {0, 0, 1}},
                                  {"holes +x and +y, +y first", blockWithHoles(true, true, false), 1, true, {1, 0, 0}},
                                  {"a box, +z then -z", box(30, 20, 40), 2, true, {0, 0, -1}}};
    for (const Case& c : cases) {
      const OrderedProblem p = problemOf(c.mesh, c.axis, c.positive, c.second, 48);
      const OrderedResult r = searchOrderedPartition(p);
      qInfo("%-28s B_min %zu voxels in %d piece(s), B_max %zu in %d; A %zu, B %zu; verdict %s", c.name, r.bMin, r.piecesBMin, r.bMax, r.piecesBMax, r.a, r.b,
            r.verdict == OrderedVerdict::Feasible ? "feasible" : r.verdict == OrderedVerdict::Trapped ? "trapped" : r.verdict == OrderedVerdict::BNotConnectable ? "B cannot be joined" : "unresolved");
      QVERIFY2(r.verdict == OrderedVerdict::Feasible, (std::string(c.name) + ": " + r.reason).c_str());
      const OrderedChecked checked = checkOrderedPartition(p, r.labels);
      QVERIFY2(checked.violations.empty(), first(checked.violations).c_str());
      QCOMPARE(checked.piecesA, 1);
      QCOMPARE(checked.piecesB, 1);
    }
  }

  void theBridgeThatJoinsTheSecondHalfCanBeGivenAThickness() {
    // With no thickness asked the second half is joined by a path of a voxel or two (a few dozen voxels added in all); asked for a bridge of 2r + 1 voxels it is built that thick, or the search says
    // that no bridge of that thickness exists (an upper bound on what a mold maker can have: P7, as far as a model of voxels can say).
    const MeshPayload m = blockWithHoles(true, true, false);
    OrderedProblem p = problemOf(m, 0, true, {0, 1, 0}, 48);
    std::size_t previous = 0;
    for (const int radius : {0, 1, 2, 3, 4}) {
      p.thicknessVoxels = radius;
      const OrderedResult r = searchOrderedPartition(p);
      qInfo("bridge thickness %d: %s; B %zu voxels (B_min %zu), A %zu", 2 * radius + 1, r.verdict == OrderedVerdict::Feasible ? "feasible" : r.verdict == OrderedVerdict::BNotConnectable ? "no such bridge" : "unresolved", r.b, r.bMin,
            r.a);
      if (r.verdict == OrderedVerdict::Feasible) {
        QVERIFY(checkOrderedPartition(p, r.labels).violations.empty());
        QVERIFY(r.b >= previous);  // a thicker bridge takes more of the mold
        previous = r.b;
      }
    }
    p.thicknessVoxels = 1;
    QCOMPARE(searchOrderedPartition(p).verdict, OrderedVerdict::Feasible);
  }

  void aSearchThatCanProveItImpossibleDoesWhenMoldIsTrapped() {
    const MeshPayload ball = engine_->meshFromSolid(engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0})), {}, "hollow ball");
    OrderedResult r = searchOrderedPartition(problemOf(ball, 0, true, {0, 1, 0}, 40));
    QCOMPARE(r.verdict, OrderedVerdict::Trapped);
    QVERIFY(r.trapped > 0);
    r = searchOrderedPartition(problemOf(blockWithHoles(true, true, true), 0, true, {0, 1, 0}, 40));
    QCOMPARE(r.verdict, OrderedVerdict::Trapped);  // the +z hole's mold is free along neither
  }

  void theCheckerRejectsEachProposalForTheObligationItBreaks() {
    const MeshPayload m = blockWithHoles(true, true, false);
    const OrderedProblem p = problemOf(m, 0, true, {0, 1, 0}, 48);
    const OrderedResult good = searchOrderedPartition(p);
    QCOMPARE(good.verdict, OrderedVerdict::Feasible);
    const std::size_t n = p.grid.count();

    // the naive partition: A is what is free along the first direction, B the rest: B is two bodies (P3)
    std::vector<std::uint8_t> naive(n, 0);
    for (std::size_t i = 0; i < n; ++i)
      if (!p.solid[i]) naive[i] = p.blockedFirst[i] ? 2 : 1;
    OrderedChecked c = checkOrderedPartition(p, naive);
    QVERIFY2(mentions(c.violations, "P3"), first(c.violations).c_str());
    QVERIFY(!mentions(c.violations, "P1"));

    // a voxel of A moved to B behind... the closure broken: take a voxel of A that has A voxels behind it and give the one in front to B: a B voxel in front of an A voxel (P4)
    std::vector<std::uint8_t> broken = good.labels;
    bool done = false;
    for (int z = 0; z < p.grid.n[2] && !done; ++z)
      for (int y = 0; y < p.grid.n[1] && !done; ++y)
        for (int x = 1; x + 1 < p.grid.n[0] && !done; ++x) {
          const std::size_t here = p.grid.index(x, y, z), behind = p.grid.index(x - 1, y, z);
          if (broken[here] == 1 && broken[behind] == 1 && !p.blockedSecond[here]) {
            broken[here] = 2;
            done = true;
          }
        }
    QVERIFY(done);
    c = checkOrderedPartition(p, broken);
    QVERIFY2(mentions(c.violations, "P4") && mentions(c.violations, "P6"), first(c.violations).c_str());

    // a voxel blocked along the second direction given to B (P5)
    std::vector<std::uint8_t> wrongB = good.labels;
    done = false;
    for (std::size_t i = 0; i < n && !done; ++i)
      if (wrongB[i] == 1 && p.blockedSecond[i]) {
        wrongB[i] = 2;
        done = true;
      }
    QVERIFY(done);
    QVERIFY2(mentions(checkOrderedPartition(p, wrongB).violations, "P5"), "P5 not reported");

    // a voxel blocked along the first direction given to A (P4)
    std::vector<std::uint8_t> wrongA = good.labels;
    done = false;
    for (std::size_t i = 0; i < n && !done; ++i)
      if (wrongA[i] == 2 && p.blockedFirst[i]) {
        wrongA[i] = 1;
        done = true;
      }
    QVERIFY(done);
    QVERIFY2(mentions(checkOrderedPartition(p, wrongA).violations, "P4"), "P4 (blocked) not reported");

    // a voxel in neither half
    std::vector<std::uint8_t> missing = good.labels;
    for (std::size_t i = 0; i < n; ++i)
      if (missing[i] == 1) {
        missing[i] = 0;
        break;
      }
    QVERIFY2(mentions(checkOrderedPartition(p, missing).violations, "neither half"), "an unlabelled voxel was not seen");
  }

  void whenNothingIsTrappedAndStillNoTwoBodyPartitionExistsTheSearchSaysWhy() {
    // Built from masks, to test the logic of the search alone. A 6 x 5 slab, the first direction +x, the second +y. Product voxels at (3,1) and (3,3) put the mold behind them (x <= 2 in
    // rows 1 and 3) in B; the voxels of row 2 with x <= 2 cannot be B (blocked along +y); the rest of row 2 is the whole of its line's last stretch, whose prefix ends at once. Rows 0 and 4 are free
    // lines: B may take them whole. B_max is then two pieces (rows 0-1 and rows 3-4) and B_min has a piece in each.
    OrderedProblem p;
    p.grid.n[0] = 6;
    p.grid.n[1] = 5;
    p.grid.n[2] = 1;
    p.grid.voxel = 1;
    p.axis = 0;
    p.positive = true;
    p.solid.assign(p.grid.count(), 0);
    p.blockedFirst.assign(p.grid.count(), 0);
    p.blockedSecond.assign(p.grid.count(), 0);
    p.solid[p.grid.index(3, 1, 0)] = 1;
    p.solid[p.grid.index(3, 3, 0)] = 1;
    for (int x = 0; x <= 2; ++x) {
      p.blockedFirst[p.grid.index(x, 1, 0)] = 1;
      p.blockedFirst[p.grid.index(x, 3, 0)] = 1;
      p.blockedSecond[p.grid.index(x, 2, 0)] = 1;
    }
    const OrderedResult r = searchOrderedPartition(p);
    qInfo("masks: %s", r.reason.c_str());
    QCOMPARE(r.trapped, std::size_t(0));            // nothing trapped: the pair of directions covers the mold
    QCOMPARE(r.verdict, OrderedVerdict::BNotConnectable);  // and no second half in one piece exists
    QCOMPARE(r.piecesBMin, 2);
    QCOMPARE(r.piecesBMax, 2);
  }
};

QTEST_GUILESS_MAIN(TstMasterOrderedPartition)
#include "tst_master_ordered_partition.moc"
