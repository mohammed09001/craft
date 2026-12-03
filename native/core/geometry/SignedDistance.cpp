#include "geometry/SignedDistance.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

#include "geometry/TriangleTree.h"

namespace craft {

namespace {

using V = std::array<double, 3>;

V normalize(const V& a) {
  const double length = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
  return {a[0] / length, a[1] / length, a[2] / length};
}

// Same three directions as rayDirections in meshBvh.ts.
const std::array<V, 3>& rayDirections() {
  static const std::array<V, 3> kDirs = {
      normalize({1, std::sqrt(0.5), std::sqrt(3.0) / 3}),
      normalize({std::sqrt(2.0) / 5, 1, std::sqrt(5.0) / 7}),
      normalize({std::sqrt(7.0) / 9, std::sqrt(3.0) / 4, 1}),
  };
  return kDirs;
}

}  // namespace

// The mesh's own acceleration structure is the shared TriangleTree (geometry/TriangleTree.h): this holds the quantized coordinates it reads and nothing else of the mesh.
struct SignedDistanceField::Impl {
  std::vector<double> positions;       // float32-quantized, as the reference builds its Float32BufferAttribute
  std::vector<std::uint32_t> indices;
  std::unique_ptr<TriangleTree<double>> tree;
  double epsilon = kDefaultSurfaceEpsilonMm;

  int uniqueForwardCrossings(const V& o, const V& d) const {
    thread_local std::vector<double> hits;  // reused: avoids an allocation per ray
    hits.clear();
    tree->rayCast(o, d, kRayIntersectionEpsilonMm, [&](std::uint32_t, double t) {
      hits.push_back(t);
      return true;
    });
    std::sort(hits.begin(), hits.end());
    int unique = 0;
    double previous = -std::numeric_limits<double>::infinity();
    for (double distance : hits) {
      if (distance - previous > kRayIntersectionEpsilonMm) {
        ++unique;
        previous = distance;
      }
    }
    return unique;
  }
};

SignedDistanceField::SignedDistanceField(const MeshPayload& mesh, double surfaceEpsilonMm)
    : impl_(std::make_unique<Impl>()) {
  if (mesh.positions.size() % 3 != 0 || mesh.indices.size() % 3 != 0) {
    throw std::invalid_argument("Mesh payload is malformed.");
  }
  if (mesh.positions.empty() || mesh.indices.empty()) {
    throw std::invalid_argument("Mesh payload is empty.");
  }
  if (!std::isfinite(surfaceEpsilonMm) || surfaceEpsilonMm <= 0) {
    throw std::invalid_argument("Signed-distance surface epsilon must be positive.");
  }
  impl_->epsilon = surfaceEpsilonMm;
  for (const std::uint32_t i : mesh.indices)
    if (i * 3ull + 2 >= mesh.positions.size()) throw std::invalid_argument("Mesh payload is malformed.");
  impl_->positions.resize(mesh.positions.size());
  for (std::size_t i = 0; i < mesh.positions.size(); ++i) impl_->positions[i] = double(float(mesh.positions[i]));
  impl_->indices = mesh.indices;
  impl_->tree = std::make_unique<TriangleTree<double>>(impl_->positions.data(), impl_->indices.data(), impl_->indices.size() / 3);
}

SignedDistanceField::~SignedDistanceField() = default;
SignedDistanceField::SignedDistanceField(SignedDistanceField&&) noexcept = default;
SignedDistanceField& SignedDistanceField::operator=(SignedDistanceField&&) noexcept = default;

std::size_t SignedDistanceField::triangleCount() const { return impl_->tree->triangleCount(); }

double SignedDistanceField::distanceToSurface(const Point3& p) const {
  if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
    throw std::invalid_argument("Signed-distance query point is invalid.");
  }
  return std::sqrt(impl_->tree->nearest({p.x, p.y, p.z}).distanceSquared);
}

bool SignedDistanceField::isInside(const Point3& p) const {
  // A point outside the mesh bounding box is outside: every ray crosses the
  // surface an even number of times, so no vote can be "inside".
  const AlignedBox root = impl_->tree->bounds();
  if (p.x < root.lo[0] || p.x > root.hi[0] || p.y < root.lo[1] || p.y > root.hi[1] || p.z < root.lo[2] || p.z > root.hi[2]) {
    return false;
  }
  // Majority of three: once two rays agree the third cannot change the result.
  const auto& dirs = rayDirections();
  const V origin{p.x, p.y, p.z};
  const bool first = impl_->uniqueForwardCrossings(origin, dirs[0]) % 2 == 1;
  const bool second = impl_->uniqueForwardCrossings(origin, dirs[1]) % 2 == 1;
  if (first == second) return first;
  return impl_->uniqueForwardCrossings(origin, dirs[2]) % 2 == 1;
}

double SignedDistanceField::signedDistanceBanded(const Point3& p, double band) const {
  if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
    throw std::invalid_argument("Signed-distance query point is invalid.");
  }
  const auto found = impl_->tree->nearest({p.x, p.y, p.z}, band * band);
  if (found.triangle == TriangleTree<double>::kNone) return isInside(p) ? band : -band;  // nothing within the band
  const double distance = std::sqrt(found.distanceSquared);
  if (distance <= impl_->epsilon) return 0;
  return isInside(p) ? distance : -distance;
}

double SignedDistanceField::signedDistance(const Point3& p) const {
  const double distance = distanceToSurface(p);
  if (distance <= impl_->epsilon) return 0;
  return isInside(p) ? distance : -distance;
}

}  // namespace craft
