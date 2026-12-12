// Step 042: what the all-pairs census costs in memory and time, and whether what it says depends on the grid or the number of directions it is given. The census marks, for each of D directions,
// the mold voxels that cannot leave along it (one bit per voxel), and counts for every pair of directions the voxels blocked along both: D(D+1)/2 pairs, V/64 words each, D masks of V/8 bytes
// held at once. Here the grid (voxels along the longest side) and D are varied over shapes whose answer is known, the peak private memory of the process is sampled while the census runs,
// and the verdict (is mold trapped for every pair of directions? for the best opposite pair?) is compared across the settings.

#include <QtTest>

#include <atomic>
#include <chrono>
#include <thread>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterCoverage.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Measured {
  CoverageAnalysis a;
  double ms = 0;
  double peakMiB = 0;
};

Measured measure(const MeshPayload& mesh, int resolution, int directions) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  std::atomic<bool> running{true};
  std::atomic<std::uint64_t> peak{0};
  const std::uint64_t base = processPrivateBytes();
  std::thread sampler([&] {
    while (running.load()) {
      std::uint64_t now = processPrivateBytes(), seen = peak.load();
      while (now > seen && !peak.compare_exchange_weak(seen, now)) {}
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });
  Measured m;
  const auto t0 = std::chrono::steady_clock::now();
  m.a = analyzeTwoDirectionCoverage(positions, mesh.indices, 5.0, resolution, directions, {});
  m.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  running = false;
  sampler.join();
  m.peakMiB = peak.load() > base ? static_cast<double>(peak.load() - base) / (1024.0 * 1024.0) : 0.0;
  return m;
}

}  // namespace

class TstMasterCensusScaling : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void theCostGrowsAsTheMasksAndThePairsDoAndTheVerdictDoesNotMove() {
    struct Shape {
      const char* name;
      MeshPayload mesh;
      bool trappedForEveryPair;  // known: an enclosed cavity
    };
    const SolidPtr hollow = engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0}));
    const std::vector<Shape> shapes{{"sphere", sphere(25, 24, 48), false},
                                    {"torus", torus(20, 5, 48, 24), false},
                                    {"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48), false},
                                    {"wavy plate", wavyPlate(20, 24, 4, 6, 3), false},
                                    {"hollow ball", engine_->meshFromSolid(hollow, {}, "hollow ball"), true}};
    struct Setting {
      int resolution, directions;
    };
    const Setting settings[] = {{64, 96}, {96, 96}, {128, 96}, {160, 96}, {128, 48}, {128, 192}};
    for (const Shape& s : shapes) {
      std::vector<bool> trappedEverywhere;
      for (const Setting& st : settings) {
        const Measured m = measure(s.mesh, st.resolution, st.directions);
        const double voxels = std::pow(static_cast<double>(st.resolution), 3);
        const double masksMiB = static_cast<double>(m.a.directions) * voxels / 8.0 / (1024.0 * 1024.0);
        const bool everywhere = m.a.best.trappedMm3 > 0.0001 * m.a.moldVolumeMm3;
        trappedEverywhere.push_back(everywhere);
        qInfo("%-11s grid %3d, %3d directions (%3d, %5d pairs): %6.0f ms, peak +%5.1f MiB (masks alone about %5.1f MiB); best any pair %.4f %%, best opposite %.4f %%, %d pocket(s): trapped for every pair? %s",
              s.name, st.resolution, st.directions, m.a.directions, m.a.pairs, m.ms, m.peakMiB, masksMiB, 100 * m.a.best.trappedFraction, 100 * m.a.bestOpposing.trappedFraction, m.a.trappedComponents,
              everywhere ? "yes" : "no");
      }
      for (const bool e : trappedEverywhere) QVERIFY2(e == s.trappedForEveryPair, (std::string(s.name) + ": the verdict changes with the grid or the directions").c_str());
    }
  }

  void aCensusThatWouldNotFitTheMemoryLimitIsMadeOnACoarserGridAndSaysTheSame() {
    const SolidPtr hollow = engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0}));
    const MeshPayload mesh = engine_->meshFromSolid(hollow, {}, "hollow ball");
    const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
    const CoverageAnalysis roomy = analyzeTwoDirectionCoverage(positions, mesh.indices, 5.0, 128, 96, {});
    QVERIFY(roomy.note.empty());
    // room for about 12 MiB of masks and maps: the grid of 128 needs 36, so the grid is reduced until it fits
    MasterMoldEngineHooks tight;
    tight.memoryLimitBytes = processPrivateBytes() + 15ull * 1024 * 1024;
    const CoverageAnalysis reduced = analyzeTwoDirectionCoverage(positions, mesh.indices, 5.0, 128, 96, tight);
    QVERIFY2(reduced.ran, "the census was not made");
    QVERIFY2(reduced.note.find("instead of 128") != std::string::npos, reduced.note.c_str());
    QVERIFY(reduced.voxelMm > roomy.voxelMm);
    QVERIFY(reduced.best.trappedMm3 > 0.0001 * reduced.moldVolumeMm3);  // the verdict: trapped for every pair
    QVERIFY(std::fabs(reduced.best.trappedFraction - roomy.best.trappedFraction) < 0.005);
    qInfo("grid 128 voxel %.3f mm, best pair %.4f %%; within the limit voxel %.3f mm, best pair %.4f %% (%s)", roomy.voxelMm, 100 * roomy.best.trappedFraction, reduced.voxelMm, 100 * reduced.best.trappedFraction, reduced.note.c_str());
  }
};

QTEST_GUILESS_MAIN(TstMasterCensusScaling)
#include "tst_master_census_scaling.moc"
