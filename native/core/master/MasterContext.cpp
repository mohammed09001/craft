#include "master/MasterContext.h"

#include <algorithm>
#include <cstring>

#include "master/MasterTolerances.h"

namespace craft {

std::uint64_t PlanningContext::fingerprintOf(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices) {
  // FNV-1a over the bytes of the vertices and the triangles, and their counts: the same mesh in the same order gives the same figure, any other (almost certainly) another.
  std::uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](const void* data, std::size_t bytes) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
  };
  const std::uint64_t counts[2] = {positions.size(), indices.size()};
  mix(counts, sizeof counts);
  mix(positions.data(), positions.size() * sizeof(float));
  mix(indices.data(), indices.size() * sizeof(std::uint32_t));
  return h;
}

std::shared_ptr<const PlanningContext> PlanningContext::create(const MasterSeedSnapshot& received, const MasterSeedSnapshot& prepared) {
  std::shared_ptr<PlanningContext> c(new PlanningContext());
  c->received_.vertexCount = received.sourceMesh.positions.size() / 3;
  c->received_.triangleCount = received.sourceMesh.indices.size() / 3;
  c->received_.fingerprint = fingerprintOf(received.sourceMesh.positions, received.sourceMesh.indices);
  c->received_.bounds = received.sourceBounds;
  c->positions_ = prepared.sourceMesh.positions;
  c->indices_ = prepared.sourceMesh.indices;
  c->fingerprint_ = fingerprintOf(c->positions_, c->indices_);
  c->bounds_ = prepared.sourceBounds;
  const std::size_t vc = c->positions_.size() / 3;
  for (std::size_t i = 0; i < vc; ++i)
    for (std::size_t a = 0; a < 3; ++a) c->centroid_[a] += c->positions_[3 * i + a] / static_cast<double>(vc);
  return c;
}

const planner::TriSet& PlanningContext::triangles() const {
  std::call_once(trianglesOnce_, [this] {
    triangles_ = planner::buildTriSet(positions_, indices_);
    ++triangleBuilds_;
  });
  return triangles_;
}

const TriangleTree<float>& PlanningContext::tree() const {
  std::call_once(treeOnce_, [this] {
    tree_ = std::make_unique<TriangleTree<float>>(positions_.data(), indices_.data(), indices_.size() / 3);
    ++treeBuilds_;
  });
  return *tree_;
}

const ThinFeatures& PlanningContext::thinFeatures() const {
  std::call_once(thinOnce_, [this] {
    MeshPayload part;
    part.positions.assign(positions_.begin(), positions_.end());
    part.indices = indices_;
    thin_ = findThinFeatures(part, kThinFeatureLimitMm);
    ++thinBuilds_;
  });
  return thin_;
}

double PlanningContext::featureScaleMm() const {
  const ThinFeatures& t = thinFeatures();
  double scale = kThinFeatureLimitMm;
  if (t.walls > 0 && t.thinnestWallMm > 0) scale = std::min(scale, t.thinnestWallMm);
  if (t.gaps > 0 && t.narrowestGapMm > 0) scale = std::min(scale, t.narrowestGapMm);
  return scale;
}

bool PlanningContext::describes(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices) const {
  return positions.size() == positions_.size() && indices.size() == indices_.size() && fingerprintOf(positions, indices) == fingerprint_ && positions == positions_ && indices == indices_;
}

}  // namespace craft
