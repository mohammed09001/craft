// The split proposer (where to cut a product that no two rigid halves can mould whole), on bodies built to need cutting and on bodies that do not.
// With CRAFT_SPLIT_STL=<binary stl> the proposal for that file is printed (a development probe, not a check).

#include <QtTest>

#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdio>
#include <fstream>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterCoverage.h"
#include "master/MasterGuard.h"
#include "master/MasterPieces.h"
#include "master/MasterSweep.h"
#include "master/MasterSplit.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

std::vector<float> floats(const MeshPayload& m) { return std::vector<float>(m.positions.begin(), m.positions.end()); }

std::string describe(const SplitProposal& p) {
  std::string s = p.note + "; " + (p.clean ? "clean" : "NOT clean") + "; " + std::to_string(p.seconds) + " s";
  for (std::size_t i = 0; i < p.regions.size(); ++i) {
    const SplitRegion& r = p.regions[i];
    s += "\n  piece " + std::to_string(i) + ": " + std::to_string(r.volumeMm3) + " mm^3, trapped " + std::to_string(100 * r.trappedFraction) + " %, axis (" + std::to_string(r.axis.x) + ", " + std::to_string(r.axis.y) + ", " +
         std::to_string(r.axis.z) + "), " + std::to_string(r.sides.size()) + " cut(s) above it";
    for (const auto& side : r.sides) s += "  [" + std::string(side.second ? ">=" : "< ") + " n(" + std::to_string(side.first.normal.x) + "," + std::to_string(side.first.normal.y) + "," + std::to_string(side.first.normal.z) + ") . x " +
                                          std::to_string(side.first.offset) + "]";
  }
  return s;
}

/// An engine that does what the real one does and watches how it is used: it counts every call, holds back the first sweep prism until it is told to go on, and counts the
/// calls made on the ORIGINAL object after `returned` is set (the sweep that used it has given up and returned; the caller may destroy it at any moment).
class ObservedEngine final : public IMeshGeometryEngine {
 public:
  struct Shared {
    std::mutex mutex;
    std::condition_variable changed;
    bool open = true;                  // false: hold back sweep prisms
    std::atomic<int> held{0}, intersects{0};
    std::atomic<bool> returned{false};
    std::atomic<int> lateCalls{0};     // calls on the original after `returned`
    std::atomic<int> copies{0};
  };
  ObservedEngine(std::unique_ptr<IMeshGeometryEngine> inner, std::shared_ptr<Shared> shared, bool original) : inner_(std::move(inner)), shared_(std::move(shared)), original_(original) {}
  std::string implementation() const override { return inner_->implementation(); }
  std::unique_ptr<IMeshGeometryEngine> makeThreadCopy() const override {
    ++shared_->copies;
    return std::make_unique<ObservedEngine>(inner_->makeThreadCopy(), shared_, false);
  }
  SolidPtr solidFromMesh(const MeshPayload& mesh, double tolerance, const std::string& operation) override {
    touch();
    if (operation == "Sweep prism") {
      std::unique_lock<std::mutex> lock(shared_->mutex);
      if (!shared_->open) {
        ++shared_->held;
        shared_->changed.wait(lock, [&] { return shared_->open; });
      }
    }
    return inner_->solidFromMesh(mesh, tolerance, operation);
  }
  SolidPtr box(const Bounds3& b) override { touch(); return inner_->box(b); }
  SolidPtr asOriginal(const SolidPtr& a) override { touch(); return inner_->asOriginal(a); }
  SolidPtr cylinder(double r, double h, int n, const Point3& axis, const Point3& origin) override { touch(); return inner_->cylinder(r, h, n, axis, origin); }
  SolidPtr unionOf(const std::vector<SolidPtr>& v) override { touch(); return inner_->unionOf(v); }
  std::pair<SolidPtr, SolidPtr> splitByPlane(const SolidPtr& a, const Point3& n, double o) override { touch(); return inner_->splitByPlane(a, n, o); }
  SolidPtr translate(const SolidPtr& a, double x, double y, double z) override { touch(); return inner_->translate(a, x, y, z); }
  SolidPtr rotate(const SolidPtr& a, double x, double y, double z) override { touch(); return inner_->rotate(a, x, y, z); }
  SolidPtr extrudePolygon(const std::vector<std::pair<double, double>>& p, double h, bool c) override { touch(); return inner_->extrudePolygon(p, h, c); }
  SolidPtr transform(const SolidPtr& a, const std::array<double, 12>& m) override { touch(); return inner_->transform(a, m); }
  SolidPtr sphere(double r, int n, const Point3& c) override { touch(); return inner_->sphere(r, n, c); }
  double sliceOverlapArea(const SolidPtr& a, double za, const SolidPtr& b, double zb) override { touch(); return inner_->sliceOverlapArea(a, za, b, zb); }
  SolidPtr subtract(const SolidPtr& a, const SolidPtr& b) override { touch(); return inner_->subtract(a, b); }
  SolidPtr intersect(const SolidPtr& a, const SolidPtr& b) override { touch(); ++shared_->intersects; return inner_->intersect(a, b); }
  std::vector<SolidPtr> decompose(const SolidPtr& a) override { touch(); return inner_->decompose(a); }
  SolidPtr simplify(const SolidPtr& a, double t) override { touch(); return inner_->simplify(a, t); }
  SolidPtr minkowskiSphere(const SolidPtr& a, double r, int n) override { touch(); return inner_->minkowskiSphere(a, r, n); }
  SolidPtr levelSet(const std::function<double(const Point3&)>& f, const Bounds3& b, double e, double l, double t) override { touch(); return inner_->levelSet(f, b, e, l, t); }
  MeshPayload meshFromSolid(const SolidPtr& a, const std::map<std::int64_t, FaceRole>& r, const std::string& op) override { touch(); return inner_->meshFromSolid(a, r, op); }

 private:
  void touch() const {
    if (original_ && shared_->returned.load()) ++shared_->lateCalls;
  }
  std::unique_ptr<IMeshGeometryEngine> inner_;
  std::shared_ptr<Shared> shared_;
  bool original_;
};


}  // namespace

class TstMasterSplit : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void aHardwareFaultInGuardedWorkIsReturnedNotFatal() {
    unsigned long code = 0;
    QVERIFY(runGuarded([] {}, &code));
    QCOMPARE(code, 0ul);
#ifdef _WIN32
    volatile int* nothing = nullptr;
    QVERIFY(!runGuarded([&] { *nothing = 1; }, &code));  // an access violation
    QVERIFY(code != 0);
    QVERIFY(runGuarded([] {}, &code));                   // and the guard is usable again
#endif
    bool threw = false;
    try {
      runGuarded([] { throw CodedError("test", "an ordinary exception passes through"); }, &code);
    } catch (const CodedError&) {
      threw = true;
    }
    QVERIFY(threw);
  }
  void aSweepTheKernelDoesNotFinishIsReportedNotCertifiedNotWaitedOnForever() {
    // A boolean that loops on degenerate geometry has stalled whole plans for hours; every sweep now has a time limit. Here the limit is absurdly short.
    MasterSeedSnapshot seed = seedFor(wavyPlate(20, 24, 4, 6, 3), "sweep-timeout");  // a curved seam: its sweeps have thousands of opposing faces
    seed.processProfile.sweepTimeoutMs = 1;
    MasterProcessProfile profile = seed.processProfile;
    const auto t0 = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed, profile);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    QVERIFY2(!o.success(), "a release that could not be checked must not be certified");
    QCOMPARE(o.code, MasterOutcomeCode::UnresolvedVerification);
    QCOMPARE(o.failure->subcode, std::string("kernel_stalled"));  // the plan ends at the first stalled sweep: nothing is built beside its thread
    QVERIFY(o.failure->message.find("did not finish") != std::string::npos);
    QVERIFY2(seconds < 60, "the plan must not wait for the kernel");
    // The same process plans the next part while the abandoned thread may still be running.
    const MasterMoldOutcome next = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "after-stall"));
    QVERIFY2(next.success(), "a plan after a stalled sweep must still work");
  }
  void aSweepThreadThatIsGivenUpOnNeverTouchesTheCallersEngineAgain() {
    // A kernel call that does not finish is abandoned, not waited for, and its thread runs on. The caller owns the engine and may destroy it the moment the sweep returns;
    // so the thread must hold an engine of its own. The engine here holds the first sweep prism back, the sweep gives up (kernelStalled) and returns, the prism is let go, and
    // the thread finishes its chunk: every call it makes must be on its own copy, none on the original.
    auto shared = std::make_shared<ObservedEngine::Shared>();
    shared->open = false;
    ObservedEngine engine(createManifoldMeshEngine(), shared, true);
    const SolidPtr moving = engine.box({{0, 0, 0}, {10, 10, 10}});
    const MeshPayload movingMesh = engine.meshFromSolid(moving, {}, "moving");
    const MeshPayload obstacle = engine.meshFromSolid(engine.box({{0, 0, 20}, {10, 10, 30}}), {}, "obstacle");  // its underside opposes a motion up
    MasterProcessProfile profile;
    profile.sweepTimeoutMs = 300;
    const planner::SweepOutcome outcome = planner::verifySweep(engine, moving, movingMesh, 1, {&obstacle}, profile, 5e-7, 1e-3, {}, 0);
    QVERIFY2(outcome.kernelStalled, outcome.note.c_str());
    QVERIFY(shared->held.load() >= 1);  // the thread was inside the engine when the sweep gave up
    shared->returned = true;
    {
      std::lock_guard<std::mutex> lock(shared->mutex);
      shared->open = true;
    }
    shared->changed.notify_all();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (shared->intersects.load() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    QVERIFY2(shared->intersects.load() >= 1, "the abandoned thread did not finish its chunk");
    QVERIFY(shared->copies.load() >= 1);  // it works on a copy
    QCOMPARE(shared->lateCalls.load(), 0);  // and never on the caller's engine
  }
  void aSolidSharedBetweenThreadsGivesTheAnswersOneThreadDoes() {
    // Evidence for the kernel's contract (Manifold 3.5.1, built without TBB): a Boolean result is evaluated lazily, on the first thing that asks it for anything, and
    // the library guards that with a lock on the node; copies of a solid share the node. Here one lazily evaluated solid is queried and used as an operand from eight threads
    // at once, many times over, and every answer is the answer one thread gets.
    const SolidPtr cube = engine_->box({{-10, -10, -10}, {10, 10, 10}});
    std::vector<double> volumes, areas;
    const int rounds = 12, threads = 8;
    for (int round = 0; round < rounds; ++round) {
      const SolidPtr shared = engine_->subtract(cube, engine_->sphere(7 + 0.1 * round, 48, {0, 0, 0}));  // not yet evaluated
      std::vector<SolidPtr> own;
      for (int t = 0; t < threads; ++t) own.push_back(engine_->box({{-12.0 + t, -12, -12}, {2.0 + t, 12, 12}}));
      std::vector<double> got(threads * 2, -1);
      std::atomic<int> start{0};
      std::vector<std::thread> pool;
      for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
          ++start;
          while (start.load() < threads) std::this_thread::yield();
          got[2 * t] = shared->volume();                                       // the first of them evaluates it
          const SolidPtr cut = engine_->intersect(shared, own[t]);             // and each uses it as an operand
          got[2 * t + 1] = cut->isEmpty() ? 0.0 : cut->volume();
        });
      for (std::thread& th : pool) th.join();
      const SolidPtr reference = engine_->subtract(cube, engine_->sphere(7 + 0.1 * round, 48, {0, 0, 0}));
      const double referenceVolume = reference->volume();
      for (int t = 0; t < threads; ++t) {
        const SolidPtr cut = engine_->intersect(reference, own[t]);
        const double expected = cut->isEmpty() ? 0.0 : cut->volume();
        QCOMPARE(got[2 * t], referenceVolume);
        QCOMPARE(got[2 * t + 1], expected);
      }
    }
  }
  void cancellingDuringAReleaseSweepStopsThePlan() {
    CancellationToken token;
    MasterMoldEngineHooks hooks;
    hooks.cancel = token;
    hooks.onStage = [&](const MasterMoldProgressStage& s) {
      if (s.stage == "verifying_release") token.cancel();  // cancelled as the first sweep is about to start
    };
    bool cancelled = false;
    try {
      planTwoPartMasters(*engine_, seedFor(wavyPlate(20, 24, 4, 6, 3), "sweep-cancel"), {}, hooks);
    } catch (const CodedError& e) {
      cancelled = e.code() == "cancelled";
    }
    QVERIFY2(cancelled, "a cancel during release verification must end the plan as cancelled");
  }
  void aSpentTimeBudgetIsAResourceLimitNotAGeometryFailure() {
    // The plan's own time, measured here, so that "part way through" stays part way as the planner gets faster: a budget of 0 (spent before the start) and 40 per cent of the unbudgeted plan.
    const auto timed = std::chrono::steady_clock::now();
    const MasterMoldOutcome whole = planTwoPartMasters(*engine_, seedFor(wavyPlate(20, 24, 4, 6, 3), "deadline reference"));
    const double wholeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - timed).count();
    QVERIFY2(whole.success(), "the plan the budget is measured against must itself succeed");
    QVERIFY2(wholeMs > 500, "a plan too short to be stopped part way would make this test say nothing");
    for (const int budgetMs : {0, static_cast<int>(0.4 * wholeMs)}) {
      MasterMoldEngineHooks hooks;
      const auto t0 = std::chrono::steady_clock::now();
      hooks.deadline = t0 + std::chrono::milliseconds(budgetMs);
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(wavyPlate(20, 24, 4, 6, 3), "deadline"), {}, hooks);
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      QVERIFY(!o.success());
      QCOMPARE(o.code, MasterOutcomeCode::ResourceLimit);
      QCOMPARE(o.failure->subcode, std::string("deadline"));
      qInfo("budget %d ms: ended after %.2f s", budgetMs, seconds);
      QVERIFY2(seconds < budgetMs / 1000.0 + 3.0, "the planner ran far past its budget");
    }
  }
  void aSpentMemoryBudgetIsAResourceLimitNeverASuccessOrAGeometryFailure() {
    const MasterSeedSnapshot seed = seedFor(wavyPlate(20, 24, 4, 6, 3), "memory");
    for (const std::uint64_t headroomMiB : {std::uint64_t{0}, std::uint64_t{4}}) {  // spent before the start; spent part way (the plan needs tens of MiB)
      MasterMoldEngineHooks hooks;
      hooks.memoryLimitBytes = headroomMiB == 0 ? 1 : processPrivateBytes() + (headroomMiB << 20);
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed, {}, hooks);
      QVERIFY2(!o.success(), "a plan must not succeed past its memory budget");
      QCOMPARE(o.code, MasterOutcomeCode::ResourceLimit);
      QCOMPARE(o.failure->subcode, std::string("memory"));
    }
  }
  void runningOutOfMemoryWhileBuildingIsNotReportedAsAGeometryFailure() {
    // Thrown from inside the construction of a candidate, where every other error becomes a failed candidate and the search goes on.
    for (const char* stageName : {"building_working_halves", "verifying_release"}) {
      int builds = 0;
      MasterMoldEngineHooks hooks;
      hooks.onStage = [&](const MasterMoldProgressStage& st) {
        if (st.stage == stageName) {
          ++builds;
          throw std::bad_alloc();
        }
      };
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "bad-alloc"), {}, hooks);
      QCOMPARE(o.code, MasterOutcomeCode::ResourceLimit);
      QCOMPARE(o.failure->subcode, std::string("memory"));
      QCOMPARE(builds, 1);  // the search did not carry on to another candidate
    }
  }
  void oneSweepThreadGivesTheSameVerifiedPlan() {
    MasterMoldEngineHooks hooks;
    hooks.maxThreads = 1;
    const MasterSeedSnapshot seed = seedFor(wavyPlate(20, 24, 4, 6, 3), "one-thread");
    const MasterMoldOutcome one = planTwoPartMasters(*engine_, seed, {}, hooks), all = planTwoPartMasters(*engine_, seed);
    QVERIFY(one.success() && all.success());
    QCOMPARE(one.plan->fingerprint, all.plan->fingerprint);
  }
  void aBodyThatNeedsNoCutIsLeftWhole() {
    const SplitProposal p = proposeSplit(floats(box(30, 20, 40)), box(30, 20, 40).indices, {});
    QVERIFY(p.ran);
    QCOMPARE(p.cuts, 0);
    QVERIFY2(p.clean, describe(p).c_str());
    QCOMPARE(p.regions.size(), std::size_t{1});
  }
  void aSphereIsLeftWhole() {
    const MeshPayload m = sphere(20, 24, 48);
    const SplitProposal p = proposeSplit(floats(m), m.indices, {});
    QCOMPARE(p.cuts, 0);
    QVERIFY2(p.clean, describe(p).c_str());
  }
  void aHollowSphereIsCutOpen() {
    // The enclosed cavity traps mold for every axis; one cut through it opens it into two bowls, each of which has a free axis.
    MeshPayload outer = sphere(25, 24, 48), inner = sphere(10, 24, 48);
    const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
    outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) outer.indices.insert(outer.indices.end(), {inner.indices[i] + base, inner.indices[i + 2] + base, inner.indices[i + 1] + base});
    const SplitProposal p = proposeSplit(floats(outer), outer.indices, {});
    qInfo("hollow sphere: %s", describe(p).c_str());
    QVERIFY(p.wholeTrappedFraction > 0.02);          // the whole is not mouldable
    QVERIFY(p.cuts >= 1);
    QVERIFY2(p.clean, describe(p).c_str());
  }
  void aHollowSphereGetsMastersForItsTwoBowls() {
    // Not mouldable whole (the cavity traps mold for every axis); cut at the equator, each bowl plans and passes the independent check.
    MeshPayload outer = sphere(25, 24, 48), inner = sphere(10, 24, 48);
    const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
    outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) outer.indices.insert(outer.indices.end(), {inner.indices[i] + base, inner.indices[i + 2] + base, inner.indices[i + 1] + base});
    const MasterPiecesOutcome o = planWithPieces(*engine_, seedFor(outer, "hollow-pieces"));
    QVERIFY2(!o.whole.success(), "the whole hollow sphere must not plan");
    QVERIFY2(o.cutNeeded && o.pieces.size() == 2, o.note.c_str());
    QVERIFY2(o.success(), o.note.c_str());
    for (const MasterPiecePlan& p : o.pieces) {
      const std::string why = independentCheck(*engine_, p.mesh, p.outcome);
      QVERIFY2(why.empty(), why.c_str());
    }
  }
  void aCubeWithThreeCrossingHolesGetsMastersForItsPieces() {
    auto& e = *engine_;
    SolidPtr cube = e.box({{-20, -20, -20}, {20, 20, 20}});
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {1, 0, 0}, {-25, 0, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 1, 0}, {0, -25, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 0, 1}, {0, 0, -25}));
    const MeshPayload m = e.meshFromSolid(cube, {}, "trap");
    const MasterPiecesOutcome o = planWithPieces(e, seedFor(m, "cross-pieces"));
    QVERIFY2(!o.whole.success(), "the whole cube must not plan");
    QVERIFY2(o.cutNeeded, o.note.c_str());
    // KNOWN LIMIT: one piece has zero trapped mold on the real surface yet the seam solver finds no seam (the product's columns step: a continuous height-field seam
    // cannot jump). Expected failure until a stepped seam exists.
    QEXPECT_FAIL("", "a piece of the cross-holed cube does not yet plan", Abort);
    QVERIFY2(o.success(), o.note.c_str());
    for (const MasterPiecePlan& p : o.pieces) {
      const std::string why = independentCheck(*engine_, p.mesh, p.outcome);
      QVERIFY2(why.empty(), why.c_str());
    }
  }
  void aBodyThatPlansWholeIsNotCut() {
    const MasterPiecesOutcome o = planWithPieces(*engine_, seedFor(sphere(20, 24, 48), "sphere-whole"));
    QVERIFY(o.whole.success());
    QVERIFY(!o.cutNeeded);
    QVERIFY(o.pieces.empty());
    QVERIFY(o.success());
  }
  void aCubeWithThreeCrossingHolesIsCut() {
    auto& e = *engine_;
    SolidPtr cube = e.box({{-20, -20, -20}, {20, 20, 20}});
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {1, 0, 0}, {-25, 0, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 1, 0}, {0, -25, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 0, 1}, {0, 0, -25}));
    const MeshPayload m = e.meshFromSolid(cube, {}, "trap");
    const SplitProposal p = proposeSplit(floats(m), m.indices, {});
    qInfo("cross-holed cube: %s", describe(p).c_str());
    QVERIFY(p.wholeTrappedFraction > 0.01);
    QVERIFY(p.cuts >= 1);
    QVERIFY2(p.clean, describe(p).c_str());
  }
  void probeAFile() {
    const char* path = std::getenv("CRAFT_SPLIT_STL");
    if (!path) QSKIP("CRAFT_SPLIT_STL not set");
    std::ifstream in(path, std::ios::binary);
    QVERIFY(in.good());
    in.seekg(80);
    std::uint32_t n = 0;
    in.read(reinterpret_cast<char*>(&n), 4);
    std::vector<float> pos;
    std::vector<std::uint32_t> idx;
    for (std::uint32_t t = 0; t < n; ++t) {
      float rec[12];
      in.read(reinterpret_cast<char*>(rec), 48);
      in.ignore(2);
      for (int k = 0; k < 3; ++k) {
        idx.push_back(static_cast<std::uint32_t>(pos.size() / 3));
        pos.insert(pos.end(), {rec[3 + 3 * k], rec[4 + 3 * k], rec[5 + 3 * k]});
      }
    }
    // Weld exact duplicates so the surface is closed for the voxeliser.
    std::map<std::tuple<float, float, float>, std::uint32_t> ids;
    std::vector<float> wp;
    for (std::uint32_t& i : idx) {
      const auto key = std::make_tuple(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]);
      const auto it = ids.emplace(key, static_cast<std::uint32_t>(wp.size() / 3));
      if (it.second) wp.insert(wp.end(), {pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]});
      i = it.first->second;
    }
    SplitOptions options;
    if (const char* r = std::getenv("CRAFT_SPLIT_RES")) options.resolution = std::atoi(r);
    if (const char* a = std::getenv("CRAFT_SPLIT_ACCEPT")) options.acceptTrappedFraction = std::atof(a);
    if (const char* c = std::getenv("CRAFT_SPLIT_CUTS")) options.maxCuts = std::atoi(c);
    if (const char* m = std::getenv("CRAFT_SPLIT_MINPIECE")) options.minPieceFraction = std::atof(m);
    if (std::getenv("CRAFT_SPLIT_PLAN")) {  // cut the real solid and plan every piece with the two-part planner
      MeshPayload mesh;
      mesh.positions.assign(wp.begin(), wp.end());
      mesh.indices = idx;
      const auto t0 = std::chrono::steady_clock::now();
      const char* only = std::getenv("CRAFT_SPLIT_ONLY_PIECE");
      MasterProcessProfile probeProfile;
      if (const char* sine = std::getenv("CRAFT_SPLIT_SINE")) probeProfile.slidingSine = std::atof(sine);  // the draft below which a face counts as a sliding wall
      const MasterPiecesOutcome o = planWithPieces(*engine_, seedFor(mesh, "probe"), probeProfile, {}, options, only == nullptr, only ? std::atoi(only) : -1);
      std::fprintf(stderr, "PIECES total %.1f s: whole %s; %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), masterOutcomeCodeName(o.whole.code), o.note.c_str());
      for (std::size_t i = 0; i < o.pieces.size(); ++i) {
        const MasterPiecePlan& p = o.pieces[i];
        std::fprintf(stderr, "  piece %zu: %s%s%s  (cut %.1f s, plan %.1f s)  %s\n", i, masterOutcomeCodeName(p.outcome.code), p.outcome.failure && !p.outcome.failure->subcode.empty() ? "/" : "", p.outcome.failure ? p.outcome.failure->subcode.c_str() : "",
                     p.cutMs / 1000, p.planMs / 1000, p.outcome.failure ? p.outcome.failure->message.substr(0, 240).c_str() : "");
      }
      std::fprintf(stderr, "  ALL PIECES PLANNED: %s\n", o.success() ? "yes" : "no");
      return;
    }
    const SplitProposal p = proposeSplit(wp, idx, {}, options);
    std::fprintf(stderr, "PROBE %s\n%s\n", path, describe(p).c_str());
    if (const char* prof = std::getenv("CRAFT_SPLIT_PROFILE")) {  // "x,y,z,columns": how the trapped mold along that axis is made up
      double x = 0, y = 0, z = 1;
      int columns = 200;
      std::sscanf(prof, "%lf,%lf,%lf,%d", &x, &y, &z, &columns);
      const TrapProfile tp = trapProfileAlong(wp, idx, {x, y, z}, columns);
      std::fprintf(stderr, "TRAPPROFILE axis (%.3f, %.3f, %.3f) columns %.3f mm: total %.2f mm^3, tallest gap %.2f mm; by gap height <=0.2: %.2f, <=0.4: %.2f, <=0.85: %.2f, <=2: %.2f, taller: %.2f mm^3\n", x, y, z, tp.cellMm, tp.totalMm3, tp.maxGapMm,
                   tp.byGapMm3[0], tp.byGapMm3[1], tp.byGapMm3[2], tp.byGapMm3[3], tp.byGapMm3[4]);
      return;
    }
    if (std::getenv("CRAFT_SPLIT_PIECE_PROFILE")) {  // cut the real solid at the proposal and say what is trapped in each piece, and in what gaps
      const SplitProposal prop = proposeSplit(wp, idx, {}, options);
      MeshPayload whole;
      whole.positions.assign(wp.begin(), wp.end());
      whole.indices = idx;
      const SolidPtr solid = engine_->solidFromMesh(whole, 1e-4, "whole");
      for (std::size_t i = 0; i < prop.regions.size(); ++i) {
        SolidPtr cur = solid;
        for (const auto& [plane, above] : prop.regions[i].sides) {
          const auto halves = engine_->splitByPlane(cur, plane.normal, plane.offset);
          cur = above ? halves.first : halves.second;
        }
        const MeshPayload pm = engine_->meshFromSolid(cur, {}, "piece");
        const std::vector<float> pf(pm.positions.begin(), pm.positions.end());
        const std::vector<AxisTrap> ranked = rankAxesByTrappedMold(pf, pm.indices, sampleHemisphere(103), 200, {});
        const TrapProfile tp = trapProfileAlong(pf, pm.indices, ranked.front().axis, 400);
        std::fprintf(stderr, "PIECE %zu: %.0f mm^3, best axis (%.3f, %.3f, %.3f) traps %.3f mm^3 (columns 200); at 400 columns total %.3f, tallest gap %.2f mm; <=0.2: %.3f, <=0.4: %.3f, <=0.85: %.3f, <=2: %.3f, taller: %.3f\n", i,
                     prop.regions[i].volumeMm3, ranked.front().axis.x, ranked.front().axis.y, ranked.front().axis.z, ranked.front().trappedMm3, tp.totalMm3, tp.maxGapMm, tp.byGapMm3[0], tp.byGapMm3[1], tp.byGapMm3[2],
                     tp.byGapMm3[3], tp.byGapMm3[4]);
      }
      return;
    }
    if (std::getenv("CRAFT_SPLIT_AXES")) {  // the exact per-axis trapped mold over a hemisphere of axes
      std::vector<Point3> axes{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
      const int count = std::atoi(std::getenv("CRAFT_SPLIT_AXES"));
      for (int i = 0; i < count; ++i) {
        const double z = 1.0 - (i + 0.5) / count, r = std::sqrt(std::max(0.0, 1 - z * z)), phi = 3.14159265358979 * (3.0 - std::sqrt(5.0)) * i;
        axes.push_back({r * std::cos(phi), r * std::sin(phi), z});
      }
      const auto t0 = std::chrono::steady_clock::now();
      const std::vector<AxisTrap> ranked = rankAxesByTrappedMold(wp, idx, axes, 160, {});
      std::fprintf(stderr, "AXES %zu axes in %.1f s\n", axes.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
      for (std::size_t k = 0; k < ranked.size() && k < 8; ++k)
        std::fprintf(stderr, "  axis (%.3f, %.3f, %.3f): trapped %.1f mm^3 (%.4f %% of the product)\n", ranked[k].axis.x, ranked[k].axis.y, ranked[k].axis.z, ranked[k].trappedMm3, 100 * ranked[k].trappedFraction);
      std::fprintf(stderr, "  worst axis: %.1f mm^3\n", ranked.back().trappedMm3);
    }
    if (std::getenv("CRAFT_SPLIT_CENSUS")) {  // the planner's own census on the same file, to compare
      const CoverageAnalysis c = analyzeTwoDirectionCoverage(wp, idx, 5.0, 128, 96, {});
      std::fprintf(stderr, "CENSUS voxel %.2f mm, mold %.0f mm^3: best opposing (%.2f, %.2f, %.2f) traps %.1f mm^3 (%.4f %%); best any pair traps %.1f mm^3; pockets %d\n", c.voxelMm, c.moldVolumeMm3,
                   c.bestOpposing.first.x, c.bestOpposing.first.y, c.bestOpposing.first.z, c.bestOpposing.trappedMm3, 100 * c.bestOpposing.trappedFraction, c.best.trappedMm3, c.trappedComponents);
      for (const DirectionPairCoverage& o : c.opposing) std::fprintf(stderr, "  opposing (%.2f, %.2f, %.2f): %.1f mm^3\n", o.first.x, o.first.y, o.first.z, o.trappedMm3);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterSplit)
#include "tst_master_split.moc"
