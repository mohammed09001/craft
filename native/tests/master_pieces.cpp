// Development tool (not registered with CTest): plans masters for an STL that one pair of masters cannot cast, cutting it into pieces as needed.
// Usage: master_pieces model.stl out_dir [max_depth]
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <tuple>

#include "ManifoldMeshEngine.h"
#include "master/MasterPlanning.h"
#include "master/MasterTwoPart.h"
#include "stl/Stl.h"

using namespace craft;

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const int maxDepth = argc > 3 ? std::atoi(argv[3]) : 4;
  const auto read = stl::readFile(argv[1]);
  const auto& p = read.soup.positions;
  MeshPayload mesh;
  std::map<std::tuple<float, float, float>, std::uint32_t> ids;
  for (std::size_t i = 0; i + 2 < p.size(); i += 3) {
    const auto key = std::make_tuple(p[i], p[i + 1], p[i + 2]);
    auto it = ids.find(key);
    if (it == ids.end()) {
      it = ids.emplace(key, static_cast<std::uint32_t>(mesh.positions.size() / 3)).first;
      mesh.positions.insert(mesh.positions.end(), {p[i], p[i + 1], p[i + 2]});
    }
    mesh.indices.push_back(it->second);
  }
  Bounds3 b = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (int a = 0; a < 3; ++a) {
      b.min[a] = std::min(b.min[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
      b.max[a] = std::max(b.max[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
    }
  MasterSeedInput input;
  auto& g = input.sourcePartGeometry;
  g.modelId = "model";
  g.positions = mesh.positions;
  g.indices = mesh.indices;
  g.transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  g.localBounds = b;
  g.geometryVersion = "geom";
  input.projectRevision = "rev-1";
  if (const char* printer = std::getenv("CRAFT_PRINTER")) {  // "x,y,z" build volume in mm, as the app's printer settings do
    double x = 0, y = 0, z = 0;
    if (std::sscanf(printer, "%lf,%lf,%lf", &x, &y, &z) == 3) input.printerBuildVolume = Point3{x, y, z};
  }
  const MasterSeedSnapshot seed = worldMeshFromSnapshot(buildMasterMoldSeedSnapshot(input));
  const auto engine = createManifoldMeshEngine();
  std::filesystem::create_directories(argv[2]);
  const auto started = std::chrono::steady_clock::now();
  MasterMoldEngineHooks hooks;
  hooks.onStage = [&](const MasterMoldProgressStage& s) { std::fprintf(stderr, "[%7.1f s] %s: %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(), s.stage.c_str(), s.detail.value_or("").c_str()); };
  const std::vector<MasterPiece> pieces = planMasterPieces(*engine, seed, MasterProcessProfile{}, hooks, maxDepth);
  int ok = 0;
  for (const MasterPiece& piece : pieces) {
    if (piece.outcome.success()) {
      ++ok;
      std::printf("piece %-12s OK    bbox %.0f..%.0f x %.0f..%.0f x %.0f..%.0f\n", piece.id.c_str(), piece.bounds.min.x, piece.bounds.max.x, piece.bounds.min.y, piece.bounds.max.y, piece.bounds.min.z, piece.bounds.max.z);
      const MasterMoldPlan& plan = *piece.outcome.plan;
      std::printf("    seam: %s\n", plan.seam.description.c_str());
      for (const std::string& w : plan.warnings) std::printf("    warning: %.360s\n", w.c_str());
      for (const MasterTool& t : plan.masters) std::printf("    %s: %d triangles, volume %.0f mm^3, closed solid %s\n", t.name.c_str(), t.facts.triangleCount, t.facts.volumeMm3, t.facts.watertight && t.facts.manifold && t.facts.componentCount == 1 ? "yes" : "NO");
      for (std::size_t m = 0; m < plan.masters.size(); ++m)
        stl::writeBinary(std::filesystem::path(argv[2]) / (piece.id + "_master" + (m == 0 ? "A" : "B") + ".stl"), plan.masters[m].mesh);
    } else {
      std::printf("piece %-12s FAIL  %.260s\n", piece.id.c_str(), piece.outcome.failure ? piece.outcome.failure->message.c_str() : "(piece too small or could not be cut)");
      if (piece.outcome.failure) for (const std::string& d : piece.outcome.failure->diagnostics) std::printf("    | %.420s\n", d.c_str());
    }
  }
  std::printf("%d of %zu pieces planned in %.1f s\n", ok, pieces.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
  return ok == static_cast<int>(pieces.size()) ? 0 : 1;
}
