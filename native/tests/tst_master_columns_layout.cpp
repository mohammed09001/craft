// Step 085: the column builder's data layout. `rankAxesByTrappedMold` casts a ray down every column of a grid for each axis of a set; the crossings of a column are collected, sorted and kept in one
// compact array (offsets and heights). This test (1) digests everything the ranking reports for several meshes and axes, to the last bit of every double, so that a change of layout that changes any
// result is seen (the digest is pinned), and (2) counts the allocations of the ranking of a dense mesh (the allocator of this program is counted: every size) and its time, printed so that the
// layouts can be compared.

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <new>

#include "MasterFixtureMeshes.h"
#include "master/MasterSplit.h"

namespace {
std::atomic<bool> g_counting{false};
std::atomic<unsigned long long> g_allocs{0}, g_bytes{0};
}  // namespace

void* operator new(std::size_t n) {
  if (g_counting.load(std::memory_order_relaxed)) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    g_bytes.fetch_add(n, std::memory_order_relaxed);
  }
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace craft;
using namespace craft::fixtures;

namespace {
std::uint64_t mix(std::uint64_t h, double v) {
  std::uint64_t bits;
  std::memcpy(&bits, &v, sizeof bits);
  return (h ^ bits) * 1099511628211ull;
}
std::uint64_t digestOf(const std::vector<AxisTrap>& traps) {
  std::uint64_t h = 1469598103934665603ull;
  for (const AxisTrap& t : traps) {
    for (const double v : {t.axis.x, t.axis.y, t.axis.z, t.trappedMm3, t.trappedFraction, t.witnessGapMm, t.witnessAt.x, t.witnessAt.y, t.witnessAt.z, t.hairlineMm3, t.cellMm, static_cast<double>(t.witnessedColumns),
                           static_cast<double>(t.columnsHit), static_cast<double>(t.oddColumns), static_cast<double>(t.refinedColumns)})
      h = mix(h, v);
  }
  return h;
}
std::vector<float> floats(const MeshPayload& m) { return std::vector<float>(m.positions.begin(), m.positions.end()); }
}  // namespace

class TstMasterColumnsLayout : public QObject {
  Q_OBJECT

 private slots:
  void everyResultOfTheRankingIsPinnedToTheLastBit() {
    MeshPayload turned = frustum(18, 9, 30, 48);
    rotate(turned, 1, 2, 3, 47);
    const std::vector<std::pair<const char*, MeshPayload>> meshes{{"box", box(30, 20, 40)}, {"frustum, turned", turned}, {"wavy plate", wavyPlate(20, 24, 4, 6, 3)}, {"dimpled blob", dimpledBlob(48)}};
    const std::vector<Point3> axes = sampleHemisphere(40);
    std::uint64_t all = 1469598103934665603ull;
    for (const auto& [name, mesh] : meshes) {
      const std::vector<float> p = floats(mesh);
      for (const int factor : {1, 3}) {
        ColumnOptions options;
        options.refineFactor = factor;
        const std::uint64_t d = digestOf(rankAxesByTrappedMold(p, mesh.indices, axes, 64, MasterMoldEngineHooks{}, options));
        qInfo("digest %-16s refine %d: %016llx", name, factor, static_cast<unsigned long long>(d));
        all = (all ^ d) * 1099511628211ull;
      }
    }
    qInfo("digest of all: %016llx", static_cast<unsigned long long>(all));
    // Pinned to the digest of the implementation before the layout was changed (per-column vectors), reproduced to the last bit by the compact one. A build on another compiler or platform may round
    // differently and then names its own digest in CRAFT_COLUMNS_DIGEST.
    const char* expect = std::getenv("CRAFT_COLUMNS_DIGEST");
    QCOMPARE(QString::asprintf("%016llx", static_cast<unsigned long long>(all)), QString(expect ? expect : "0f407499c28a9a7b"));
  }

  void theAllocationsAndTimeOfTheRankingOfADenseMeshAreCounted() {
    const MeshPayload mesh = subdivided(frustum(18, 9, 30, 48), 3);  // 12,288 triangles
    const std::vector<float> p = floats(mesh);
    const std::vector<Point3> axes = sampleHemisphere(102);
    for (int run = 0; run < 3; ++run) {
      g_allocs = 0;
      g_bytes = 0;
      g_counting = true;
      const auto t0 = std::chrono::steady_clock::now();
      const std::vector<AxisTrap> r = rankAxesByTrappedMold(p, mesh.indices, axes, 80, MasterMoldEngineHooks{}, {});
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      g_counting = false;
      qInfo("ranking of %zu axes at 80 columns, %zu triangles: %.0f ms; %llu allocations, %.1f MiB allocated in all", r.size(), mesh.triangleCount(), ms, g_allocs.load(), static_cast<double>(g_bytes.load()) / 1048576.0);
      QVERIFY(!r.empty());
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterColumnsLayout)
#include "tst_master_columns_layout.moc"
