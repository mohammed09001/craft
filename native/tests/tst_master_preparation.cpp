// The preparation pipeline's controls (step 032): labelled valid and invalid meshes, at several sizes, turned and moved, through the preflight (and the repairs the planner makes before it), with
// the false rejects and false accepts counted and the time taken. The labels come from how each mesh was made, never from what the preflight says.

#include <QtTest>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "geometry/GeometryTolerance.h"
#include "master/MasterPlanning.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

/// What a mesh is, from how it was made. Undecidable: a valid mesh whose surfaces rest on each other, or lie within the coordinates' resolution of each other, in a model so small for the
/// resolution of its coordinates (fewer than four thousand resolutions across) that a touch cannot be told from a crossing; it must not be accepted as verified.
enum class Truth { Valid, Invalid, ValidButTouching };

struct Control {
  std::string name;
  MeshPayload mesh;
  Truth truth;
  std::string why;  // for an invalid one: what is wrong with it, from how it was made
  double gapMm = 1e30;  // the nearest two separate bodies of it come to each other, when there are two
};

std::vector<float> narrow(const MeshPayload& m) { return std::vector<float>(m.positions.begin(), m.positions.end()); }

MeshPayload joined(const MeshPayload& a, const MeshPayload& b) {
  MeshPayload m = a;
  const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
  m.positions.insert(m.positions.end(), b.positions.begin(), b.positions.end());
  for (const std::uint32_t i : b.indices) m.indices.push_back(i + base);
  return m;
}

void moveBy(MeshPayload& m, double x, double y, double z) {
  for (std::size_t i = 0; i < m.vertexCount(); ++i) {
    m.positions[3 * i] += x;
    m.positions[3 * i + 1] += y;
    m.positions[3 * i + 2] += z;
  }
}

}  // namespace

class TstMasterPreparation : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  std::vector<Control> controls(double size, bool turned, double away) {
    std::vector<Control> list;
    double gapMm = 1e30;
    const auto add = [&](const std::string& name, MeshPayload mesh, Truth truth, const std::string& why = "") {
      if (turned) rotate(mesh, 1, 2, 3, 47);
      moveBy(mesh, away, -0.5 * away, 0.25 * away);
      list.push_back({name, std::move(mesh), truth, why, gapMm});
    };
    const auto sized = [&](MeshPayload m) {
      scale(m, size, size, size);
      return m;
    };
    const MeshPayload unitBox = box(1, 1, 1), ball = sphere(0.5, 16, 32), ring = torus(0.4, 0.15, 32, 16), tube = cylinder(0.3, 1, 32);
    // valid solids
    add("box", sized(unitBox), Truth::Valid);
    add("sphere", sized(ball), Truth::Valid);
    add("torus", sized(ring), Truth::Valid);
    add("cylinder", sized(tube), Truth::Valid);
    {
      // an L: two boxes united
      const SolidPtr l = engine_->unionOf({engine_->box({{0, 0, 0}, {1, 0.4, 0.4}}), engine_->box({{0, 0, 0}, {0.4, 1, 0.4}})});
      add("L bracket", sized(engine_->meshFromSolid(l, {}, "L")), Truth::Valid);
      // a box with a cavity inside (two nested shells, the inner one facing in)
      const SolidPtr hollow = engine_->subtract(engine_->box({{0, 0, 0}, {1, 1, 1}}), engine_->box({{0.3, 0.3, 0.3}, {0.7, 0.7, 0.7}}));
      add("box with a closed cavity", sized(engine_->meshFromSolid(hollow, {}, "hollow")), Truth::Valid);
      // a thin-walled box: walls of 2 per cent of its size
      const SolidPtr thin = engine_->subtract(engine_->box({{0, 0, 0}, {1, 1, 1}}), engine_->box({{0.02, 0.02, 0.02}, {1, 0.98, 0.98}}));
      add("thin-walled open-ended box", sized(engine_->meshFromSolid(thin, {}, "thin")), Truth::Valid);
      // a tiny feature: a bump 1 per cent of the size across
      const SolidPtr bump = engine_->unionOf({engine_->box({{0, 0, 0}, {1, 1, 1}}), engine_->cylinder(0.005, 0.01, 12, {0, 0, 1}, {0.5, 0.5, 1.0})});
      add("box with a tiny bump", sized(engine_->meshFromSolid(bump, {}, "bump")), Truth::Valid);
      // two separate bodies (multiple shells), apart
      MeshPayload apart = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < apart.vertexCount(); ++i) apart.positions[3 * i] += 2.0;
      add("two boxes apart", sized(apart), Truth::Valid);
      // two separate bodies a hair apart (near touch): 0.5 per cent of their size
      MeshPayload near = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < near.vertexCount(); ++i) near.positions[3 * i] += 1.005;
      gapMm = 0.005 * size;
      add("two boxes 0.5 % apart", sized(near), Truth::Valid);
      MeshPayload nearer = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < nearer.vertexCount(); ++i) nearer.positions[3 * i] += 1.0005;
      gapMm = 0.0005 * size;
      add("two boxes 0.05 % apart", sized(nearer), Truth::ValidButTouching);
      gapMm = 1e30;
    }
    // invalid meshes, each made from a valid one by one defect
    const auto defect = [&](const std::string& name, const std::string& why, const std::function<void(MeshPayload&)>& apply) {
      MeshPayload m = sized(ball);
      apply(m);
      add(name, std::move(m), Truth::Invalid, why);
    };
    defect("sphere with a hole", "one triangle missing: an open boundary", [](MeshPayload& m) { m.indices.erase(m.indices.begin() + 3 * 40, m.indices.begin() + 3 * 41); });
    defect("sphere with a flipped triangle", "one triangle wound the wrong way", [](MeshPayload& m) { std::swap(m.indices[3 * 40 + 1], m.indices[3 * 40 + 2]); });
    defect("sphere inside out", "every triangle wound the wrong way", [](MeshPayload& m) {
      for (std::size_t t = 0; t < m.triangleCount(); ++t) std::swap(m.indices[3 * t + 1], m.indices[3 * t + 2]);
    });
    defect("sphere with a doubled triangle", "one triangle twice", [](MeshPayload& m) { m.indices.insert(m.indices.end(), m.indices.begin() + 3 * 40, m.indices.begin() + 3 * 41); });
    defect("sphere with a fin", "a triangle standing on an edge: three triangles on it", [](MeshPayload& m) {
      const std::uint32_t a = m.indices[3 * 40], b = m.indices[3 * 40 + 1], extra = static_cast<std::uint32_t>(m.vertexCount());
      m.positions.insert(m.positions.end(), {m.positions[3 * a] * 1.5, m.positions[3 * a + 1] * 1.5, m.positions[3 * a + 2] * 1.5});
      m.indices.insert(m.indices.end(), {a, b, extra});
    });
    defect("sphere with a point pushed through", "one vertex moved through the opposite side: the surface crosses itself", [](MeshPayload& m) {
      std::size_t top = 0;
      for (std::size_t i = 0; i < m.vertexCount(); ++i)
        if (m.positions[3 * i + 2] > m.positions[3 * top + 2]) top = i;
      m.positions[3 * top + 2] *= -1.6;
    });
    defect("sphere with a NaN", "a coordinate that is not a number", [](MeshPayload& m) { m.positions[3 * 7 + 1] = std::nan(""); });
    {
      MeshPayload overlap = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < overlap.vertexCount(); ++i) overlap.positions[3 * i] += 0.5;
      add("two boxes overlapping", sized(overlap), Truth::Invalid, "two closed bodies that overlap: the surface crosses itself");
    }
    {
      MeshPayload through = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < through.vertexCount(); ++i) {
        through.positions[3 * i] = 0.35 + 0.3 * through.positions[3 * i];
        through.positions[3 * i + 1] = 0.35 + 0.3 * through.positions[3 * i + 1];
        through.positions[3 * i + 2] = -0.5 + 2.0 * through.positions[3 * i + 2];
      }
      add("a post through a box", sized(through), Truth::Invalid, "a box through another's faces: the surfaces cross");
    }
    return list;
  }

 private slots:
  void everyControlIsJudgedAsItWasMade() {
    int valid = 0, invalid = 0, falseRejects = 0, falseAccepts = 0, undecidable = 0;
    double slowest = 0, total = 0;
    std::vector<std::string> misjudged;
    for (const double size : {0.5, 20.0, 400.0})
      for (const bool turned : {false, true})
        for (const double away : {0.0, 1500.0}) {
          for (const Control& c : controls(size, turned, away)) {
            const std::vector<float> pos = narrow(c.mesh);
            const auto t0 = std::chrono::steady_clock::now();
            std::string status, issues;
            try {
              const MeshPreflightResult r = runMeshPreflight(pos, c.mesh.indices);
              status = r.status;
              for (const MeshPreflightIssue& i : r.issues) issues += (issues.empty() ? "" : ",") + i.code + "/" + i.severity;
              if (c.truth == Truth::Invalid && (status == "valid" || status == "repairable-warning")) for (const MeshPreflightIssue& i : r.issues) qInfo("   DETAIL %s: %s (count %d)", c.name.c_str(), i.message.substr(0, 300).c_str(), i.count);
            } catch (const std::exception& e) {
              status = "threw";
              issues = e.what();
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            slowest = std::max(slowest, ms);
            total += ms;
            const bool accepted = status == "valid" || status == "repairable-warning";
            // The regime in which a touch cannot be told from a crossing: the coordinates' resolution (four float32 steps at the largest coordinate) times four thousand is the model's size.
            double largest = 0, lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
            for (std::size_t v = 0; v < c.mesh.vertexCount(); ++v)
              for (std::size_t a = 0; a < 3; ++a) {
                const double x = c.mesh.positions[3 * v + a];
                largest = std::max(largest, std::fabs(x));
                lo[a] = std::min(lo[a], x);
                hi[a] = std::max(hi[a], x);
              }
            const double resolution = 4 * float32Ulp(largest), extent = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
            const bool coarse = 4000 * resolution > extent;
            if (c.truth == Truth::ValidButTouching && !(coarse || c.gapMm < 4 * resolution)) {
              // within the resolution of its input a near touch is still judged: a valid mesh
              ++valid;
              if (!accepted) {
                ++falseRejects;
                misjudged.push_back("FALSE REJECT " + c.name + " size " + std::to_string(size) + (turned ? " turned" : "") + " away " + std::to_string(away) + ": " + status + " [" + issues + "]");
              }
              continue;
            }
            if (c.truth == Truth::ValidButTouching) {
              ++undecidable;
              if (accepted && status == "valid") misjudged.push_back("UNVERIFIED ACCEPTED " + c.name + " size " + std::to_string(size) + (turned ? " turned" : "") + " away " + std::to_string(away) + ": " + status + " [" + issues + "]");
              continue;
            }
            if (c.truth == Truth::Valid) {
              ++valid;
              if (!accepted) {
                ++falseRejects;
                misjudged.push_back("FALSE REJECT " + c.name + " size " + std::to_string(size) + (turned ? " turned" : "") + " away " + std::to_string(away) + ": " + status + " [" + issues + "]");
              }
            } else {
              ++invalid;
              if (accepted) {
                ++falseAccepts;
                misjudged.push_back("FALSE ACCEPT " + c.name + " size " + std::to_string(size) + (turned ? " turned" : "") + " away " + std::to_string(away) + ": " + status + " [" + issues + "] (" + c.why + ")");
              }
            }
          }
        }
    for (const std::string& line : misjudged) qInfo("%s", line.c_str());
    qInfo("%d valid controls, %d invalid, %d too coarse to decide; %d false rejects, %d false accepts; %.0f ms in all, slowest %.0f ms", valid, invalid, undecidable, falseRejects, falseAccepts, total, slowest);
    QCOMPARE(falseRejects, 0);
    QCOMPARE(falseAccepts, 0);
    QVERIFY2(slowest < 1000, "a preflight of one of these small meshes took over a second");
  }

  void theRepairsAreMadeWhereTheDefectIsUnambiguousAndRefusedWhereItIsNot() {
    // The planner's side of the pipeline, on meshes made with one defect each, unturned and turned: what it repairs on private geometry (and says so), what it refuses and why, and that a
    // coordinate that is not a number never gets as far as a plan. Planning takes seconds, so one size.
    struct Row {
      std::string name;
      MeshPayload mesh;
      std::string repaired;  // text a repaired success must carry in its warnings; "" for a refusal
      std::string subcode;   // for a refusal
      bool turnedToo = true;
    };
    const MeshPayload ball = sphere(10, 16, 32), unitBox = box(20, 20, 20);
    std::vector<Row> rows;
    {
      MeshPayload m = ball;
      std::swap(m.indices[3 * 40 + 1], m.indices[3 * 40 + 2]);
      rows.push_back({"a triangle wound the wrong way", m, "turned inward", ""});
      m = ball;
      m.indices.insert(m.indices.end(), m.indices.begin() + 3 * 40, m.indices.begin() + 3 * 41);
      rows.push_back({"a triangle twice", m, "duplicate face", ""});
      m = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < m.vertexCount(); ++i) m.positions[3 * i] += 10;
      rows.push_back({"two boxes overlapping", m, "merged by a Boolean union", ""});
      m = joined(unitBox, unitBox);
      for (std::size_t i = unitBox.vertexCount(); i < m.vertexCount(); ++i) {
        m.positions[3 * i] = 5 + 0.5 * m.positions[3 * i];
        m.positions[3 * i + 1] = 5 + 0.5 * m.positions[3 * i + 1];
        m.positions[3 * i + 2] += 20;
      }
      // Turned, the union of faces that lie on each other leaves slivers that the float32 mesh cannot hold: a known limit, refused (never accepted as it is).
      rows.push_back({"a post resting on a box (faces on each other)", m, "merged by a Boolean union", "", false});
      m = ball;
      for (std::size_t t = 0; t < m.triangleCount(); ++t) std::swap(m.indices[3 * t + 1], m.indices[3 * t + 2]);
      rows.push_back({"every triangle wound the wrong way", m, "", "unrepairable"});
      m = ball;
      m.indices.erase(m.indices.begin() + 3 * 40, m.indices.begin() + 3 * 41);
      rows.push_back({"a triangle missing", m, "", "unrepairable"});
      m = ball;
      const std::uint32_t a = m.indices[3 * 40], b = m.indices[3 * 40 + 1], extra = static_cast<std::uint32_t>(m.vertexCount());
      m.positions.insert(m.positions.end(), {m.positions[3 * a] * 1.5, m.positions[3 * a + 1] * 1.5, m.positions[3 * a + 2] * 1.5});
      m.indices.insert(m.indices.end(), {a, b, extra});
      rows.push_back({"a fin on an edge", m, "", "unrepairable"});
    }
    int repaired = 0, refused = 0;
    for (const Row& row : rows)
      for (const bool turned : {false, true}) {
        MeshPayload m = row.mesh;
        if (turned) rotate(m, 1, 2, 3, 47);
        const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, row.name));
        const std::string label = row.name + (turned ? " (turned)" : "");
        if (!row.repaired.empty() && !(turned && !row.turnedToo)) {
          QVERIFY2(o.success(), (label + ": " + describe(o)).c_str());
          bool said = false;
          for (const std::string& w : o.plan->warnings) said = said || w.find(row.repaired) != std::string::npos;
          QVERIFY2(said, (label + ": the plan does not say what was repaired").c_str());
          ++repaired;
        } else {
          QVERIFY2(!o.success(), (label + ": accepted").c_str());
          QCOMPARE(o.code, MasterOutcomeCode::InvalidInput);
          if (!row.subcode.empty()) QCOMPARE(o.failure->subcode, row.subcode);
          ++refused;
        }
      }
    // A coordinate that is not a number is refused before there is a seed at all.
    MeshPayload nan = ball;
    nan.positions[3 * 7 + 1] = std::nan("");
    bool refusedAtTheDoor = false;
    try {
      (void)seedFor(nan, "nan");
    } catch (const std::invalid_argument&) {
      refusedAtTheDoor = true;
    }
    QVERIFY(refusedAtTheDoor);
    qInfo("repairs: %d meshes repaired and said so, %d refused with their reason, a NaN refused at the door", repaired, refused);
  }
};

QTEST_APPLESS_MAIN(TstMasterPreparation)
#include "tst_master_preparation.moc"
