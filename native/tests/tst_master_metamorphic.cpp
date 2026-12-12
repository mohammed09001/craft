// Metamorphic controls for the Master Mold planner (step 028): the same shape moved, turned and resized must be planned the same way. Where the plan is a success it must
// pass the independent check, and a small feature of the shape must be in what the pieces reproduce.
//
// What "the same way" means. A rigid motion (a translation, a rotation) changes nothing about what can be moulded: the outcome (a success, or a refusal and its kind) must be the
// same, and for a translation the volumes of the working pieces must be the same to the precision the coordinates have (a turned shape may be released along another axis). A change of size is not a rigid motion: the process parameters (a wall of 4 mm, a
// key of fixed size) do not scale with it, so only the verdict is compared, within the sizes at which a shape stays a mold-making problem of the same kind (0.5 to 2 times).

#include <QtTest>

#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Shape {
  std::string name;
  MeshPayload mesh;
};

std::vector<Shape> shapes() {
  std::vector<Shape> list;
  list.push_back({"box", box(30, 20, 40)});
  list.push_back({"sphere", sphere(25, 24, 48)});
  list.push_back({"cylinder", cylinder(15, 40, 48)});
  list.push_back({"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)});
  list.push_back({"frustum", frustum(18, 9, 30, 48)});
  list.push_back({"wavy plate", wavyPlate(20, 24, 4, 6, 3)});
  return list;
}

std::string verdict(const MasterMoldOutcome& o) {
  if (o.success()) return "success";
  return std::string(masterOutcomeCodeName(o.code)) + "/" + o.failure->subcode;
}

double totalHalfVolume(const MasterMoldOutcome& o) {
  double sum = 0;
  for (const auto& h : o.plan->halves) sum += h.facts.volumeMm3;
  return sum;
}

}  // namespace

class TstMasterMetamorphic : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> single_ = createManifoldMeshEngine();
  std::unique_ptr<IMeshGeometryEngine> double_ = single_->makePreciseTwin();
  // The engine the planner is given; CRAFT_METAMORPHIC_ENGINE=double runs the same controls on the double-precision twin (an experiment, see the report).
  IMeshGeometryEngine* engineUnderTest() { return std::getenv("CRAFT_METAMORPHIC_ENGINE") ? double_.get() : single_.get(); }

 private slots:
  void aRigidMotionOfAShapeChangesNeitherTheVerdictNorTheVolumesOfItsPieces() {
    struct Motion {
      const char* name;
      double rx, ry, rz, degrees;
      double tx, ty, tz;
    };
    const Motion motions[] = {{"translated 2.5 m", 0, 0, 1, 0, 2500, -1700, 900}, {"turned", 1, 2, 3, 47, 0, 0, 0}, {"turned and 1.2 m away", -2, 1, 0.5, 118, -1200, 300, 800}};
    for (const Shape& shape : shapes()) {
      const MasterMoldOutcome base = planTwoPartMasters(*engineUnderTest(), seedFor(shape.mesh, shape.name));
      qInfo("%-12s as made: %s", shape.name.c_str(), verdict(base).c_str());
      if (base.success()) QVERIFY2(independentCheck(*single_, shape.mesh, base).empty(), shape.name.c_str());
      for (const Motion& m : motions) {
        MeshPayload moved = shape.mesh;
        if (m.degrees != 0) rotate(moved, m.rx, m.ry, m.rz, m.degrees);
        for (std::size_t i = 0; i < moved.vertexCount(); ++i) {
          moved.positions[3 * i] += m.tx;
          moved.positions[3 * i + 1] += m.ty;
          moved.positions[3 * i + 2] += m.tz;
        }
        const MasterMoldOutcome o = planTwoPartMasters(*engineUnderTest(), seedFor(moved, shape.name + " " + m.name));
        qInfo("%-12s %-22s %s", shape.name.c_str(), m.name, verdict(o).c_str());
        QVERIFY2(verdict(o) == verdict(base), (shape.name + " " + m.name + ": " + verdict(o) + " against " + verdict(base) + " | " + describe(o)).c_str());
        if (!o.success()) continue;
        QVERIFY2(independentCheck(*single_, moved, o).empty(), (shape.name + " " + m.name + " fails the independent check").c_str());
        if (m.degrees == 0) {  // a pure translation: the same shape to the rounding of the coordinates, so pieces of the same size (the seam may sit at another equally good height: 5 %)
          const double a = totalHalfVolume(base), b = totalHalfVolume(o);
          QVERIFY2(std::fabs(a - b) <= 5e-2 * a, (shape.name + " " + m.name + ": pieces hold " + std::to_string(b) + " mm^3 against " + std::to_string(a)).c_str());
        }
      }
    }
  }

  void aShapeAtHalfAndDoubleSizeIsPlannedAsTheSameKindOfProblem() {
    for (const Shape& shape : shapes()) {
      const MasterMoldOutcome base = planTwoPartMasters(*engineUnderTest(), seedFor(shape.mesh, shape.name));
      for (const double factor : {0.5, 2.0}) {
        MeshPayload sized = shape.mesh;
        scale(sized, factor, factor, factor);
        const MasterMoldOutcome o = planTwoPartMasters(*engineUnderTest(), seedFor(sized, shape.name + " x" + std::to_string(factor)));
        qInfo("%-12s x%-4.1f %s (as made: %s)", shape.name.c_str(), factor, verdict(o).c_str(), verdict(base).c_str());
        QVERIFY2(verdict(o) == verdict(base), (shape.name + " x" + std::to_string(factor) + ": " + verdict(o) + " against " + verdict(base) + " | " + describe(o)).c_str());
        if (o.success()) QVERIFY2(independentCheck(*single_, sized, o).empty(), (shape.name + " x" + std::to_string(factor) + " fails the independent check").c_str());
      }
    }
  }

  void aSmallPinAndAHoleSurviveEveryMotionAndSize() {
    // No lost small features: a plate with a pin 1.2 mm across and 0.8 mm high and a blind hole of the same width and 1.5 mm deep. Wherever the plate is put (turned, far away, half and double size) the pieces must leave the pin's place to the product and fill the hole (the mold has a plug there): probed with small boxes at the middle of each, moved with the plate.
    SolidPtr plate = single_->box({{-15, -15, 0}, {15, 15, 6}});
    plate = single_->unionOf({plate, single_->cylinder(0.6, 0.8, 24, {0, 0, 1}, {6, 6, 6})});
    plate = single_->subtract(plate, single_->cylinder(0.6, 1.5, 24, {0, 0, 1}, {-6, -6, 4.5}));
    const MeshPayload mesh = single_->meshFromSolid(plate, {}, "plate with pin and hole");
    struct Case {
      const char* name;
      double factor;
      double rx, ry, rz, degrees;
      double tx, ty, tz;
    };
    const Case cases[] = {{"as made", 1, 0, 0, 1, 0, 0, 0, 0},
                          {"1.2 m away", 1, 0, 0, 1, 0, -1200, 300, 800},
                          {"turned", 1, 1, 2, 3, 47, 0, 0, 0},
                          {"turned, 100 mm away", 1, -2, 1, 0.5, 118, -100, 30, 80},
                          {"turned, 300 mm away", 1, -2, 1, 0.5, 118, -300, 100, 200},
                          {"turned, 600 mm away", 1, -2, 1, 0.5, 118, -600, 100, 300},
                          {"turned, 1.2 m away", 1, -2, 1, 0.5, 118, -1200, 300, 800},
                          {"double size", 2, 0, 0, 1, 0, 0, 0, 0},
                          {"half size", 0.5, 0, 0, 1, 0, 0, 0, 0}};
    for (const Case& c : cases) {
      MeshPayload moved = mesh;
      MeshPayload probes;  // the middle of the pin, the middle of the hole's space, and a point inside the plate
      probes.positions = {6, 6, 6.4, -6, -6, 5.2, 0, 0, 3};
      for (MeshPayload* m : {&moved, &probes}) {
        scale(*m, c.factor, c.factor, c.factor);
        if (c.degrees != 0) rotate(*m, c.rx, c.ry, c.rz, c.degrees);
        for (std::size_t i = 0; i < m->vertexCount(); ++i) {
          m->positions[3 * i] += c.tx;
          m->positions[3 * i + 1] += c.ty;
          m->positions[3 * i + 2] += c.tz;
        }
      }
      const MasterMoldOutcome o = planTwoPartMasters(*engineUnderTest(), seedFor(moved, std::string("plate ") + c.name));
      qInfo("plate with a pin and a hole, %-20s %s", c.name, verdict(o).c_str());
      QVERIFY2(o.success(), (std::string(c.name) + ": " + describe(o)).c_str());
      QVERIFY2(independentCheck(*single_, moved, o).empty(), c.name);
      std::vector<SolidPtr> pieces;
      for (const auto& h : o.plan->halves) pieces.push_back(single_->solidFromMesh(h.mesh, 5e-7, "piece"));
      const double half = 0.1 * c.factor;  // a probe box 0.2 mm across at the plate's own size
      const auto inPieces = [&](std::size_t probe) {
        const double x = probes.positions[3 * probe], y = probes.positions[3 * probe + 1], z = probes.positions[3 * probe + 2];
        // a box around the point, in the frame the plate is in now: a turned plate needs the probe turned too, so a tiny sphere (round) stands in for a box
        const SolidPtr dot = single_->sphere(half, 16, {x, y, z});
        double sum = 0;
        for (const SolidPtr& piece : pieces) {
          const SolidPtr both = single_->intersect(piece, dot);
          sum += both->isEmpty() ? 0.0 : both->volume();
        }
        return sum / dot->volume();
      };
      QVERIFY2(inPieces(0) < 0.02, (std::string(c.name) + ": the pin's place is taken by a piece: " + std::to_string(inPieces(0))).c_str());  // the product is there
      QVERIFY2(inPieces(1) > 0.9, (std::string(c.name) + ": the hole is not filled: " + std::to_string(inPieces(1))).c_str());                   // the mold's plug is
      QVERIFY2(inPieces(2) < 0.02, (std::string(c.name) + ": inside the plate: " + std::to_string(inPieces(2))).c_str());
    }
  }
};

QTEST_APPLESS_MAIN(TstMasterMetamorphic)
#include "tst_master_metamorphic.moc"
