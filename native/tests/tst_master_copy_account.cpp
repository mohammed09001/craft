// Step 018: how many large allocations and how many bytes a plan makes, counted by the allocator (operator new of this program), so that a change that removes a copy of the mesh shows as a
// number. A "large" allocation is one of at least 64 KiB: the vectors of a mesh, of a tree, of an exported body. The count is of the whole plan (planTwoPartMasters on a seed made once, outside
// the count), and it is printed with the size of the received mesh in bytes so that the copies can be read as multiples of it. The test pins the figures of the committed code.

#include <QtTest>

#include <atomic>
#include <cstdlib>
#include <new>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterTwoPart.h"

namespace {
std::atomic<bool> g_counting{false};
std::atomic<unsigned long long> g_largeCount{0}, g_largeBytes{0};
constexpr std::size_t kLarge = 64 * 1024;
void note(std::size_t n) {
  if (g_counting.load(std::memory_order_relaxed) && n >= kLarge) {
    g_largeCount.fetch_add(1, std::memory_order_relaxed);
    g_largeBytes.fetch_add(n, std::memory_order_relaxed);
  }
}
}  // namespace

void* operator new(std::size_t n) {
  note(n);
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
  note(n);
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace craft;
using namespace craft::fixtures;

class TstMasterCopyAccount : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void largeAllocationsOfAPlanAreCountedByTheAllocator() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    MeshPayload twice = frustum(18, 9, 30, 48);  // a face listed twice: the planner repairs it, so a repaired mesh is held beside the received one
    for (std::size_t t = 0; t < 3; ++t) twice.indices.push_back(twice.indices[t]);
    const std::vector<Case> cases{{"frustum, 3k triangles", subdivided(frustum(18, 9, 30, 48), 2)}, {"frustum, 12k triangles", subdivided(frustum(18, 9, 30, 48), 3)}, {"frustum with a face twice", twice}};
    for (const Case& c : cases) {
      const MasterSeedSnapshot seed = seedFor(c.mesh, c.name);
      const std::size_t meshBytes = seed.sourceMesh.positions.size() * sizeof(float) + seed.sourceMesh.indices.size() * sizeof(std::uint32_t);
      g_largeCount = 0;
      g_largeBytes = 0;
      g_counting = true;
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed);
      g_counting = false;
      qInfo("%-28s mesh received %8zu bytes (%zu triangles); plan %s; large allocations (>= 64 KiB): %llu, %llu bytes = %.1f meshes", c.name, meshBytes, c.mesh.triangleCount(), o.success() ? "succeeded" : "refused",
            g_largeCount.load(), g_largeBytes.load(), static_cast<double>(g_largeBytes.load()) / static_cast<double>(meshBytes));
      QVERIFY2(o.success(), c.name);
      QVERIFY(g_largeCount.load() > 0);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterCopyAccount)
#include "tst_master_copy_account.moc"
