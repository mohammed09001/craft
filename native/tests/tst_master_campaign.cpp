// A generalization campaign for the Master Mold planner (Repair Master Mold V3, step 095). Skipped unless CRAFT_CAMPAIGN_SEED is set, so it costs nothing in an
// ordinary run. Every shape is drawn from that seed (size, proportions, tessellation, rotation, translation) and labelled by how it was built, not by what the
// planner says. It reports and never asserts: a campaign is run once on a frozen planner, and a failure seen here belongs in the report. A shape used to fix
// something afterwards is no longer held out and moves to the regression tests.
//
//   CRAFT_CAMPAIGN_SEED    16 hex digits (use the first 16 of the commit being measured, so the draw is not chosen)
//   CRAFT_CAMPAIGN_REPORT  CSV to write

#include <QtTest>

#include <chrono>
#include <fstream>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

enum class Label { Feasible, NeedsTwoDirections, Obstructed };

const char* nameOf(Label l) { return l == Label::Feasible ? "feasible by construction" : l == Label::Obstructed ? "obstructed" : "needs two release directions"; }

struct Prng {
  std::uint64_t s;
  double next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return static_cast<double>(s >> 11) / 9007199254740992.0;
  }
  double between(double lo, double hi) { return lo + (hi - lo) * next(); }
};

MeshPayload star(int teeth, double R, double r, double H) {
  MeshPayload m;
  const int n = teeth * 2;
  for (const double z : {0.0, H})
    for (int i = 0; i < n; ++i) {
      const double a = 2 * kPi * i / n, rad = i % 2 == 0 ? R : r;
      m.positions.insert(m.positions.end(), {rad * std::cos(a), rad * std::sin(a), z});
    }
  const std::uint32_t cb = static_cast<std::uint32_t>(m.vertexCount());
  m.positions.insert(m.positions.end(), {0, 0, 0, 0, 0, H});
  const auto at = [&](int ring, int i) { return static_cast<std::uint32_t>(ring * n + (i % n)); };
  for (int i = 0; i < n; ++i) {
    m.indices.insert(m.indices.end(), {at(0, i), at(0, i + 1), at(1, i + 1), at(0, i), at(1, i + 1), at(1, i)});
    m.indices.insert(m.indices.end(), {cb, at(0, i + 1), at(0, i), cb + 1, at(1, i), at(1, i + 1)});
  }
  return m;
}

}  // namespace

class TstMasterCampaign : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload meshOf(const SolidPtr& s) { return engine_->meshFromSolid(s, {}, "campaign"); }

 private slots:
  void campaign() {
    const char* seedText = std::getenv("CRAFT_CAMPAIGN_SEED");
    if (!seedText) QSKIP("CRAFT_CAMPAIGN_SEED is not set");
    Prng prng{std::strtoull(seedText, nullptr, 16) | 1ull};
    std::ofstream csv(std::getenv("CRAFT_CAMPAIGN_REPORT") ? std::getenv("CRAFT_CAMPAIGN_REPORT") : "campaign.csv");
    csv << "family,instance,label,triangles,outcome,subcode,verdict,plan_ms\n";

    struct Case {
      std::string family;
      int instance;
      Label label;
      MeshPayload mesh;
    };
    std::vector<Case> cases;
    const auto place = [&](MeshPayload& m) {
      const double s = prng.between(0.6, 1.8);
      scale(m, s, s, s);
      rotate(m, prng.between(-1, 1), prng.between(-1, 1), prng.between(0.2, 1), prng.between(10, 170));
      const double t[3] = {prng.between(-100, 100), prng.between(-100, 100), prng.between(-100, 100)};
      for (std::size_t i = 0; i < m.positions.size(); ++i) m.positions[i] += t[i % 3];
    };
    const auto add = [&](const std::string& family, int instance, Label label, MeshPayload m) {
      place(m);
      cases.push_back({family, instance, label, std::move(m)});
    };
    const auto fine = [&](int base) { return static_cast<int>(base * prng.between(0.6, 2.0)); };
    for (int i = 1; i <= 3; ++i) {
      MeshPayload e = sphere(18, 2 * fine(12), fine(48));
      scale(e, 1, prng.between(0.5, 1.4), prng.between(0.5, 1.6));
      add("convex ellipsoid", i, Label::Feasible, e);
      add("tapered frustum", i, Label::Feasible, frustum(prng.between(12, 22), prng.between(5, 11), prng.between(20, 45), fine(48)));
      const double r = prng.between(12, 18), h = prng.between(25, 40);
      add("off-centre bell", i, Label::Feasible, lathe({{0, 0}, {r, 0}, {r, h * 0.15}, {r * 0.45, h * 0.8}, {r * 0.4, h}, {0, h}}, fine(48)));
      add("ring", i, Label::Feasible, torus(prng.between(15, 25), prng.between(4, 7), fine(36), fine(18)));
      add("gear", i, Label::Feasible, star(5 + static_cast<int>(prng.between(0, 12)), prng.between(20, 28), prng.between(14, 19), prng.between(8, 16)));
      const double cr = prng.between(14, 20), ch = prng.between(18, 30), wall = prng.between(3, 4.5);
      add("cup", i, Label::Feasible, lathe({{0, 0}, {cr, 0}, {cr * 1.18, ch}, {cr * 1.18 - wall, ch}, {cr - wall, wall}, {0, wall}}, fine(48)));
      add("two merged balls", i, Label::Feasible,
          meshOf(engine_->unionOf({engine_->sphere(prng.between(9, 13), 48, {0, 0, 0}), engine_->sphere(prng.between(7, 11), 48, {prng.between(8, 13), 0, 0})})));
      add("wavy plate", i, Label::Feasible, wavyPlate(20, 24, prng.between(2, 4.5), prng.between(5, 9), prng.between(3, 4)));
      const double gap = prng.between(0.5, 1.0);
      add("narrow slot", i, Label::Feasible, meshOf(engine_->subtract(engine_->box({{0, 0, 0}, {24, 20, 16}}), engine_->box({{12 - gap / 2, -1, 8}, {12 + gap / 2, 21, 17}}))));
      const double hole = prng.between(3, 4.5);
      add("blind holes on two adjacent faces", i, Label::NeedsTwoDirections,
          meshOf(engine_->subtract(engine_->subtract(engine_->box({{-15, -15, -15}, {15, 15, 15}}), engine_->cylinder(hole, 14, 32, {1, 0, 0}, {4, -5, 0})),
                                   engine_->cylinder(hole, 14, 32, {0, 1, 0}, {-5, 4, 0}))));
      MeshPayload a = box(20, 20, 20), b = box(prng.between(14, 22), prng.between(14, 22), prng.between(14, 22));
      const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
      const double off = prng.between(8, 14);
      for (std::size_t v = 0; v < b.vertexCount(); ++v) a.positions.insert(a.positions.end(), {b.positions[3 * v] + off, b.positions[3 * v + 1] + off * 0.6, b.positions[3 * v + 2] + 3});
      for (const std::uint32_t k : b.indices) a.indices.push_back(base + k);
      add("two bodies pushed through each other", i, Label::Feasible, a);
    }
    for (int i = 1; i <= 2; ++i) {
      MeshPayload outer = sphere(prng.between(18, 24), 24, 48), inner = sphere(prng.between(7, 10), 24, 48);
      const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
      outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
      for (std::size_t t = 0; t < inner.indices.size(); t += 3) outer.indices.insert(outer.indices.end(), {inner.indices[t] + base, inner.indices[t + 2] + base, inner.indices[t + 1] + base});
      add("hollow ball", i, Label::Obstructed, outer);
      const double r = prng.between(5, 7);
      SolidPtr cube = engine_->box({{-20, -20, -20}, {20, 20, 20}});
      cube = engine_->subtract(cube, engine_->cylinder(r, 50, 32, {1, 0, 0}, {-25, 0, 0}));
      cube = engine_->subtract(cube, engine_->cylinder(r, 50, 32, {0, 1, 0}, {0, -25, 0}));
      cube = engine_->subtract(cube, engine_->cylinder(r, 50, 32, {0, 0, 1}, {0, 0, -25}));
      add("cube with three through holes", i, Label::Obstructed, meshOf(cube));
    }
    add("dense ball", 1, Label::Feasible, sphere(25, 90, 180));
    add("dense ball", 2, Label::Feasible, sphere(25, 140, 280));

    int verified = 0, refused = 0, falseSuccess = 0;
    for (const Case& c : cases) {
      const auto t0 = std::chrono::steady_clock::now();
      MasterMoldEngineHooks hooks;
      hooks.deadline = t0 + std::chrono::seconds(175);  // as the application gives it
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.family), {}, hooks);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      std::string verdict;
      if (o.success()) {
        const std::string why = independentCheck(*engine_, c.mesh, o);
        if (c.label == Label::Obstructed) verdict = "FALSE SUCCESS (obstructed shape)";
        else verdict = why.empty() ? "success, independent check passes" : "FALSE SUCCESS: " + why;
        (verdict.rfind("FALSE", 0) == 0 ? falseSuccess : verified)++;
      } else {
        verdict = c.label == Label::Feasible ? "refused a feasible shape" : "refused";
        ++refused;
      }
      std::string flat = verdict;
      for (char& ch : flat)
        if (ch == ',' || ch == '\n') ch = ';';
      csv << c.family << ',' << c.instance << ',' << nameOf(c.label) << ',' << c.mesh.triangleCount() << ',' << masterOutcomeCodeName(o.code) << ',' << (o.failure ? o.failure->subcode : "") << ',' << flat << ',' << static_cast<long long>(ms)
          << '\n';
      csv.flush();
      qInfo("CAMPAIGN %s #%d [%s]: %s %s -> %s (%.0f ms)", c.family.c_str(), c.instance, nameOf(c.label), masterOutcomeCodeName(o.code), o.failure ? o.failure->subcode.c_str() : "", verdict.c_str(), ms);
    }
    qInfo("CAMPAIGN TOTAL %zu cases: %d verified successes, %d refusals, %d false successes", cases.size(), verified, refused, falseSuccess);
  }
};

QTEST_APPLESS_MAIN(TstMasterCampaign)
#include "tst_master_campaign.moc"
