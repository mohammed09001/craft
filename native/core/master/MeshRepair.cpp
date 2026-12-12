#include "master/MeshRepair.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

#include "master/MasterPlanning.h"

namespace craft {

namespace {
/// The orientation of the majority must be at least this share of a body's area before the rest is reversed.
constexpr double kClearMajority = 2.0 / 3.0;
}  // namespace

std::optional<MeshRepair> repairUnambiguousDefects(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices) {
  const std::size_t vertexCount = positions.size() / 3;
  if (indices.size() < 3 || indices.size() % 3 != 0 || vertexCount == 0) return std::nullopt;
  for (const std::uint32_t i : indices)
    if (i >= vertexCount) return std::nullopt;
  const std::vector<std::int32_t> weld = weldedVertexIds(positions, vertexCount, weldToleranceMmFor(boundsOfPositions(positions, vertexCount)));

  MeshRepair out;
  std::set<std::array<std::int32_t, 3>> seen;  // corners rotated so the smallest comes first: the winding stays part of the key
  std::vector<std::array<std::uint32_t, 3>> faces;
  for (std::size_t t = 0; t < indices.size() / 3; ++t) {
    const std::array<std::uint32_t, 3> f{indices[3 * t], indices[3 * t + 1], indices[3 * t + 2]};
    std::array<std::int32_t, 3> w{weld[f[0]], weld[f[1]], weld[f[2]]};
    if (w[0] != w[1] && w[1] != w[2] && w[2] != w[0]) {
      std::rotate(w.begin(), std::min_element(w.begin(), w.end()), w.end());
      if (!seen.insert(w).second) {
        ++out.duplicatesRemoved;
        continue;
      }
    }
    faces.push_back(f);
  }

  // Every edge of a closed manifold is shared by exactly two faces; a face collapsed by the weld has no edges to speak of and is left as it is.
  struct Use { std::uint32_t face; bool forward; };
  std::map<std::pair<std::int32_t, std::int32_t>, std::vector<Use>> edges;
  std::vector<char> collapsed(faces.size(), 0);
  for (std::size_t t = 0; t < faces.size(); ++t) {
    const std::int32_t w[3] = {weld[faces[t][0]], weld[faces[t][1]], weld[faces[t][2]]};
    if (w[0] == w[1] || w[1] == w[2] || w[2] == w[0]) {
      collapsed[t] = 1;
      continue;
    }
    for (int k = 0; k < 3; ++k) {
      const std::int32_t a = w[k], b = w[(k + 1) % 3];
      edges[{std::min(a, b), std::max(a, b)}].push_back({static_cast<std::uint32_t>(t), a < b});
    }
  }
  std::vector<std::vector<std::pair<std::uint32_t, bool>>> neighbours(faces.size());  // (face, they disagree about the winding)
  for (const auto& [edge, uses] : edges) {
    if (uses.size() != 2) return std::nullopt;
    const bool disagree = uses[0].forward == uses[1].forward;  // consistent neighbours run along their shared edge in opposite senses
    neighbours[uses[0].face].push_back({uses[1].face, disagree});
    neighbours[uses[1].face].push_back({uses[0].face, disagree});
  }

  const auto areaOf = [&](std::size_t t) {
    double p[3][3];
    for (std::size_t k = 0; k < 3; ++k)
      for (std::size_t a = 0; a < 3; ++a) p[k][a] = positions[3 * faces[t][k] + a];
    const double u[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, v[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
    return 0.5 * std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]);
  };
  std::vector<int> side(faces.size(), -1);
  for (std::size_t seed = 0; seed < faces.size(); ++seed) {
    if (collapsed[seed] || side[seed] != -1) continue;
    std::vector<std::uint32_t> body{static_cast<std::uint32_t>(seed)};
    side[seed] = 0;
    double area[2] = {0, 0};
    for (std::size_t head = 0; head < body.size(); ++head) {
      const std::uint32_t t = body[head];
      area[side[t]] += areaOf(t);
      for (const auto& [other, disagree] : neighbours[t]) {
        const int wanted = disagree ? 1 - side[t] : side[t];
        if (side[other] == -1) {
          side[other] = wanted;
          body.push_back(other);
        } else if (side[other] != wanted) {
          return std::nullopt;  // no consistent orientation exists
        }
      }
    }
    if (area[0] > 0 && area[1] > 0) {
      const int major = area[0] >= area[1] ? 0 : 1;
      if (area[major] < kClearMajority * (area[0] + area[1])) return std::nullopt;
      for (const std::uint32_t t : body) {
        if (side[t] == major) continue;
        std::swap(faces[t][1], faces[t][2]);
        ++out.facesReversed;
        out.reversedAreaMm2 += areaOf(t);
      }
    }
  }
  if (out.duplicatesRemoved == 0 && out.facesReversed == 0) return std::nullopt;
  out.indices.reserve(faces.size() * 3);
  for (const auto& f : faces) out.indices.insert(out.indices.end(), f.begin(), f.end());
  return out;
}

}  // namespace craft
