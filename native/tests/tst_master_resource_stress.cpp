// Step 078: the resource and timeout behaviour of the release sweeps and of the read-back of the exported meshes, under a kernel that hangs. A stand-in engine (`StallingMeshEngine`) blocks every
// Boolean until it is released, as the kernel call that loops on degenerate geometry does. The checks: a hung call is given up within its timeout and the outcome says so (never a pass); the threads
// that were given up on own what they read and finish when the call does (no thread is left behind, nothing reads a mesh the caller has freed); a cancel and a deadline end the work with their own
// codes; a memory limit narrows the threads; a refusal in the read-back ends the pairs behind it; and a run of cancelled and stalled calls leaves the process with the threads it began with.

#include <QtTest>

#include <chrono>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "StallingMeshEngine.h"
#include "master/MasterReadBack.h"
#include "master/MasterSweep.h"

using namespace craft;
using namespace craft::fixtures;
using Clock = std::chrono::steady_clock;

namespace {
constexpr double kTolerance = 5e-7, kReach = 1e-3;

int threadsNow() {
  int n = 0;
#ifdef _WIN32
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    THREADENTRY32 t{};
    t.dwSize = sizeof t;
    for (BOOL ok = Thread32First(snap, &t); ok; ok = Thread32Next(snap, &t))
      if (t.th32OwnerProcessID == GetCurrentProcessId()) ++n;
    CloseHandle(snap);
  }
#endif
  return n;
}

double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

bool waitFor(const std::function<bool()>& condition, double ms) {
  const auto t0 = Clock::now();
  while (!condition()) {
    if (msSince(t0) > ms) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}
}  // namespace

class TstMasterResourceStress : public QObject {
  Q_OBJECT

  std::shared_ptr<StallControl> control_ = std::make_shared<StallControl>();
  std::unique_ptr<IMeshGeometryEngine> engine_ = std::make_unique<StallingMeshEngine>(createManifoldMeshEngine(), control_);
  MasterProcessProfile profile_;

  // A moving cube as wide as an obstacle slab whose underside is 512 triangles: two chunks of prisms, a real sweep.
  struct Case {
    SolidPtr moving, obstacle;
    MeshPayload movingMesh, obstacleMesh;
  };
  Case slabCase() {
    Case c;
    MeshPayload slab = subdivided(box(40, 40, 5), 4);
    for (std::size_t i = 0; i < slab.vertexCount(); ++i) {
      slab.positions[3 * i] -= 10;
      slab.positions[3 * i + 1] -= 10;
      slab.positions[3 * i + 2] += 20;
    }
    c.obstacle = engine_->solidFromMesh(slab, kTolerance, "slab");
    c.moving = engine_->box({{-10, -10, 0}, {30, 30, 10}});
    c.movingMesh = engine_->meshFromSolid(c.moving, {}, "moving");
    c.obstacleMesh = engine_->meshFromSolid(c.obstacle, {}, "obstacle");
    return c;
  }
  planner::SweepOutcome sweep(const Case& c, const MasterMoldEngineHooks& hooks = {}) {
    return planner::verifySweep(*engine_, c.moving, c.movingMesh, 1, {&c.obstacleMesh}, profile_, kTolerance, kReach, hooks, 0);
  }
  void releaseAndWaitForTheThreads() {
    control_->release = true;
    QVERIFY2(waitFor([&] { return control_->blocked.load() == 0 && control_->finished.load() == control_->entered.load(); }, 20000), "threads given up on did not finish after the kernel call was released");
    control_->stall = false;
    control_->release = false;
    control_->entered = control_->finished = 0;
  }

 private slots:
  void aHungSweepIsGivenUpWithinItsTimeoutAndIsNeverACertificate() {
    const Case c = slabCase();
    profile_.sweepTimeoutMs = 400;
    const int before = threadsNow();
    control_->stall = true;
    const auto t0 = Clock::now();
    const planner::SweepOutcome o = sweep(c);
    const double took = msSince(t0);
    QVERIFY2(took < 3000, qPrintable(QString::number(took)));
    QVERIFY(o.kernelStalled);
    QCOMPARE(o.verification, MasterVerification::Unverified);
    QVERIFY(o.note.find("did not finish") != std::string::npos);
    QVERIFY(control_->blocked.load() > 0);  // the threads are still in the kernel...
    releaseAndWaitForTheThreads();          // ...and leave it when the call ends
    QVERIFY2(waitFor([&] { return threadsNow() <= before + 1; }, 10000), qPrintable(QString("threads %1 against %2 before").arg(threadsNow()).arg(before)));
  }

  void aChunkThatIsSlowNotLoopingIsCutAgainInSmallGroupsAndTheSweepGoesOn() {
    // The stall of the knife-edge lens was a chunk whose union of 256 prisms had grown out of proportion and ran past the limit, not a kernel that loops: the same faces in groups of 32 take a second.
    // Here a union of more than 32 solids hangs (until released) and a smaller one does not: the sweep must give up on the hung threads, cut those chunks again in groups of 32, and certify exactly what a
    // sweep with no hang certifies. With the retry switched off the same hang is a stall, as before.
    const Case c = slabCase();
    profile_.sweepTimeoutMs = 400;
    const planner::SweepOutcome plain = sweep(c);
    QVERIFY(!plain.kernelStalled);
    QCOMPARE(plain.redoneChunks, 0);
    QVERIFY2(plain.chunks >= 2, qPrintable(QString::number(plain.chunks)));

    const int before = threadsNow();
    control_->hangUnionAbove = 32;
    const auto t0 = Clock::now();
    const planner::SweepOutcome redone = sweep(c);
    const double took = msSince(t0);
    QVERIFY2(!redone.kernelStalled, redone.note.c_str());
    QCOMPARE(redone.redoneChunks, plain.chunks);
    QCOMPARE(redone.verification, plain.verification);
    QVERIFY2(std::fabs(redone.overlapMm3 - plain.overlapMm3) <= 1e-9 * std::max(1.0, std::fabs(plain.overlapMm3)), qPrintable(QString("%1 against %2").arg(redone.overlapMm3).arg(plain.overlapMm3)));
    QVERIFY2(took < 4000, qPrintable(QString::number(took)));  // the limit (0.4 s) and the groups, not a second limit
    QVERIFY(control_->blocked.load() > 0);                      // the first threads are still in the kernel and are not waited for

    profile_.sweepRetryGroup = 0;
    const planner::SweepOutcome stalled = sweep(c);
    QVERIFY(stalled.kernelStalled);
    QCOMPARE(stalled.verification, MasterVerification::Unverified);
    profile_.sweepRetryGroup = 32;

    control_->hangUnionAbove = 0;
    releaseAndWaitForTheThreads();
    QVERIFY2(waitFor([&] { return threadsNow() <= before + 1; }, 10000), qPrintable(QString("threads %1 against %2 before").arg(threadsNow()).arg(before)));
  }

  void aHungReadBackIsGivenUpWithinItsTimeoutAndTheThreadsOwnWhatTheyRead() {
    const int before = threadsNow();
    bool stalled = false;
    std::vector<std::exception_ptr> errors;
    std::vector<double> volumes;
    control_->stall = true;
    const auto t0 = Clock::now();
    {
      // the meshes live in this block only: the threads given up on must have copies of them
      const MeshPayload a = box(10, 10, 10), b = box(10, 10, 10), p = box(10, 10, 10);
      std::vector<planner::ReadBackOverlap> pairs{{&a, &p, "a", "p", 1e-3}, {&b, &p, "b", "p", 1e-3}, {&a, &b, "a", "b", 1e-3}};
      volumes = planner::readBackOverlapVolumes(*engine_, pairs, kTolerance, {}, errors, 400, &stalled);
    }
    const double took = msSince(t0);
    QVERIFY2(took < 3000, qPrintable(QString::number(took)));
    QVERIFY(stalled);
    QVERIFY(control_->blocked.load() > 0);
    releaseAndWaitForTheThreads();
    QVERIFY(waitFor([&] { return threadsNow() <= before + 1; }, 10000));
  }

  void aCancelAndADeadlineEndTheWorkWithTheirOwnCodes() {
    const Case c = slabCase();
    MasterMoldEngineHooks cancelled;
    cancelled.cancel.cancel();
    try {
      (void)sweep(c, cancelled);
      QFAIL("a cancelled sweep returned");
    } catch (const CodedError& e) {
      QCOMPARE(std::string(e.code()), std::string("cancelled"));
    }
    MasterMoldEngineHooks late;
    late.deadline = Clock::now() - std::chrono::seconds(1);
    try {
      (void)sweep(c, late);
      QFAIL("a sweep past its deadline returned");
    } catch (const CodedError& e) {
      QCOMPARE(std::string(e.code()), std::string("deadline"));
    }
    // and the read-back
    const MeshPayload a = box(10, 10, 10);
    std::vector<planner::ReadBackOverlap> pairs{{&a, &a, "a", "a", 1e-3}};
    std::vector<std::exception_ptr> errors;
    (void)planner::readBackOverlapVolumes(*engine_, pairs, kTolerance, cancelled, errors, 1000, nullptr);
    QVERIFY(errors[0] != nullptr);
    try {
      std::rethrow_exception(errors[0]);
    } catch (const CodedError& e) {
      QCOMPARE(std::string(e.code()), std::string("cancelled"));
    }
  }

  void aMemoryLimitNarrowsTheThreadsAndChangesNoVerdict() {
    const Case c = slabCase();
    const planner::SweepOutcome free = sweep(c);
    MasterMoldEngineHooks tight;
    tight.memoryLimitBytes = 64ull << 20;  // far under what this process already holds: room for one thread, never none
    const planner::SweepOutcome narrow = sweep(c, tight);
    QCOMPARE(narrow.workers, 1);
    QCOMPARE(narrow.verification, free.verification);
    QVERIFY(std::fabs(narrow.overlapMm3 - free.overlapMm3) < 1e-9);
  }

  void aRefusalInTheReadBackEndsThePairsBehindIt() {
    const auto shiftedBox = [](double dx) {
      MeshPayload m = box(10, 10, 10);
      for (std::size_t i = 0; i < m.vertexCount(); ++i) m.positions[3 * i] += dx;
      return m;
    };
    const MeshPayload a = box(10, 10, 10), shifted = shiftedBox(5), distant = shiftedBox(100);
    std::vector<planner::ReadBackOverlap> pairs{{&a, &shifted, "a", "s", 1e-3}, {&a, &distant, "a", "f", 1e-3}, {&shifted, &distant, "s", "f", 1e-3}};  // the first overlaps by 500 mm^3: it refuses
    MasterMoldEngineHooks one;
    one.maxThreads = 1;
    std::vector<std::exception_ptr> errors;
    const std::vector<double> v = planner::readBackOverlapVolumes(*engine_, pairs, kTolerance, one, errors, 5000, nullptr);
    QVERIFY(std::fabs(v[0] - 500) < 1e-6);
    QCOMPARE(v[1], 0.0);  // not started
    QCOMPARE(v[2], 0.0);
  }

  void aRunOfCancelledAndStalledCallsLeavesTheProcessWithItsThreads() {
    const Case c = slabCase();
    const int before = threadsNow();
    profile_.sweepTimeoutMs = 200;
    for (int round = 0; round < 12; ++round) {
      MasterMoldEngineHooks hooks;
      if (round % 3 == 0) hooks.cancel.cancel();
      control_->stall = (round % 3 == 1);
      try {
        const planner::SweepOutcome o = sweep(c, hooks);
        if (round % 3 == 1) QVERIFY(o.kernelStalled);
        else QCOMPARE(o.verification, MasterVerification::Blocked);
      } catch (const CodedError& e) {
        QVERIFY(std::string(e.code()) == "cancelled");
      }
      if (control_->stall.load()) releaseAndWaitForTheThreads();
    }
    control_->stall = false;
    QVERIFY2(waitFor([&] { return threadsNow() <= before + 1; }, 10000), qPrintable(QString("threads %1 against %2 before").arg(threadsNow()).arg(before)));
  }
};

QTEST_GUILESS_MAIN(TstMasterResourceStress)
#include "tst_master_resource_stress.moc"
