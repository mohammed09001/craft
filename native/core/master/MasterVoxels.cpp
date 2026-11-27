#include "master/MasterVoxels.h"

#include <algorithm>
#include <cmath>

namespace craft::voxels {

namespace {
void throwIfCancelled(const MasterMoldEngineHooks& hooks) {
  if (hooks.cancel.isCancelled()) throw CodedError("cancelled", "Master Mold generation was cancelled.");
}
}  // namespace

/// Solid voxels: centre inside the product, found by filling between the crossings of each x-parallel line through a column of voxel centres.
std::vector<std::uint8_t> voxelise(const Grid& g, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const MasterMoldEngineHooks& hooks) {
  std::vector<std::vector<float>> crossings(static_cast<std::size_t>(g.n[1]) * static_cast<std::size_t>(g.n[2]));
  // Sample the lines a hair off the voxel centres so that a line never runs along an edge shared by two triangles (it would be counted twice).
  const double jitterY = 0.01234 * g.voxel, jitterZ = 0.00771 * g.voxel;
  const std::size_t tc = indices.size() / 3;
  for (std::size_t t = 0; t < tc; ++t) {
    if ((t & 0xFFFF) == 0) throwIfCancelled(hooks);
    double p[3][3];
    for (int k = 0; k < 3; ++k)
      for (int a = 0; a < 3; ++a) p[k][a] = positions[3 * indices[3 * t + static_cast<std::size_t>(k)] + static_cast<std::size_t>(a)];
    const double minY = std::min({p[0][1], p[1][1], p[2][1]}), maxY = std::max({p[0][1], p[1][1], p[2][1]});
    const double minZ = std::min({p[0][2], p[1][2], p[2][2]}), maxZ = std::max({p[0][2], p[1][2], p[2][2]});
    const int y0 = std::max(0, static_cast<int>(std::ceil((minY - jitterY - g.origin[1]) / g.voxel - 0.5))), y1 = std::min(g.n[1] - 1, static_cast<int>(std::floor((maxY - jitterY - g.origin[1]) / g.voxel - 0.5)));
    const int z0 = std::max(0, static_cast<int>(std::ceil((minZ - jitterZ - g.origin[2]) / g.voxel - 0.5))), z1 = std::min(g.n[2] - 1, static_cast<int>(std::floor((maxZ - jitterZ - g.origin[2]) / g.voxel - 0.5)));
    // Barycentric set-up in the yz plane.
    const double ay = p[1][1] - p[0][1], az = p[1][2] - p[0][2], by = p[2][1] - p[0][1], bz = p[2][2] - p[0][2];
    const double det = ay * bz - az * by;
    if (det == 0) continue;
    for (int z = z0; z <= z1; ++z)
      for (int y = y0; y <= y1; ++y) {
        const double qy = g.centre(1, y) + jitterY - p[0][1], qz = g.centre(2, z) + jitterZ - p[0][2];
        const double u = (qy * bz - qz * by) / det, v = (ay * qz - az * qy) / det;
        if (u < 0 || v < 0 || u + v > 1) continue;
        crossings[static_cast<std::size_t>(z) * static_cast<std::size_t>(g.n[1]) + static_cast<std::size_t>(y)].push_back(static_cast<float>(p[0][0] + u * (p[1][0] - p[0][0]) + v * (p[2][0] - p[0][0])));
      }
  }
  std::vector<std::uint8_t> solid(g.count(), 0);
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y) {
      std::vector<float>& xs = crossings[static_cast<std::size_t>(z) * static_cast<std::size_t>(g.n[1]) + static_cast<std::size_t>(y)];
      std::sort(xs.begin(), xs.end());
      for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
        const int x0 = std::max(0, static_cast<int>(std::ceil((xs[i] - g.origin[0]) / g.voxel - 0.5)));
        const int x1 = std::min(g.n[0] - 1, static_cast<int>(std::floor((xs[i + 1] - g.origin[0]) / g.voxel - 0.5)));
        for (int x = x0; x <= x1; ++x) solid[g.index(x, y, z)] = 1;
      }
    }
  return solid;
}

/// Voxels whose ray along `d` leaves the grid without meeting a solid voxel, found layer by layer from the far end. The ray between two layers may pass
/// through either of the two voxels it lies between (in each of the other two axes), which leans the answer toward "free".
std::vector<std::uint8_t> freeAlong(const Grid& g, const std::vector<std::uint8_t>& solid, const std::array<double, 3>& d) {
  int major = 0;
  for (int a = 1; a < 3; ++a)
    if (std::fabs(d[static_cast<std::size_t>(a)]) > std::fabs(d[static_cast<std::size_t>(major)])) major = a;
  const int minorA = (major + 1) % 3, minorB = (major + 2) % 3;
  const int sign = d[static_cast<std::size_t>(major)] > 0 ? 1 : -1;
  const double slopeA = d[static_cast<std::size_t>(minorA)] / std::fabs(d[static_cast<std::size_t>(major)]), slopeB = d[static_cast<std::size_t>(minorB)] / std::fabs(d[static_cast<std::size_t>(major)]);
  const int offA[2] = {static_cast<int>(std::floor(slopeA)), static_cast<int>(std::ceil(slopeA))}, offB[2] = {static_cast<int>(std::floor(slopeB)), static_cast<int>(std::ceil(slopeB))};
  const int countA = offA[0] == offA[1] ? 1 : 2, countB = offB[0] == offB[1] ? 1 : 2;
  std::vector<std::uint8_t> freeVox(g.count(), 0);
  const int start = sign > 0 ? g.n[major] - 1 : 0, stop = sign > 0 ? -1 : g.n[major];
  for (int k = start; k != stop; k -= sign) {
    for (int b = 0; b < g.n[minorB]; ++b)
      for (int a = 0; a < g.n[minorA]; ++a) {
        int c[3];
        c[major] = k;
        c[minorA] = a;
        c[minorB] = b;
        const std::size_t here = g.index(c[0], c[1], c[2]);
        if (solid[here]) continue;
        const int nk = k + sign;
        bool freeRay = nk < 0 || nk >= g.n[major];
        for (int ia = 0; ia < countA && !freeRay; ++ia)
          for (int ib = 0; ib < countB && !freeRay; ++ib) {
            const int na = a + offA[ia], nb = b + offB[ib];
            if (na < 0 || na >= g.n[minorA] || nb < 0 || nb >= g.n[minorB]) { freeRay = true; break; }  // slipped out of the grid sideways: escaped
            int n[3];
            n[major] = nk;
            n[minorA] = na;
            n[minorB] = nb;
            if (freeVox[g.index(n[0], n[1], n[2])]) freeRay = true;
          }
        if (freeRay) freeVox[here] = 1;
      }
  }
  return freeVox;
}

}  // namespace craft::voxels
