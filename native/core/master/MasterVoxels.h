#pragma once

// The voxel grid shared by the release census and the split planner: a solid mask of a closed product and, for a direction, the mold voxels whose ray along it
// leaves the grid without meeting a solid voxel.

#include <array>
#include <cstdint>
#include <vector>

#include "master/MasterEngine.h"

namespace craft::voxels {

struct Grid {
  int n[3] = {0, 0, 0};
  double origin[3] = {0, 0, 0};
  double voxel = 1;
  std::size_t count() const { return static_cast<std::size_t>(n[0]) * static_cast<std::size_t>(n[1]) * static_cast<std::size_t>(n[2]); }
  std::size_t index(int x, int y, int z) const { return (static_cast<std::size_t>(z) * static_cast<std::size_t>(n[1]) + static_cast<std::size_t>(y)) * static_cast<std::size_t>(n[0]) + static_cast<std::size_t>(x); }
  double centre(int axis, int i) const { return origin[axis] + (i + 0.5) * voxel; }
};

/// Solid voxels: centre inside the product (an x-parallel line through every column of voxel centres, filled between its crossings).
std::vector<std::uint8_t> voxelise(const Grid& g, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const MasterMoldEngineHooks& hooks);

/// Voxels of the mold (not solid) whose ray along `d` leaves the grid without meeting a solid voxel. The ray between two layers may pass through either of the two
/// voxels it lies between (in each of the other two axes), which leans the answer toward "free".
std::vector<std::uint8_t> freeAlong(const Grid& g, const std::vector<std::uint8_t>& solid, const std::array<double, 3>& d);

}  // namespace craft::voxels
