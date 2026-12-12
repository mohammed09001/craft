// The rebuild of a surface that crosses itself (step 031): how its lattice is chosen from the error budget and the thinnest feature, what it costs in cells before any work is done,
// when a finer lattice is tried and when not, and what comes of synthetic cases across sizes. The deviation it reports is a sample, never a bound.

#include <QtTest>

#include <cmath>
#include <cstdio>
#include <map>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterPreparation.h"
#include "master/MasterTolerances.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

/// A closed box of `n` x `n` squares to a face, vertices shared, with the vertices of the top face within `halfWidth` squares of its centre (one vertex when 0) pushed down by `through` times the height: a connected surface that
/// crosses itself where the spike goes through the bottom.
MeshPayload spikedBox(double sx, double sy, double sz, int n, double through, int halfWidth = 0) {
  MeshPayload m;
  std::map<std::array<int, 3>, std::uint32_t> ids;
  const auto vertex = [&](int i, int j, int k) {
    const auto key = std::array<int, 3>{i, j, k};
    const auto it = ids.find(key);
    if (it != ids.end()) return it->second;
    const std::uint32_t id = static_cast<std::uint32_t>(m.vertexCount());
    double z = sz * k / n;
    if (std::abs(i - n / 2) <= halfWidth && std::abs(j - n / 2) <= halfWidth && k == n) z -= through * sz;
    m.positions.insert(m.positions.end(), {sx * i / n, sy * j / n, z});
    ids[key] = id;
    return id;
  };
  const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
  };
  for (int a = 0; a < n; ++a)
    for (int b = 0; b < n; ++b) {
      quad(vertex(a, b, 0), vertex(a, b + 1, 0), vertex(a + 1, b + 1, 0), vertex(a + 1, b, 0));          // bottom, facing down
      quad(vertex(a, b, n), vertex(a + 1, b, n), vertex(a + 1, b + 1, n), vertex(a, b + 1, n));          // top, facing up
      quad(vertex(a, 0, b), vertex(a + 1, 0, b), vertex(a + 1, 0, b + 1), vertex(a, 0, b + 1));          // front
      quad(vertex(a, n, b), vertex(a, n, b + 1), vertex(a + 1, n, b + 1), vertex(a + 1, n, b));          // back
      quad(vertex(0, a, b), vertex(0, a, b + 1), vertex(0, a + 1, b + 1), vertex(0, a + 1, b));          // left
      quad(vertex(n, a, b), vertex(n, a + 1, b), vertex(n, a + 1, b + 1), vertex(n, a, b + 1));          // right
    }
  return m;
}

}  // namespace

class TstMasterRepair : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void theLatticeFollowsTheBudgetTheThinnestFeatureTheFloorAndTheCap() {
    const auto cube = [](double side) { return Bounds3{{0, 0, 0}, {side, side, side}}; };
    const auto budgetFor = [](double longest) { return std::max(kRepairBudgetFloorMm, kRepairBudgetShareOfLongestSide * longest); };
    // A small model: the budget asks for cells finer than the floor, it gets the floor, and that is affordable.
    const RepairLattice small = chooseRepairLattice(cube(12), budgetFor(12), 0);
    QCOMPARE(small.edgeMm, kRepairLatticeFloorMm);
    QVERIFY(small.meetsBudget);
    QVERIFY(small.note.find("floor") != std::string::npos);
    QCOMPARE(small.cells, latticeCells(cube(12), small.edgeMm));
    // A model of 60 mm and larger would ask for a lattice of tens of millions of cells (0.6 of its budget is 0.18 mm and more across): the cap binds, the same number of cells at every
    // size, an edge in proportion to the model, and the answer says that the budget is not what set it.
    double relative = 0;
    for (const double side : {60.0, 180.0, 540.0, 1620.0}) {
      const RepairLattice big = chooseRepairLattice(cube(side), budgetFor(side), 0);
      QVERIFY2(!big.meetsBudget, qPrintable(QString::number(side)));
      QVERIFY(big.cells <= kRepairLatticeMaxCells && big.cells > 0.9 * kRepairLatticeMaxCells);
      QVERIFY(big.note.find("cap") != std::string::npos);
      if (relative == 0) relative = big.edgeMm / side;
      QVERIFY2(std::fabs(big.edgeMm / side - relative) < 0.02 * relative, qPrintable(QString::number(side)));  // scale-invariant
    }
    // The thinnest feature asks for a finer edge (half of it) where that is finer than the budget's: in a model small enough to afford it.
    const RepairLattice thin = chooseRepairLattice(cube(30), 1.0, 0.8);
    QCOMPARE(thin.edgeMm, 0.4);  // half of 0.8: finer than the budget's 0.6, above the floor of 0.3
    QVERIFY(thin.note.find("thinnest feature") != std::string::npos);
    const RepairLattice wall = chooseRepairLattice(cube(20), 5.0, 1.0);
    QCOMPARE(wall.edgeMm, 0.5);
    QVERIFY(wall.note.find("thinnest feature") != std::string::npos);
    // A bound given to the cap: a lattice that the cap does not allow is given the finest edge the cap does.
    const RepairLattice tight = chooseRepairLattice(cube(20), 0.2, 0, 1000);
    QVERIFY(!tight.meetsBudget);
    QVERIFY(tight.cells <= 1000);
    // The cell count is the grid the rebuild makes: two cells wider on every side.
    QCOMPARE(latticeCells({{0, 0, 0}, {10, 10, 10}}, 1.0), std::pow(std::ceil(14.0 + 1), 3));
  }

  MasterMoldOutcome planWithBudget(const MeshPayload& mesh, const std::string& name, double share, double floorMm) {
    MasterSeedSnapshot seed = seedFor(mesh, name);
    seed.processProfile.repairBudgetShareOfLongestSide = share;
    seed.processProfile.repairBudgetFloorMm = floorMm;
    return planTwoPartMasters(*engine_, seed, seed.processProfile);
  }

  void aShallowCrossingIsRefusedAtTheDefaultBudgetBecauseTheLatticeItselfMissesItAtEverySize() {
    // A patch of the top pushed 0.6 per cent of the model's size through the bottom: nothing but a hair of the shape is in question, and still a rebuilt skin is refused at 20, 60 and 180 mm:
    // a lattice rounds the box's sharp edges by about one cell, and the budget (0.5 per cent of the longest side, never under 0.2 mm) is less than a cell wherever the cell cap or the floor
    // fixes the cell. The refusal says that.
    for (const double side : {20.0, 60.0, 180.0}) {
      const MasterMoldOutcome o = planWithBudget(spikedBox(side, side, 0.6 * side, 8, 1.006, 1), "shallow " + std::to_string(side), 0.005, 0.2);
      QVERIFY2(!o.success(), (std::to_string(side) + " mm").c_str());
      QCOMPARE(o.failure->subcode, std::string("repair_refused"));
      const std::string& text = o.failure->message;
      QVERIFY2(text.find("deviates from it by") != std::string::npos && text.find("sampled, budget") != std::string::npos, text.c_str());
      QVERIFY2(text.find("rounds a sharp edge by about one cell") != std::string::npos, text.c_str());
      QVERIFY2(text.find("maximum") == std::string::npos && text.find("certified") == std::string::npos, text.c_str());
    }
  }

  void aShallowCrossingIsRebuiltAtEverySizeWhenTheBudgetIsThreePerCent() {
    // The same three models with a budget of 3 per cent of the longest side (a policy, set in the profile): the lattice is chosen from that budget and counted before it is used, the rebuild is
    // within the budget (the model gets past the repair, whatever the planner then makes of a rebuilt surface), and the plan or the refusal says how it was made: the deviation was sampled.
    for (const double side : {20.0, 60.0, 180.0}) {
      const MasterMoldOutcome o = planWithBudget(spikedBox(side, side, 0.6 * side, 8, 1.006, 1), "shallow " + std::to_string(side), 0.03, 0.5);
      QVERIFY2(o.success() || o.code != MasterOutcomeCode::InvalidInput, (std::to_string(side) + " mm: " + describe(o)).c_str());
      std::vector<std::string> lines = o.success() ? o.plan->searchLog : o.failure->diagnostics;
      std::string lattice, deviates;
      for (const std::string& raw : lines) {
        const std::string line = raw.rfind("search: ", 0) == 0 ? raw.substr(8) : raw;
        if (line.rfind("surface rebuild lattice:", 0) == 0) lattice = line;
        if (line.rfind("surface rebuild ", 0) == 0 && line.find("deviates") != std::string::npos) deviates = line;
      }
      QVERIFY2(!lattice.empty() && lattice.find("cells") != std::string::npos && lattice.find("from the error budget") != std::string::npos, (std::to_string(side) + " mm: '" + lattice + "'").c_str());
      QVERIFY2(!deviates.empty(), (std::to_string(side) + " mm: no deviation in the log").c_str());
      if (o.success()) {
        bool sampled = false;
        for (const std::string& w : o.plan->warnings) sampled = sampled || (w.find("rebuilt") != std::string::npos && w.find("sampled") != std::string::npos && w.find("budget") != std::string::npos);
        QVERIFY2(sampled, (std::to_string(side) + " mm: the plan does not say that its rebuild was sampled, against a budget").c_str());
      }
      // The error model behind the rule: on a box a lattice rounds the sharp edges by 0.79 of a cell at every size, so the deviation is in proportion to the cell and the cells are the same
      // number whatever the size (a model ten times the size gets cells ten times as large and 145,119 of them).
      double edge = 0, deviation = 0;
      QVERIFY(std::sscanf(lattice.c_str(), "surface rebuild lattice: cell edge %lf", &edge) == 1);
      QVERIFY(std::sscanf(deviates.c_str() + deviates.find("across deviates") + 16, "%lf", &deviation) == 1);
      QVERIFY2(deviation > 0.5 * edge && deviation < 1.1 * edge, qPrintable(QString("deviation %1 against edge %2").arg(deviation).arg(edge)));
      QVERIFY2(lattice.find("145119 cells") != std::string::npos, lattice.c_str());
      qInfo("%.0f mm: %s | %s | %s", side, o.success() ? "planned" : describe(o).substr(0, 40).c_str(), lattice.substr(0, 150).c_str(), deviates.substr(0, 150).c_str());
    }
  }

  void aDeepCrossingIsRefusedAtTheDefaultBudgetWithTheFiguresAtEverySize() {
    // The same patch pushed 1.5 heights through: at the default budget it is refused at every size, with the deviation and the budget said, and never as a maximum or as certified.
    for (const double side : {20.0, 60.0, 180.0}) {
      const MasterMoldOutcome o = planWithBudget(spikedBox(side, side, 0.6 * side, 8, 1.5, 1), "deep " + std::to_string(side), 0.005, 0.2);
      QVERIFY2(!o.success(), (std::to_string(side) + " mm: a deep crossing was planned").c_str());
      QCOMPARE(o.code, MasterOutcomeCode::InvalidInput);
      QCOMPARE(o.failure->subcode, std::string("repair_refused"));
      const std::string& text = o.failure->message;
      QVERIFY2(text.find("deviates from it by") != std::string::npos && text.find("budget") != std::string::npos, text.c_str());
      QVERIFY2(text.find("maximum") == std::string::npos && text.find("certified") == std::string::npos, text.c_str());
    }
  }
};

QTEST_APPLESS_MAIN(TstMasterRepair)
#include "tst_master_repair.moc"
