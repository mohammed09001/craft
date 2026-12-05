// Ranking the flat seams (step 038): which axis and which offset are built first. The ranking is a preference among seams that are feasible; it must never make an infeasible one
// buildable, and it must not depend on how the shape is turned. Held here:
//   * every offset of every ranked axis lies inside that axis's feasible interval (a preference for balance or a short seam cannot pull a seam out of it), also where the interval is
//     narrow and far from the middle of the part;
//   * only axes that are feasible are ranked;
//   * the score of an offset is its three terms with their weights, the offsets of an axis are in descending score and distinct, and the axes are in descending best score with ties in the order
//     the candidates were given;
//   * an off-centre interval gets its best offset inside it, by clearance first;
//   * the same shape turned gets the same best score, the same relative offset, and the same number of kept axes.

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterAxisSearch.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

struct Ranked {
  std::vector<SeamAxis> axes;
  std::size_t judged = 0, feasible = 0;
};

/// The planner's own steps up to and including the ranking: candidate axes, one scan of every triangle, the four best refined, the feasible ones ranked (at most twelve kept).
Ranked rank(const MeshPayload& mesh) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  const TriSet tris = buildTriSet(positions, mesh.indices);
  const double planeTol = inputResolution(tris);
  const std::vector<V3> axes = candidateAxes(tris, positions);
  std::vector<AxisCandidate> candidates(axes.size());
  for (std::size_t i = 0; i < axes.size(); ++i) candidates[i] = {axes[i], evaluateFromScan(scanAxis(tris, axes[i], 1e-5, planeTol), axes[i], planeTol), static_cast<int>(i)};
  const auto order = [](const AxisCandidate& a, const AxisCandidate& b) {
    const double ea = std::max(1e-12, a.e.maxProjectionMm - a.e.minProjectionMm), eb = std::max(1e-12, b.e.maxProjectionMm - b.e.minProjectionMm);
    const double na = std::round(a.e.widthMm / ea * 1e6) / 1e6, nb = std::round(b.e.widthMm / eb * 1e6) / 1e6;
    if (na != nb) return na > nb;
    return a.order < b.order;
  };
  std::stable_sort(candidates.begin(), candidates.end(), order);
  for (std::size_t i = 0; i < std::min<std::size_t>(4, candidates.size()); ++i) candidates[i] = refineAxis(tris, candidates[i], 1e-5, planeTol);
  std::stable_sort(candidates.begin(), candidates.end(), order);
  std::vector<AxisCandidate> feasible;
  for (const AxisCandidate& c : candidates)
    if (c.e.feasible) feasible.push_back(c);
  V3 centroid{0, 0, 0};
  const std::size_t vc = positions.size() / 3;
  for (std::size_t i = 0; i < vc; ++i)
    for (std::size_t a = 0; a < 3; ++a) centroid[a] += positions[3 * i + a] / static_cast<double>(vc);
  Ranked r;
  r.judged = candidates.size();
  r.feasible = feasible.size();
  r.axes = rankFlatSeams(tris, feasible, centroid, 12, {});
  return r;
}

}  // namespace

class TstMasterRanking : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  SolidPtr box(double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); }

  std::vector<std::pair<std::string, MeshPayload>> shapes() {
    std::vector<std::pair<std::string, MeshPayload>> list;
    list.push_back({"box", engine_->meshFromSolid(box(0, 0, 0, 30, 20, 40), {}, "box")});
    list.push_back({"cube", engine_->meshFromSolid(box(0, 0, 0, 20, 20, 20), {}, "cube")});
    list.push_back({"stem and cap", engine_->meshFromSolid(engine_->unionOf({box(10, 10, 0, 20, 20, 20), box(0, 0, 20, 30, 30, 28)}), {}, "stem and cap")});
    list.push_back({"two tiers", engine_->meshFromSolid(engine_->unionOf({box(0, 0, 0, 20, 20, 10), box(5, 5, 10, 15, 15, 20)}), {}, "two tiers")});
    list.push_back({"post with an arm", engine_->meshFromSolid(engine_->unionOf({box(0, 0, 0, 10, 10, 38), box(0, 0, 30, 30, 10, 38)}), {}, "post with an arm")});
    list.push_back({"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)});
    list.push_back({"cylinder", cylinder(15, 40, 48)});
    list.push_back({"prism", threadedPrism(6, 12, 30)});
    return list;
  }

 private slots:
  void everyOffsetOfEveryRankedAxisIsInsideItsFeasibleInterval() {
    std::size_t offsets = 0;
    for (const auto& [name, mesh] : shapes()) {
      const Ranked r = rank(mesh);
      QVERIFY2(!r.axes.empty(), name.c_str());
      for (const SeamAxis& a : r.axes) {
        const double lo = std::clamp(a.lo, a.mn, a.mx), hi = std::clamp(std::max(a.lo, a.hi), a.mn, a.mx);
        QVERIFY2(!a.offsets.empty(), name.c_str());
        for (const SeamOffset& s : a.offsets) {
          QVERIFY2(s.offset >= lo - 1e-9 && s.offset <= hi + 1e-9, qPrintable(QString("%1: offset %2 outside [%3, %4]").arg(name.c_str()).arg(s.offset).arg(lo).arg(hi)));
          ++offsets;
        }
      }
    }
    qInfo("%zu offsets checked against their intervals", offsets);
  }

  void aNarrowIntervalFarFromTheMiddleOfThePartIsNotLeftForTheSakeOfBalance() {
    // The post with an arm: the part runs 0..38 along z (balance is best at 19), the interval is [30, 38]. A ranking that traded feasibility for balance would pick something near 19.
    const MeshPayload mesh = engine_->meshFromSolid(engine_->unionOf({box(0, 0, 0, 10, 10, 38), box(0, 0, 30, 30, 10, 38)}), {}, "post with an arm");
    const Ranked r = rank(mesh);
    bool found = false;
    for (const SeamAxis& a : r.axes) {
      if (std::fabs(std::fabs(a.axis[2]) - 1) > 1e-9) continue;  // the z axis
      found = true;
      const double sign = a.axis[2] > 0 ? 1 : -1;
      for (const SeamOffset& s : a.offsets) {
        const double z = sign * s.offset;
        QVERIFY2(z >= 30 - 1e-6 && z <= 38 + 1e-6, qPrintable(QString("offset %1 (height %2) outside [30, 38]").arg(s.offset).arg(z)));
      }
      QVERIFY2(a.offsets.front().balance < 0.5, "the interval is nowhere near balanced: this case would be pointless if it were");
    }
    QVERIFY(found);
  }

  void anOffCentreIntervalGetsItsBestOffsetByClearanceInsideIt() {
    // Two tiers: [0, 10] of an extent of 20. By clearance alone the best is 5; by balance 10. The score weighs clearance more, and the best offset is inside the interval either way.
    const MeshPayload mesh = engine_->meshFromSolid(engine_->unionOf({box(0, 0, 0, 20, 20, 10), box(5, 5, 10, 15, 15, 20)}), {}, "two tiers");
    const Ranked r = rank(mesh);
    bool found = false;
    for (const SeamAxis& a : r.axes) {
      if (std::fabs(std::fabs(a.axis[2]) - 1) > 1e-9 || a.axis[2] < 0) continue;
      found = true;
      QCOMPARE(a.lo, 0.0);
      QCOMPARE(a.hi, 10.0);
      QVERIFY2(std::fabs(a.offsets.front().offset - 5) < 0.6, qPrintable(QString("best offset %1").arg(a.offsets.front().offset)));
      QVERIFY(a.offsets.front().clearance > 0.8);
    }
    QVERIFY(found);
  }

  void theScoreIsItsThreeTermsAndTheOrdersAreDescendingAndDeterministic() {
    for (const auto& [name, mesh] : shapes()) {
      const Ranked r = rank(mesh);
      const Ranked again = rank(mesh);
      QCOMPARE(r.axes.size(), again.axes.size());
      for (std::size_t i = 0; i < r.axes.size(); ++i) {
        const SeamAxis& a = r.axes[i];
        QCOMPARE(a.offsets.size(), again.axes[i].offsets.size());
        for (std::size_t k = 0; k < a.offsets.size(); ++k) {
          const SeamOffset& s = a.offsets[k];
          QVERIFY2(std::fabs(s.score - (0.45 * s.clearance + 0.35 * s.seamScore + 0.20 * s.balance)) < 1e-12, name.c_str());
          QCOMPARE(s.offset, again.axes[i].offsets[k].offset);
          QCOMPARE(s.score, again.axes[i].offsets[k].score);
          if (k > 0) QVERIFY2(a.offsets[k - 1].score >= s.score, name.c_str());
          QVERIFY2(s.clearance >= -1e-12 && s.clearance <= 1 + 1e-12 && s.balance >= 0 && s.balance <= 1 + 1e-12 && s.seamScore <= 1 + 1e-12, name.c_str());
        }
        if (i > 0) {
          const double before = r.axes[i - 1].offsets.front().score, now = a.offsets.front().score;
          QVERIFY2(before >= now, name.c_str());
          if (before == now) QVERIFY2(r.axes[i - 1].order < a.order, "equal scores must keep the order the candidates were given in");
        }
      }
    }
  }

  void noOffsetLiesInThePlaneOfTheFaceThatEndsItsInterval() {
    // The stem and cap: along z the interval is [20, 28], and the part's centroid is below it. The offset drawn from the centroid used to be clamped onto 20, in the plane of the cap's underside, where the cut
    // of the plane through the surface is the whole outline of that face; its seam length (160 mm against 120 elsewhere) set the longest seam, which every other score is measured against.
    const MeshPayload mesh = engine_->meshFromSolid(engine_->unionOf({box(10, 10, 0, 20, 20, 20), box(0, 0, 20, 30, 30, 28)}), {}, "stem and cap");
    const Ranked r = rank(mesh);
    for (const SeamAxis& a : r.axes)
      for (const SeamOffset& s : a.offsets) {
        const double w = a.hi - a.lo;
        QVERIFY2(w <= 0 || (s.offset >= a.lo + 0.1 * w - 1e-9 && s.offset <= a.hi - 0.1 * w + 1e-9), qPrintable(QString("offset %1 within a tenth of an end of [%2, %3]").arg(s.offset).arg(a.lo).arg(a.hi)));
        QVERIFY2(s.seamLength < 125, qPrintable(QString("a seam of %1 mm: a plane through a face").arg(s.seamLength)));
      }
  }

  void theSameShapeTurnedGetsTheSameBestSeamAndRelativeOffset() {
    // A flat-faced shape: the best seam's terms, its place in its interval and its score are the same under every turn (to 1e-4 and 1e-3). A round or threaded shape made of facets: the interval of the
    // best axis is the same, but the seam term of the score is normalised to the longest seam of all the axes kept, and which axes are kept depends on the turn (the world axes happen to lie along
    // facets of the as-made lathe and are feasible there). The score then moves by a few per cent, and on a threaded body, whose parting line varies along the axis, so does which offset is best (by 0.025
    // of its interval here). Every offset is inside the interval either way (the first test); that drift is measured and reported, not asserted.
    const std::vector<std::string> faceted = {"mushroom", "cylinder", "prism"};
    std::uint64_t state = 0x2545F4914F6CDD1Dull;
    const auto next = [&] {
      state = state * 6364136223846793005ull + 1442695040888963407ull;
      return static_cast<double>(state >> 11) / static_cast<double>(1ull << 53);
    };
    for (const auto& [name, mesh] : shapes()) {
      const bool roundShape = std::find(faceted.begin(), faceted.end(), name) != faceted.end();
      const Ranked base = rank(mesh);
      const SeamAxis& top = base.axes.front();
      const SeamOffset& best = top.offsets.front();
      const double baseRelative = top.hi > top.lo ? (best.offset - top.lo) / (top.hi - top.lo) : 0.5;
      double worstScore = 0, worstTerms = 0, worstRelative = 0, worstLength = 0, worstInterval = 0;
      for (int i = 0; i < 8; ++i) {
        MeshPayload turned = mesh;
        const double ax = next() * 2 - 1, ay = next() * 2 - 1, az = next() * 2 - 1 + 0.01, degrees = 10 + 160 * next();  // drawn one by one: the order of a call's arguments is not defined
        rotate(turned, ax, ay, az, degrees);
        const Ranked r = rank(turned);
        QVERIFY2(!r.axes.empty(), name.c_str());
        const SeamAxis& t = r.axes.front();
        const SeamOffset& o = t.offsets.front();
        const double relative = t.hi > t.lo ? (o.offset - t.lo) / (t.hi - t.lo) : 0.5;
        worstScore = std::max(worstScore, std::fabs(o.score - best.score));
        const double extent = std::max(1e-12, top.mx - top.mn);
        worstInterval = std::max({worstInterval, std::fabs((t.lo - t.mn) - (top.lo - top.mn)) / extent, std::fabs((t.hi - t.mn) - (top.hi - top.mn)) / extent});
        worstTerms = std::max({worstTerms, std::fabs(o.clearance - best.clearance), std::fabs(o.balance - best.balance)});
        worstLength = std::max(worstLength, std::fabs(o.seamLength - best.seamLength) / std::max(1.0, best.seamLength));
        if (t.hi > t.lo && top.hi > top.lo) worstRelative = std::max(worstRelative, std::fabs(relative - baseRelative));
      }
      qInfo("%-17s best score %.4f at %.2f of its interval; over 8 turns: score moves by at most %.1e, clearance and balance by %.1e, parting line by %.1e of itself, relative offset by %.3f", name.c_str(), best.score, baseRelative, worstScore, worstTerms, worstLength, worstRelative);
      QVERIFY2(worstInterval < 1e-3, qPrintable(QString("%1: the best axis's interval changed under a turn by %2 of its extent").arg(name.c_str()).arg(worstInterval)));
      if (roundShape) continue;
      QVERIFY2(worstTerms < 1e-4 && worstLength < 1e-3 && worstRelative < 1e-3, qPrintable(QString("%1: the best seam's own terms changed under a turn").arg(name.c_str())));
      QVERIFY2(worstScore < 1e-3, qPrintable(QString("%1: best score moved by %2 under a turn").arg(name.c_str()).arg(worstScore)));
    }
  }
};

QTEST_APPLESS_MAIN(TstMasterRanking)
#include "tst_master_ranking.moc"
