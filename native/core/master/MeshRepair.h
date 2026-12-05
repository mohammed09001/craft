#pragma once

// Repairs that leave no doubt about the intended shape: no vertex is moved, added or merged; only which triangles are listed and which way they face.
//   - a triangle listed twice (the same welded corners, the same winding) is listed once;
//   - triangles facing the other way from the rest of their closed body are reversed, when the rest clearly dominates by area (a cavity's inward shell is a
//     body of its own and keeps its orientation).
// Anything else (a hole, an edge shared by more than two faces, a body whose two orientations are comparable) is left alone: closing or choosing would
// decide what the part is.

#include <cstdint>
#include <optional>
#include <vector>

namespace craft {

struct MeshRepair {
  std::vector<std::uint32_t> indices;  // over the unchanged positions
  int duplicatesRemoved = 0;
  int facesReversed = 0;
  double reversedAreaMm2 = 0;
};

/// nullopt when there is nothing to repair this way, or when the result would still not be a closed, consistently oriented surface.
std::optional<MeshRepair> repairUnambiguousDefects(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices);

}  // namespace craft
