#pragma once

// One immutable acceleration structure over the triangles of a mesh, for every spatial question the Master Mold and the distance-field offset ask of one:
//   - which triangles' boxes overlap a box          (queryBox: the broad phase of the self-intersection pass, the inlet search, thin features)
//   - the nearest triangle to a point, and how far   (nearest: the signed distance of the cavity offset)
//   - every triangle a ray crosses, and where        (rayCast: the inside/outside vote of the signed distance)
//
// It replaces two trees that were built separately over the same triangles (a box tree over boxes the callers had made, and the signed distance's own tree over a copy of
// every triangle). It stores nodes and one index order and nothing of the mesh: the coordinates are read where they are (`positions` and `indices` are NOT copied, so they
// must outlive the tree), the triangles' boxes are made from them as needed. Built once, then read only: any number of threads may query it at once.
//
// Boxes are closed: touching counts. Distances are exact (the closest point of a triangle, Ericson 5.1.5), not bounds; a ray is intersected with the triangles themselves
// (Moller-Trumbore, both sides), not their boxes. Visitors return true to go on and false to stop. Building takes an optional `checkpoint` that is called now and then and
// may throw (the planner's cancellation and time and memory limits do): the tree is then not built and nothing is left behind.

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <cstring>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <vector>

namespace craft {

struct AlignedBox {
  std::array<double, 3> lo{}, hi{};
  bool overlaps(const AlignedBox& o) const {
    return lo[0] <= o.hi[0] && o.lo[0] <= hi[0] && lo[1] <= o.hi[1] && o.lo[1] <= hi[1] && lo[2] <= o.hi[2] && o.lo[2] <= hi[2];
  }
  double distanceSquared(const std::array<double, 3>& p) const {
    double sum = 0;
    for (std::size_t a = 0; a < 3; ++a) {
      const double d = std::max({lo[a] - p[a], 0.0, p[a] - hi[a]});
      sum += d * d;
    }
    return sum;
  }
};

namespace trianglegeometry {

using V = std::array<double, 3>;
inline V sub(const V& a, const V& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline V add(const V& a, const V& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline V mul(const V& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
inline double dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V cross(const V& a, const V& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }

/// The closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
inline V closestPoint(const V& p, const V& a, const V& b, const V& c) {
  const V ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0 && d2 <= 0) return a;
  const V bp = sub(p, b);
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return b;
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) return add(a, mul(ab, d1 / (d1 - d3)));
  const V cp = sub(p, c);
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return c;
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) return add(a, mul(ac, d2 / (d2 - d6)));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return add(b, mul(sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
  const double denom = 1.0 / (va + vb + vc);
  return add(a, add(mul(ab, vb * denom), mul(ac, vc * denom)));
}

/// Moller-Trumbore, both sides. True when the line through `origin` along `dir` crosses triangle abc, with `t` the signed distance along it (in units of `dir`).
inline bool rayTriangle(const V& origin, const V& dir, const V& a, const V& b, const V& c, double& t) {
  const V e1 = sub(b, a), e2 = sub(c, a);
  const V p = cross(dir, e2);
  const double det = dot(e1, p);
  if (std::fabs(det) < 1e-14) return false;
  const double inv = 1.0 / det;
  const V s = sub(origin, a);
  const double u = dot(s, p) * inv;
  if (u < 0 || u > 1) return false;
  const V q = cross(s, e1);
  const double v = dot(dir, q) * inv;
  if (v < 0 || u + v > 1) return false;
  t = dot(e2, q) * inv;
  return true;
}

/// Does the forward ray (t >= 0) meet the box?
inline bool rayHitsBox(const V& o, const V& d, const AlignedBox& box) {
  double tmin = 0, tmax = std::numeric_limits<double>::infinity();
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (std::fabs(d[axis]) < 1e-300) {
      if (o[axis] < box.lo[axis] || o[axis] > box.hi[axis]) return false;
      continue;
    }
    double t0 = (box.lo[axis] - o[axis]) / d[axis];
    double t1 = (box.hi[axis] - o[axis]) / d[axis];
    if (t0 > t1) std::swap(t0, t1);
    tmin = std::max(tmin, t0);
    tmax = std::min(tmax, t1);
    if (tmin > tmax) return false;
  }
  return true;
}

}  // namespace trianglegeometry

/// A count of the trees built, for the measurement of what a job builds more than once (step 084). Off unless a program turns it on: a flag read per tree, nothing else. A tree is identified, for the
/// count, by its triangle count and a hash of the first triangles' coordinates, which is enough to see the same mesh built again and is not an identity.
struct TriangleTreeLedger {
  struct Entry {
    std::uint64_t builds = 0;
    std::size_t triangles = 0;
  };
  static std::atomic<bool>& enabled() {
    static std::atomic<bool> on{false};
    return on;
  }
  static std::mutex& mutex() {
    static std::mutex m;
    return m;
  }
  static std::map<std::uint64_t, Entry>& entries() {
    static std::map<std::uint64_t, Entry> e;
    return e;
  }
  static void clear() {
    const std::lock_guard<std::mutex> lock(mutex());
    entries().clear();
  }
  template <class Real>
  static void note(const Real* positions, const std::uint32_t* indices, std::size_t triangleCount) {
    if (!enabled().load(std::memory_order_relaxed) || triangleCount == 0) return;
    std::uint64_t h = 1469598103934665603ull ^ triangleCount;
    for (std::size_t t = 0; t < std::min<std::size_t>(triangleCount, 64); ++t)
      for (int k = 0; k < 3; ++k) {
        const Real* p = positions + 3 * static_cast<std::size_t>(indices[3 * t + static_cast<std::size_t>(k)]);
        for (int c = 0; c < 3; ++c) {
          const double v = static_cast<double>(p[c]);
          std::uint64_t bits;
          std::memcpy(&bits, &v, sizeof bits);
          h = (h ^ bits) * 1099511628211ull;
        }
      }
    const std::lock_guard<std::mutex> lock(mutex());
    Entry& e = entries()[h];
    ++e.builds;
    e.triangles = triangleCount;
  }
};

template <class Real>
class TriangleTree {
 public:
  static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

  struct Nearest {
    double distanceSquared = std::numeric_limits<double>::infinity();
    std::uint32_t triangle = kNone;  // kNone: nothing closer than the bound given
    std::array<double, 3> point{};   // the closest point on that triangle
  };

  /// `positions`: 3 values per vertex; `indices`: 3 per triangle. Both must outlive the tree. `checkpoint` is called about every thousand nodes and may throw.
  TriangleTree(const Real* positions, const std::uint32_t* indices, std::size_t triangleCount, const std::function<void()>& checkpoint = {})
      : positions_(positions), indices_(indices), count_(triangleCount), checkpoint_(checkpoint ? &checkpoint : nullptr) {
    TriangleTreeLedger::note(positions, indices, triangleCount);
    order_.resize(count_);
    std::iota(order_.begin(), order_.end(), std::uint32_t{0});
    if (count_ == 0) return;
    centres_.resize(count_);
    for (std::size_t t = 0; t < count_; ++t) {
      const AlignedBox b = boxOf(static_cast<std::uint32_t>(t));
      centres_[t] = {static_cast<Real>(b.lo[0] + b.hi[0]), static_cast<Real>(b.lo[1] + b.hi[1]), static_cast<Real>(b.lo[2] + b.hi[2])};
    }
    nodes_.reserve(2 * count_ / kLeaf + 2);
    build(0, static_cast<std::uint32_t>(count_));
    centres_.clear();
    centres_.shrink_to_fit();
    checkpoint_ = nullptr;  // the caller's function is not kept
  }

  std::size_t triangleCount() const { return count_; }
  bool empty() const { return count_ == 0; }
  /// The box around all triangles (empty tree: a box with lo > hi).
  AlignedBox bounds() const {
    if (nodes_.empty()) return {{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}};
    return nodes_[0].box;
  }
  /// What the tree itself holds, in bytes: nodes and the order, no mesh. (The coordinates are the caller's.)
  std::size_t bytes() const { return nodes_.capacity() * sizeof(Node) + order_.capacity() * sizeof(std::uint32_t); }

  /// The three corners of a triangle, in double precision.
  std::array<std::array<double, 3>, 3> corners(std::uint32_t t) const { return {corner(t, 0), corner(t, 1), corner(t, 2)}; }

  /// Calls `visit(triangle)` for every triangle whose box overlaps `query`, in no particular order; stops when it returns false.
  template <class Visit>
  void queryBox(const AlignedBox& query, Visit&& visit) const {
    if (!nodes_.empty()) walkBox(0, query, visit);
  }

  /// The triangle nearest to `p`, when one is nearer than sqrt(`boundSquared`); else `triangle == kNone` and `distanceSquared == boundSquared`.
  Nearest nearest(const std::array<double, 3>& p, double boundSquared = std::numeric_limits<double>::infinity()) const {
    Nearest best;
    best.distanceSquared = boundSquared;
    if (!nodes_.empty()) walkNearest(0, p, best);
    return best;
  }

  /// Calls `visit(triangle, t)` for every triangle the ray `origin + t * dir` crosses at t > `tMin` (both sides of a triangle count; the order is not defined);
  /// stops when it returns false. `dir` need not be a unit vector.
  template <class Visit>
  void rayCast(const std::array<double, 3>& origin, const std::array<double, 3>& dir, double tMin, Visit&& visit) const {
    if (!nodes_.empty()) walkRay(0, origin, dir, tMin, visit);
  }

 private:
  static constexpr std::uint32_t kLeaf = 8;
  struct Node {
    AlignedBox box;
    std::uint32_t begin = 0, end = 0, right = 0;  // right == 0: a leaf over order_[begin, end); else the children are this + 1 and right
  };

  std::array<double, 3> corner(std::uint32_t t, std::size_t k) const {
    const std::size_t v = 3 * static_cast<std::size_t>(indices_[3 * static_cast<std::size_t>(t) + k]);
    return {static_cast<double>(positions_[v]), static_cast<double>(positions_[v + 1]), static_cast<double>(positions_[v + 2])};
  }
  AlignedBox boxOf(std::uint32_t t) const {
    const auto a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
    AlignedBox box;
    for (std::size_t d = 0; d < 3; ++d) {
      box.lo[d] = std::min({a[d], b[d], c[d]});
      box.hi[d] = std::max({a[d], b[d], c[d]});
    }
    return box;
  }

  void build(std::uint32_t begin, std::uint32_t end) {
    if (checkpoint_ && (nodes_.size() & 1023u) == 0) (*checkpoint_)();
    Node node;
    node.box = boxOf(order_[begin]);
    for (std::uint32_t i = begin + 1; i < end; ++i) {
      const AlignedBox b = boxOf(order_[i]);
      for (std::size_t a = 0; a < 3; ++a) {
        node.box.lo[a] = std::min(node.box.lo[a], b.lo[a]);
        node.box.hi[a] = std::max(node.box.hi[a], b.hi[a]);
      }
    }
    node.begin = begin;
    node.end = end;
    const std::size_t index = nodes_.size();
    nodes_.push_back(node);
    if (end - begin <= kLeaf) return;
    std::size_t axis = 0;
    for (std::size_t a = 1; a < 3; ++a)
      if (node.box.hi[a] - node.box.lo[a] > node.box.hi[axis] - node.box.lo[axis]) axis = a;
    const std::uint32_t mid = begin + (end - begin) / 2;
    std::nth_element(order_.begin() + begin, order_.begin() + mid, order_.begin() + end, [&](std::uint32_t l, std::uint32_t r) { return centres_[l][axis] < centres_[r][axis]; });
    build(begin, mid);
    nodes_[index].right = static_cast<std::uint32_t>(nodes_.size());
    build(mid, end);
  }

  template <class Visit>
  bool walkBox(std::size_t index, const AlignedBox& query, Visit& visit) const {
    const Node& node = nodes_[index];
    if (!node.box.overlaps(query)) return true;
    if (node.right == 0) {
      for (std::uint32_t i = node.begin; i < node.end; ++i)
        if (boxOf(order_[i]).overlaps(query) && !visit(order_[i])) return false;
      return true;
    }
    return walkBox(index + 1, query, visit) && walkBox(node.right, query, visit);
  }

  void walkNearest(std::size_t index, const std::array<double, 3>& p, Nearest& best) const {
    const Node& node = nodes_[index];
    if (node.box.distanceSquared(p) >= best.distanceSquared) return;
    if (node.right == 0) {
      for (std::uint32_t i = node.begin; i < node.end; ++i) {
        const std::uint32_t t = order_[i];
        const auto q = trianglegeometry::closestPoint(p, corner(t, 0), corner(t, 1), corner(t, 2));
        const auto d = trianglegeometry::sub(p, q);
        const double s = trianglegeometry::dot(d, d);
        if (s < best.distanceSquared) {
          best.distanceSquared = s;
          best.triangle = t;
          best.point = q;
        }
      }
      return;
    }
    const std::size_t left = index + 1, right = node.right;
    if (nodes_[left].box.distanceSquared(p) < nodes_[right].box.distanceSquared(p)) {
      walkNearest(left, p, best);
      walkNearest(right, p, best);
    } else {
      walkNearest(right, p, best);
      walkNearest(left, p, best);
    }
  }

  template <class Visit>
  bool walkRay(std::size_t index, const std::array<double, 3>& o, const std::array<double, 3>& d, double tMin, Visit& visit) const {
    const Node& node = nodes_[index];
    if (!trianglegeometry::rayHitsBox(o, d, node.box)) return true;
    if (node.right == 0) {
      for (std::uint32_t i = node.begin; i < node.end; ++i) {
        const std::uint32_t t = order_[i];
        double along = 0;
        if (trianglegeometry::rayTriangle(o, d, corner(t, 0), corner(t, 1), corner(t, 2), along) && along > tMin && std::isfinite(along) && !visit(t, along)) return false;
      }
      return true;
    }
    return walkRay(index + 1, o, d, tMin, visit) && walkRay(node.right, o, d, tMin, visit);
  }

  const Real* positions_;
  const std::uint32_t* indices_;
  std::size_t count_;
  const std::function<void()>* checkpoint_;
  std::vector<std::uint32_t> order_;
  std::vector<Node> nodes_;
  std::vector<std::array<Real, 3>> centres_;  // only while building
};

}  // namespace craft
