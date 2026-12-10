#include "master/MasterExportedRelease.h"

#include <cmath>

namespace craft::planner {

namespace {

/// A rotation taking the unit vector `from` to +z, as a function on points.
std::function<V3(const V3&)> rotationToZ(const Point3& from) {
  const double fx = from.x, fy = from.y, fz = from.z;
  const double c = fz;  // from . (0, 0, 1)
  double R[3][3];
  if (c > 1 - 1e-12) {
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) R[i][j] = i == j ? 1 : 0;
  } else if (c < -1 + 1e-12) {
    const double d[3][3] = {{1, 0, 0}, {0, -1, 0}, {0, 0, -1}};  // a half turn about x
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) R[i][j] = d[i][j];
  } else {
    // axis = from x z = (fy, -fx, 0), rotation by the angle between them (Rodrigues)
    const double vx = fy, vy = -fx, vz = 0;
    const double K[3][3] = {{0, -vz, vy}, {vz, 0, -vx}, {-vy, vx, 0}};
    const double k = 1 / (1 + c);
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        double kk = 0;
        for (int m = 0; m < 3; ++m) kk += K[i][m] * K[m][j];
        R[i][j] = (i == j ? 1 : 0) + K[i][j] + kk * k;
      }
  }
  return [R0 = std::array<double, 9>{R[0][0], R[0][1], R[0][2], R[1][0], R[1][1], R[1][2], R[2][0], R[2][1], R[2][2]}](const V3& p) {
    return V3{R0[0] * p[0] + R0[1] * p[1] + R0[2] * p[2], R0[3] * p[0] + R0[4] * p[1] + R0[5] * p[2], R0[6] * p[0] + R0[7] * p[1] + R0[8] * p[2]};
  };
}

}  // namespace

std::optional<MasterFailure> verifyExportedRelease(IMeshGeometryEngine& engine, const std::vector<VirtualWorkingHalf>& halves, const std::vector<MasterTool>& masters, const MeshPayload& product, double toleranceMm,
                                                   const MasterMoldEngineHooks& hooks, const ExportedSweep& sweep, const ExportedRecord& record) {
  const auto label = [](const std::string& what) { return what + ", on the exported meshes"; };
  // ---- 076: each cast half out of its own master, in the master's frame, along +z ----
  for (std::size_t i = 0; i < halves.size() && i < masters.size(); ++i) {
    throwIfCancelled(hooks);
    const std::array<double, 16>& t = masters[i].printFromModel;  // column-major, model -> manufacturing frame
    const MeshPayload cast = mapMesh(halves[i].mesh, [&](const V3& p) {
      return V3{t[0] * p[0] + t[4] * p[1] + t[8] * p[2] + t[12], t[1] * p[0] + t[5] * p[1] + t[9] * p[2] + t[13], t[2] * p[0] + t[6] * p[1] + t[10] * p[2] + t[14]};
    });
    const SolidPtr moving = engine.solidFromMesh(cast, toleranceMm, "Exported cast half");
    if (auto f = record(MasterReleaseStage::MasterToWorkingMold, masters[i].id, halves[i].releaseDirection, sweep(moving, cast, 1, {&masters[i].mesh}), label(halves[i].name + " out of " + masters[i].name))) return f;
  }
  // ---- 077: the assembled halves come apart and the product leaves, in the model frame, each motion rotated to +z ----
  const auto motion = [&](const MeshPayload& mover, const Point3& direction, const std::vector<const MeshPayload*>& obstacles, MasterReleaseStage stage, MasterToolId subject, const std::string& what) -> std::optional<MasterFailure> {
    throwIfCancelled(hooks);
    const std::function<V3(const V3&)> turn = rotationToZ(direction);
    const MeshPayload movingTurned = mapMesh(mover, turn);
    std::vector<MeshPayload> turned;
    turned.reserve(obstacles.size());
    for (const MeshPayload* o : obstacles) turned.push_back(mapMesh(*o, turn));
    std::vector<const MeshPayload*> pointers;
    for (const MeshPayload& m : turned) pointers.push_back(&m);
    const SolidPtr moving = engine.solidFromMesh(movingTurned, toleranceMm, "Exported moving body");
    return record(stage, subject, direction, sweep(moving, movingTurned, 1, pointers), label(what));
  };
  const Point3 up = halves[0].releaseDirection, down = halves[1].releaseDirection;
  if (halves.size() == 2) {
    if (auto f = motion(halves[0].mesh, up, {&halves[1].mesh, &product}, MasterReleaseStage::WorkingMoldAssembly, MasterToolId::A, "working half A off half B and the product")) return f;
    if (auto f = motion(halves[1].mesh, down, {&halves[0].mesh, &product}, MasterReleaseStage::WorkingMoldAssembly, MasterToolId::B, "working half B off half A and the product")) return f;
  } else {
    // Three or more pieces come out in the plan's order (steps 075 and 077): half A along its direction off everything, each side core along its own off half B, the product and the other cores, and half B
    // last, off the product.
    std::vector<const MeshPayload*> everything{&product};
    for (std::size_t j = 1; j < halves.size(); ++j) everything.push_back(&halves[j].mesh);
    if (auto f = motion(halves[0].mesh, up, everything, MasterReleaseStage::WorkingMoldAssembly, MasterToolId::A, "working half A off the other pieces and the product")) return f;
    for (std::size_t k = 2; k < halves.size(); ++k) {
      std::vector<const MeshPayload*> others{&product, &halves[1].mesh};
      // the cores still in place are obstacles, and those that leave along the same way (earlier or not); a core that has already come out along another way is not
      for (std::size_t j = 2; j < halves.size(); ++j) {
        const Point3 dk = halves[k].releaseDirection, dj = halves[j].releaseDirection;
        const bool sameWay = dk.x * dj.x + dk.y * dj.y + dk.z * dj.z > 1 - 1e-9;
        if (j != k && (j > k || sameWay)) others.push_back(&halves[j].mesh);
      }
      if (auto f = motion(halves[k].mesh, halves[k].releaseDirection, others, MasterReleaseStage::WorkingMoldAssembly, halves[k].id, halves[k].name + " off half B, the product and the other cores")) return f;
    }
    if (auto f = motion(halves[1].mesh, down, {&product}, MasterReleaseStage::WorkingMoldAssembly, MasterToolId::B, "working half B off the product")) return f;
  }
  // the product leaves half B the way half B does not (the opposite of B's direction) and half A the opposite of A's: for two halves that leave in opposite senses these are `up` and `down`
  const Point3 backOfB{-down.x, -down.y, -down.z}, backOfA{-up.x, -up.y, -up.z};
  if (auto f = motion(product, backOfB, {&halves[1].mesh}, MasterReleaseStage::ProductRelease, MasterToolId::A, "product out of half B")) return f;
  const bool opposed = up.x * down.x + up.y * down.y + up.z * down.z < -1 + 1e-6;  // halves that leave in two directions: the product out of half A is half A off the product (certified above), not a second sweep
  if (opposed)
    if (auto f = motion(product, backOfA, {&halves[0].mesh}, MasterReleaseStage::ProductRelease, MasterToolId::B, "product out of half A")) return f;
  return std::nullopt;
}

}  // namespace craft::planner
