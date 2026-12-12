// Step 008: one real planning trace with its counters and their units. A plan of each kind (flat, curved, three-piece) is run under the counting kernel engine and the process is read before and
// after (Windows: working set and private bytes, peak of each, threads, process CPU time); the trace says, per plan and per stage, wall milliseconds, kernel calls by kind, triangles through
// the kernel, Booleans, imports and exports, candidates built (from the plan's schedule line), the size of what was delivered (masters, halves, in bytes) and the plan's failure subcode when
// it has one. The report is written to CRAFT_TRACE_REPORT when that is set, and is checked here for what it must hold. Limits: one process (the application's worker is a second process the
// test does not start); GPU use is not measured by this program.

#include <QtTest>

#include <chrono>
#include <cstdio>
#include <map>
#include <sstream>

#ifdef _WIN32
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include "CountingMeshEngine.h"
#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct ProcessReading {
  double workingSetMiB = 0, peakWorkingSetMiB = 0, privateMiB = 0, peakPrivateMiB = 0, cpuSeconds = 0;
  int threads = 0;
};

ProcessReading readProcess() {
  ProcessReading r;
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX m{};
  m.cb = sizeof m;
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) {
    r.workingSetMiB = static_cast<double>(m.WorkingSetSize) / 1048576.0;
    r.peakWorkingSetMiB = static_cast<double>(m.PeakWorkingSetSize) / 1048576.0;
    r.privateMiB = static_cast<double>(m.PrivateUsage) / 1048576.0;
    r.peakPrivateMiB = static_cast<double>(m.PeakPagefileUsage) / 1048576.0;  // the peak commit: the peak of private bytes
  }
  FILETIME created, exited, kernel, user;
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
    const auto ticks = [](const FILETIME& f) { return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
    r.cpuSeconds = ticks(kernel) + ticks(user);
  }
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    THREADENTRY32 t{};
    t.dwSize = sizeof t;
    for (BOOL ok = Thread32First(snap, &t); ok; ok = Thread32Next(snap, &t))
      if (t.th32OwnerProcessID == GetCurrentProcessId()) ++r.threads;
    CloseHandle(snap);
  }
#endif
  return r;
}

std::uint64_t meshBytes(const MeshPayload& m) { return m.positions.size() * sizeof(double) + m.indices.size() * sizeof(std::uint32_t); }

}  // namespace

class TstMasterTraceReport : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void aTraceOfEachKindOfPlanCarriesItsCountersAndUnits() {
    SolidPtr holes = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    holes = engine_->subtract(holes, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    const SolidPtr cup = engine_->subtract(engine_->cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine_->cylinder(12.5, 21, 48, {0, 0, 1}, {0, 0, 1.5}));
    struct Case {
      const char* name;
      MeshPayload mesh;
      bool succeeds = true;
    };
    const std::vector<Case> cases{{"frustum (flat seam)", frustum(18, 9, 30, 48)},
                                  {"wavy plate (curved seam)", wavyPlate(20, 24, 4, 6, 3)},
                                  {"block with two holes (three-piece)", engine_->meshFromSolid(holes, {}, "block")},
                                  {"cup, wall 1.5 mm (refused: no inlet)", engine_->meshFromSolid(cup, {}, "cup"), false}};
    std::ostringstream report;
    report << "# master planning trace, one process. units: wall in ms, memory in MiB, cpu in s, sizes in bytes; kernel counts are calls (c) and milliseconds (ms)\n";
    for (const Case& c : cases) {
      CountingMeshEngine counting(createManifoldMeshEngine());
      counting.table()->setLargeThreshold(c.mesh.triangleCount());
      std::vector<std::pair<std::string, double>> stages;  // stage and the elapsed ms at which it began
      MasterMoldEngineHooks hooks;
      hooks.onStage = [&](const MasterMoldProgressStage& s) {
        counting.table()->setStage(s.stage);
        if (stages.empty() || stages.back().first != s.stage) stages.emplace_back(s.stage, s.elapsedMs);
      };
      const ProcessReading before = readProcess();
      const auto t0 = std::chrono::steady_clock::now();
      const MasterMoldOutcome o = planTwoPartMasters(counting, seedFor(c.mesh, c.name), MasterProcessProfile{}, hooks);
      const double wallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      const ProcessReading after = readProcess();
      QVERIFY2(o.success() == c.succeeds, c.name);
      if (!c.succeeds) {
        QVERIFY(o.failure);
        report << "plan \"" << c.name << "\": " << c.mesh.triangleCount() << " triangles in; outcome " << static_cast<int>(o.code) << " subcode " << o.failure->subcode << "; wall " << wallMs << " ms; process cpu "
               << after.cpuSeconds - before.cpuSeconds << " s; threads " << after.threads << "; working set " << after.workingSetMiB << " MiB (peak of the process " << after.peakWorkingSetMiB << ")\n";
        QVERIFY(!o.failure->subcode.empty());
        continue;
      }
      report << "plan \"" << c.name << "\": " << c.mesh.triangleCount() << " triangles in; outcome success; wall " << wallMs << " ms; process cpu " << after.cpuSeconds - before.cpuSeconds << " s; threads " << after.threads
             << " (at the end); working set " << after.workingSetMiB << " MiB (peak of the process " << after.peakWorkingSetMiB << "); private bytes " << after.privateMiB << " MiB (peak " << after.peakPrivateMiB << ")\n";
      std::uint64_t exported = 0;
      for (const MasterTool& t : o.plan->masters) exported += meshBytes(t.mesh);
      for (const VirtualWorkingHalf& h : o.plan->halves) exported += meshBytes(h.mesh);
      report << "  delivered: " << o.plan->masters.size() << " masters and " << o.plan->halves.size() << " halves, " << exported << " bytes of mesh (double positions and 32-bit indices)\n";
      for (const std::string& l : o.plan->searchLog)
        if (l.rfind("schedule:", 0) == 0) report << "  candidates: " << l << "\n";
      std::uint64_t calls = 0, booleans = 0, imports = 0, exports = 0, trianglesThrough = 0;
      for (const auto& [stage, row] : counting.table()->snapshot()) {
        std::ostringstream line;
        std::uint64_t stageCalls = 0;
        double stageMs = 0;
        for (std::size_t k = 0; k < row.size(); ++k) {
          if (row[k].calls == 0) continue;
          line << " " << engineOpName(static_cast<EngineOp>(k)) << " " << row[k].calls << "c/" << 1e3 * row[k].seconds() << "ms";
          stageCalls += row[k].calls;
          stageMs += 1e3 * row[k].seconds();
          trianglesThrough += row[k].trianglesIn + row[k].trianglesOut;
          const EngineOp op = static_cast<EngineOp>(k);
          if (op == EngineOp::Union || op == EngineOp::Intersect || op == EngineOp::Subtract) booleans += row[k].calls;
          if (op == EngineOp::SolidFromMesh) imports += row[k].calls;
          if (op == EngineOp::MeshFromSolid) exports += row[k].calls;
        }
        calls += stageCalls;
        report << "  stage " << stage << ": " << stageCalls << " kernel calls, " << stageMs << " ms in the kernel;" << line.str() << "\n";
      }
      report << "  totals: " << calls << " kernel calls, " << booleans << " Booleans, " << imports << " imports, " << exports << " exports, " << trianglesThrough << " triangles through the kernel (in plus out)\n";
      for (std::size_t i = 0; i < stages.size(); ++i)
        report << "  stage clock: " << stages[i].first << " began at " << stages[i].second << " ms" << (i + 1 < stages.size() ? "" : "") << "\n";
      QVERIFY(calls > 0 && booleans > 0 && imports > 0 && exports > 0);
      QVERIFY(!stages.empty());
#ifdef _WIN32
      QVERIFY2(after.peakWorkingSetMiB > 1 && after.threads >= 1 && after.cpuSeconds > 0, "the process could not be read");
#endif
    }
    qInfo("%s", report.str().c_str());
    if (const char* path = std::getenv("CRAFT_TRACE_REPORT")) {
      FILE* f = std::fopen(path, "w");
      QVERIFY(f);
      std::fputs(report.str().c_str(), f);
      std::fclose(f);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterTraceReport)
#include "tst_master_trace_report.moc"
