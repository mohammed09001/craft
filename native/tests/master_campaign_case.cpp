// Step 096: one case of the performance campaign, planned once in this process, one line of JSON out. The same source is built at the baseline commit and at the head (it uses only what both have:
// `planTwoPartMasters` and the progress hook; the counters and the deadline are used where the commit has them), so the campaign compares the same input, the same budget and the same measurements.
//
//   master_campaign_case <case> [budgetMs [maxThreads]]    the cases are listed by `master_campaign_case --list`
//
// It reads its own process (working set and private bytes with their peaks, CPU seconds, a thread count sampled every 10 ms for the peak), and prints: the case, a hash of the input mesh, the outcome
// (success, refusal with its subcode, timeout, unverified, other), wall milliseconds, the stage clock (when each stage began), the kernel counts (calls, Booleans, imports, exports) where the commit
// has the counting engine (-1 where it has not), and the delivered size in bytes. The runner (scripts/native/master/run_campaign.ps1) starts one process per run, so every run is a fresh process, and
// adds what only a parent can read: the GPU counters of the process.

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

#if __has_include("CountingMeshEngine.h")
#include "CountingMeshEngine.h"
#define CRAFT_CAMPAIGN_COUNTING 1
#endif
#if __has_include("master/MasterContext.h")
#define CRAFT_CAMPAIGN_DEADLINE 1  // the commit has the job deadline (step 013) and the plan's own reserve
#endif

using namespace craft;
using namespace craft::fixtures;

namespace {

constexpr double kPi = 3.14159265358979323846;

MeshPayload knifeEdgeLens(double radius, int rings, int segments, double floorAmp, double period, double thickness) {
  MeshPayload m;
  const auto under = [&](double x, double y) { return floorAmp * std::sin(x / period) * std::sin(y / period); };
  m.positions.insert(m.positions.end(), {0, 0, under(0, 0) + thickness, 0, 0, under(0, 0)});
  std::vector<std::vector<std::uint32_t>> top(static_cast<std::size_t>(rings + 1)), bottom(static_cast<std::size_t>(rings + 1));
  for (int k = 1; k <= rings; ++k) {
    const double r = radius * k / rings, t = thickness * (1 - (r / radius) * (r / radius));
    for (int j = 0; j < segments; ++j) {
      const double a = 2 * kPi * j / segments, x = r * std::cos(a), y = r * std::sin(a);
      top[static_cast<std::size_t>(k)].push_back(static_cast<std::uint32_t>(m.vertexCount()));
      m.positions.insert(m.positions.end(), {x, y, under(x, y) + t});
      if (k == rings) { bottom[static_cast<std::size_t>(k)].push_back(top[static_cast<std::size_t>(k)].back()); continue; }
      bottom[static_cast<std::size_t>(k)].push_back(static_cast<std::uint32_t>(m.vertexCount()));
      m.positions.insert(m.positions.end(), {x, y, under(x, y)});
    }
  }
  const auto tri = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { m.indices.insert(m.indices.end(), {a, b, c}); };
  for (int j = 0; j < segments; ++j) {
    const std::size_t k1 = static_cast<std::size_t>((j + 1) % segments), j0 = static_cast<std::size_t>(j);
    tri(0, top[1][j0], top[1][k1]);
    tri(1, bottom[1][k1], bottom[1][j0]);
    for (int k = 1; k < rings; ++k) {
      const std::size_t a = static_cast<std::size_t>(k), b = a + 1;
      tri(top[a][j0], top[b][j0], top[b][k1]); tri(top[a][j0], top[b][k1], top[a][k1]);
      tri(bottom[a][j0], bottom[b][k1], bottom[b][j0]); tri(bottom[a][j0], bottom[a][k1], bottom[b][k1]);
    }
  }
  return m;
}

struct Case {
  std::string name;
  MeshPayload mesh;
};

std::vector<Case> cases(IMeshGeometryEngine& engine) {
  SolidPtr holes = engine.box({{-15, -15, -15}, {15, 15, 15}});
  holes = engine.subtract(holes, engine.cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
  holes = engine.subtract(holes, engine.cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
  const SolidPtr cup = engine.subtract(engine.cylinder(14, 22, 48, {0, 0, 1}, {0, 0, 0}), engine.cylinder(12.5, 21, 48, {0, 0, 1}, {0, 0, 1.5}));
  MeshPayload turned = frustum(18, 9, 30, 48);
  rotate(turned, 1, 2, 3, 47);
  return {{"box", box(30, 20, 40)},
          {"frustum-turned", turned},
          {"frustum-12k", subdivided(frustum(18, 9, 30, 48), 3)},
          {"spool", lathe({{0, 0}, {10, 0}, {10, 3}, {4, 5}, {4, 10}, {10, 12}, {10, 15}, {0, 15}}, 48)},
          {"wavy-plate", wavyPlate(20, 24, 4, 6, 3)},
          {"knife-edge-lens", knifeEdgeLens(22, 12, 48, 4, 6, 3.5)},
          {"block-three-piece", engine.meshFromSolid(holes, {}, "block")},
          {"cup-refusal", engine.meshFromSolid(cup, {}, "cup")},
          {"block-timeout", engine.meshFromSolid(holes, {}, "block")}};
}

std::uint64_t hashOf(const MeshPayload& m) {
  std::uint64_t h = 1469598103934665603ull;
  for (const double v : m.positions) {
    std::uint64_t b;
    std::memcpy(&b, &v, sizeof b);
    h = (h ^ b) * 1099511628211ull;
  }
  for (const std::uint32_t i : m.indices) h = (h ^ i) * 1099511628211ull;
  return h;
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

double cpuSeconds() {
#ifdef _WIN32
  FILETIME c, e, k, u;
  if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
  const auto t = [](const FILETIME& f) { return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
  return t(k) + t(u);
#else
  return 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  auto engine = createManifoldMeshEngine();
  std::vector<Case> all = cases(*engine);
  if (argc >= 2 && std::string(argv[1]) == "--list") {
    for (const Case& c : all) std::printf("%s\n", c.name.c_str());
    return 0;
  }
  if (argc < 2) {
    std::fprintf(stderr, "usage: master_campaign_case <case> [budgetMs] | --list\n");
    return 0;
  }
  const std::string want = argv[1];
  const int budgetMs = argc >= 3 ? std::atoi(argv[2]) : 0;
  const int maxThreads = argc >= 4 ? std::atoi(argv[3]) : 0;
  const Case* chosen = nullptr;
  for (const Case& c : all)
    if (c.name == want) chosen = &c;
  if (!chosen) {
    std::fprintf(stderr, "unknown case %s\n", want.c_str());
    return 2;
  }

  std::atomic<bool> stop{false};
  std::atomic<int> peakThreads{0};
  std::thread sampler([&] {
    while (!stop.load()) {
      peakThreads = std::max(peakThreads.load(), threadsNow());
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });

  std::vector<std::pair<std::string, double>> stages;
  const auto t0 = std::chrono::steady_clock::now();
  const auto sinceStart = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
  MasterMoldEngineHooks hooks;
  hooks.onStage = [&](const MasterMoldProgressStage& s) {
    if (stages.empty() || stages.back().first != s.stage) stages.emplace_back(s.stage, sinceStart());
  };
#ifdef CRAFT_CAMPAIGN_DEADLINE
  if (maxThreads > 0) hooks.maxThreads = maxThreads;
  if (budgetMs > 0) hooks.deadline = t0 + std::chrono::milliseconds(budgetMs);
#endif
  long long calls = -1, booleans = -1, imports = -1, exports = -1;
  const MasterSeedSnapshot seed = seedFor(chosen->mesh, chosen->name);
  MasterMoldOutcome outcome;
  std::string thrown;
  const double cpu0 = cpuSeconds();
#ifdef CRAFT_CAMPAIGN_COUNTING
  CountingMeshEngine counting(createManifoldMeshEngine());
  try {
    outcome = planTwoPartMasters(counting, seed, MasterProcessProfile{}, hooks);
  } catch (const std::exception& e) {
    thrown = e.what();
  }
  calls = booleans = imports = exports = 0;
  for (const auto& [stage, row] : counting.table()->snapshot())
    for (std::size_t k = 0; k < row.size(); ++k) {
      calls += static_cast<long long>(row[k].calls);
      const EngineOp op = static_cast<EngineOp>(k);
      if (op == EngineOp::Union || op == EngineOp::Intersect || op == EngineOp::Subtract) booleans += static_cast<long long>(row[k].calls);
      if (op == EngineOp::SolidFromMesh) imports += static_cast<long long>(row[k].calls);
      if (op == EngineOp::MeshFromSolid) exports += static_cast<long long>(row[k].calls);
    }
#else
  try {
    outcome = planTwoPartMasters(*engine, seed, MasterProcessProfile{}, hooks);
  } catch (const std::exception& e) {
    thrown = e.what();
  }
#endif
  const double wallMs = sinceStart();
  const double cpu = cpuSeconds() - cpu0;
  stop = true;
  sampler.join();

  std::string kind;
  if (!thrown.empty()) kind = "other:" + thrown;
  else if (outcome.success()) kind = "success";
  else if (outcome.failure && outcome.failure->subcode == "deadline") kind = "timeout";
  else if (outcome.code == MasterOutcomeCode::UnresolvedVerification) kind = "unverified:" + (outcome.failure ? outcome.failure->subcode : std::string());
  else kind = "refusal:" + std::string(masterOutcomeCodeName(outcome.code)) + "/" + (outcome.failure ? outcome.failure->subcode : std::string());

  double workingMiB = 0, peakWorkingMiB = 0, privateMiB = 0, peakPrivateMiB = 0;
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX m{};
  m.cb = sizeof m;
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) {
    workingMiB = static_cast<double>(m.WorkingSetSize) / 1048576.0;
    peakWorkingMiB = static_cast<double>(m.PeakWorkingSetSize) / 1048576.0;
    privateMiB = static_cast<double>(m.PrivateUsage) / 1048576.0;
    peakPrivateMiB = static_cast<double>(m.PeakPagefileUsage) / 1048576.0;
  }
#endif
  unsigned long long delivered = 0;
  if (outcome.plan) {
    for (const MasterTool& t : outcome.plan->masters) delivered += t.mesh.positions.size() * sizeof(double) + t.mesh.indices.size() * sizeof(std::uint32_t);
    for (const VirtualWorkingHalf& h : outcome.plan->halves) delivered += h.mesh.positions.size() * sizeof(double) + h.mesh.indices.size() * sizeof(std::uint32_t);
  }
  std::string stageText;
  for (const auto& [name, at] : stages) stageText += (stageText.empty() ? "" : ",") + std::string("[\"") + name + "\"," + std::to_string(at) + "]";
  std::printf("{\"case\":\"%s\",\"triangles\":%zu,\"inputHash\":\"%016llx\",\"budgetMs\":%d,\"outcome\":\"%s\",\"wallMs\":%.1f,\"cpuS\":%.3f,\"workingSetMiB\":%.1f,\"peakWorkingSetMiB\":%.1f,\"privateMiB\":%.1f,\"peakPrivateMiB\":%.1f,"
              "\"threadPeak\":%d,\"kernelCalls\":%lld,\"booleans\":%lld,\"imports\":%lld,\"exports\":%lld,\"deliveredBytes\":%llu,\"stages\":[%s]}\n",
              chosen->name.c_str(), chosen->mesh.triangleCount(), static_cast<unsigned long long>(hashOf(chosen->mesh)), budgetMs, kind.c_str(), wallMs, cpu, workingMiB, peakWorkingMiB, privateMiB, peakPrivateMiB,
              peakThreads.load(), calls, booleans, imports, exports, delivered, stageText.c_str());
  return 0;
}
