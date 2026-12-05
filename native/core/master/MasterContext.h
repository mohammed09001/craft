#pragma once

// The per-job geometry of one planning run (step 033): what the planner knows about the mesh it plans, made once, never changed, and shared by everything that plans from it.
//
// Two meshes are kept apart. The RECEIVED mesh is what the job was given: the context records its counts, bounds and fingerprint and does not hold it (the caller's seed stays the caller's).
// The PREPARED mesh is what is planned: the received mesh after a repair that moves no point (a face listed twice, a face turned inward), a merge of overlapping bodies, or a rebuilt
// skin; the context owns a copy of it. When no repair was needed the two are the same mesh (`repaired()` is false and the fingerprints agree).
//
// Everything derived from the prepared mesh is a property of the context, built when first asked for and then for good: the triangles with their unit normals, the tree for ray and
// distance queries, the thin features. A context is immutable: it has no setter, cannot be copied, and is handed out as a shared pointer to a const object, so a result computed from it
// cannot go stale. A different mesh is a different context: `describes()` says whether a mesh is the one the context was made from, which is the whole of invalidation.
// Lifetime: the context owns what it hands out; a reference taken from it is good as long as a shared pointer to it is held, whatever became of the seed it was made from.

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "geometry/TriangleTree.h"
#include "master/MasterPlanning.h"
#include "master/MasterTwoPart.h"
#include "master/PlannerCommon.h"

namespace craft {

class PlanningContext {
 public:
  /// What the job was given (not the mesh itself).
  struct Received {
    std::size_t vertexCount = 0, triangleCount = 0;
    std::uint64_t fingerprint = 0;
    Bounds3 bounds;
  };

  /// `prepared` is the mesh to plan (its positions and indices are copied); `received` the seed as it came in, from which only the counts, bounds and fingerprint are taken.
  static std::shared_ptr<const PlanningContext> create(const MasterSeedSnapshot& received, const MasterSeedSnapshot& prepared);

  PlanningContext(const PlanningContext&) = delete;
  PlanningContext& operator=(const PlanningContext&) = delete;

  const Received& received() const { return received_; }
  /// True when the mesh planned is not the mesh received.
  bool repaired() const { return fingerprint_ != received_.fingerprint; }

  // The prepared mesh and what is known of it without any work.
  const std::vector<float>& positions() const { return positions_; }
  const std::vector<std::uint32_t>& indices() const { return indices_; }
  std::size_t triangleCount() const { return indices_.size() / 3; }
  std::uint64_t fingerprint() const { return fingerprint_; }
  const Bounds3& bounds() const { return bounds_; }
  /// The mean of the vertices (what the planner balances the halves about).
  const std::array<double, 3>& centroid() const { return centroid_; }

  // Built on first use, once, whichever threads ask first; a reference to them stays good as long as the context does.
  const planner::TriSet& triangles() const;
  const TriangleTree<float>& tree() const;
  const ThinFeatures& thinFeatures() const;
  /// The smallest thin wall or gap of the prepared mesh under `kThinFeatureLimitMm`, or that limit when there is none: nothing thinner than this was found.
  double featureScaleMm() const;

  /// True only for the mesh this context was made from (same vertices, same triangles, same order): the test for a result that may be reused.
  bool describes(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices) const;
  static std::uint64_t fingerprintOf(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices);

  /// How many times each lazily built part was built (1 once it has been asked for, whatever the number of asks and threads; 0 before): for the tests of the contract.
  int triangleBuilds() const { return triangleBuilds_.load(); }
  int treeBuilds() const { return treeBuilds_.load(); }
  int thinFeatureBuilds() const { return thinBuilds_.load(); }

 private:
  PlanningContext() = default;

  Received received_;
  std::vector<float> positions_;
  std::vector<std::uint32_t> indices_;
  std::uint64_t fingerprint_ = 0;
  Bounds3 bounds_;
  std::array<double, 3> centroid_{};

  mutable std::once_flag trianglesOnce_, treeOnce_, thinOnce_;
  mutable planner::TriSet triangles_;
  mutable std::unique_ptr<TriangleTree<float>> tree_;
  mutable ThinFeatures thin_;
  mutable std::atomic<int> triangleBuilds_{0}, treeBuilds_{0}, thinBuilds_{0};
};

}  // namespace craft
