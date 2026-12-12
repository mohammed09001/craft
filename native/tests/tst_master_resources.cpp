// Step 020: the resources of a plan, the same program built at an earlier commit and at the head, so that a change to how the planner schedules its work can be compared on the same machine:
// wall time, process CPU seconds, the peak number of threads of the process (polled every 10 ms), the peak working set, the outcome, and the two ways a plan is stopped from outside: cancelled
// after 1 s, and given a deadline 1.5 s ahead (how long it takes to stop, and how it ends). Each case runs three times; the program prints one line per run and the tests check only what must hold in
// any version (the outcome of a plan, and that a stop ends the plan with the code asked for). The comparison is read from the printed lines.

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>

#ifdef _WIN32
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

double processCpuSeconds() {
#ifdef _WIN32
  FILETIME c, e, k, u;
  if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
  const auto t = [](const FILETIME& f) { return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
  return t(k) + t(u);
#else
  return 0;
#endif
}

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

double workingSetMiB() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS m{};
  m.cb = sizeof m;
  if (GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m)) return static_cast<double>(m.WorkingSetSize) / 1048576.0;
#endif
  return 0;
}

/// Samples the thread count and working set of the process while it is alive.
struct Sampler {
  std::atomic<bool> stop{false};
  std::atomic<int> peakThreads{0};
  std::atomic<double> peakMiB{0};
  std::thread worker{[this] {
    while (!stop.load()) {
      peakThreads = std::max(peakThreads.load(), threadsNow());
      peakMiB = std::max(peakMiB.load(), workingSetMiB());
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }};
  ~Sampler() {
    stop = true;
    worker.join();
  }
};

}  // namespace

class TstMasterResources : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void thePlansOfARepresentativeSetAreMeasured() {
    SolidPtr holes = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    const SolidPtr cup = engine_->subtract(engine_->cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(12.5, 21, 48, {0, 0, 1}, {0, 0, 1.5}));
    struct Case {
      const char* name;
      MeshPayload mesh;
      bool succeeds;
    };
    MeshPayload turned = frustum(18, 9, 30, 48);
    rotate(turned, 1, 2, 3, 47);
    const std::vector<Case> cases{{"box", box(30, 20, 40), true},
                                  {"frustum, turned", turned, true},
                                  {"frustum, 12k triangles", subdivided(frustum(18, 9, 30, 48), 3), true},
                                  {"wavy plate (curved)", wavyPlate(20, 24, 4, 6, 3), true},
                                  {"block with two holes (three-piece)", engine_->meshFromSolid(holes, {}, "block"), true},
                                  {"cup, wall 1.5 mm (refused)", engine_->meshFromSolid(cup, {}, "cup"), false}};
    for (const Case& c : cases)
      for (int run = 1; run <= 3; ++run) {
        Sampler sampler;
        const double cpu0 = processCpuSeconds();
        const auto t0 = std::chrono::steady_clock::now();
        const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double cpu = processCpuSeconds() - cpu0;
        qInfo("RESULT plan | %-36s | run %d | wall %7.3f s | cpu %7.3f s | threads peak %2d | working set peak %6.1f MiB | %s", c.name, run, wall, cpu, sampler.peakThreads.load(), sampler.peakMiB.load(),
              o.success() ? "success" : (o.failure ? o.failure->subcode.c_str() : "failure"));
        QVERIFY2(o.success() == c.succeeds, c.name);
      }
  }

  void aPlanStoppedFromOutsideStopsPromptlyWithTheCodeAsked() {
    SolidPtr holes = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    const MeshPayload mesh = engine_->meshFromSolid(holes, {}, "block");  // a plan of about 4 s
    for (int run = 1; run <= 3; ++run) {
      {  // cancelled after 1 s (CRAFT_CANCEL_MS: another time, for finding what a cancel at that moment does)
        const int cancelAfterMs = std::getenv("CRAFT_CANCEL_MS") ? std::atoi(std::getenv("CRAFT_CANCEL_MS")) : 1000;
        CancellationToken token;
        MasterMoldEngineHooks hooks;
        hooks.cancel = token;
        Sampler sampler;
        const double cpu0 = processCpuSeconds();
        std::atomic<std::chrono::steady_clock::rep> cancelledAt{0};
        std::thread canceller([&] {
          std::this_thread::sleep_for(std::chrono::milliseconds(cancelAfterMs));
          cancelledAt = std::chrono::steady_clock::now().time_since_epoch().count();
          token.cancel();
        });
        // a cancel reaches the caller as an exception (planTwoPartMasters throws CodedError("cancelled")), not as an outcome
        std::string how = "returned";
        try {
          (void)planTwoPartMasters(*engine_, seedFor(mesh, "block"), MasterProcessProfile{}, hooks);
        } catch (const CodedError& e) {
          how = std::string("threw ") + e.code();
        }
        const auto end = std::chrono::steady_clock::now();
        canceller.join();
        const double latency = std::chrono::duration<double>(end - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(cancelledAt.load()))).count();
        qInfo("RESULT cancel | run %d | stopped %6.3f s after the cancel | cpu %6.3f s | threads peak %2d | %s", run, latency, processCpuSeconds() - cpu0, sampler.peakThreads.load(), how.c_str());
        QVERIFY(how == "threw cancelled");
      }
      {  // a deadline 1.5 s ahead
        MasterMoldEngineHooks hooks;
        hooks.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        Sampler sampler;
        const double cpu0 = processCpuSeconds();
        const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, "block"), MasterProcessProfile{}, hooks);
        const double over = std::chrono::duration<double>(std::chrono::steady_clock::now() - *hooks.deadline).count();
        qInfo("RESULT deadline | run %d | ended %6.3f s after the deadline | cpu %6.3f s | threads peak %2d | %s", run, over, processCpuSeconds() - cpu0, sampler.peakThreads.load(), o.success() ? "success" : (o.failure ? o.failure->subcode.c_str() : "failure"));
        QVERIFY(!o.success() && o.failure && o.failure->subcode == "deadline");  // a budget that ends the search is the budget's failure, whatever the reserve kept from it
        QVERIFY(over < 0.5);
      }
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterResources)
#include "tst_master_resources.moc"
