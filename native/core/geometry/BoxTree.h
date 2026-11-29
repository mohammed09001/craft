#pragma once

// A static tree over axis-aligned boxes: which of them overlap a query box. Boxes are closed (touching counts). Built once, then read only, so concurrent
// queries are safe. It holds indices and node bounds, not a copy of the boxes' owner's geometry.

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <vector>

namespace craft {

struct AlignedBox {
  std::array<double, 3> lo{}, hi{};
  bool overlaps(const AlignedBox& o) const {
    return lo[0] <= o.hi[0] && o.lo[0] <= hi[0] && lo[1] <= o.hi[1] && o.lo[1] <= hi[1] && lo[2] <= o.hi[2] && o.lo[2] <= hi[2];
  }
};

class BoxTree {
 public:
  /// `boxes` must outlive the tree.
  explicit BoxTree(const std::vector<AlignedBox>& boxes) : boxes_(boxes), order_(boxes.size()) {
    std::iota(order_.begin(), order_.end(), std::uint32_t{0});
    if (!order_.empty()) build(0, static_cast<std::uint32_t>(order_.size()));
  }

  /// Calls `visit(index)` once for every box that overlaps `query`, in no particular order; stops as soon as it returns false.
  template <class Visit>
  void query(const AlignedBox& query, Visit&& visit) const {
    if (!nodes_.empty()) walk(0, query, visit);
  }

 private:
  static constexpr std::uint32_t kLeaf = 8;
  struct Node {
    AlignedBox box;
    std::uint32_t begin = 0, end = 0, right = 0;  // right == 0: a leaf over order_[begin, end); else the children are this + 1 and right
  };

  void build(std::uint32_t begin, std::uint32_t end) {
    Node node;
    node.box = boxes_[order_[begin]];
    for (std::uint32_t i = begin + 1; i < end; ++i)
      for (std::size_t a = 0; a < 3; ++a) {
        node.box.lo[a] = std::min(node.box.lo[a], boxes_[order_[i]].lo[a]);
        node.box.hi[a] = std::max(node.box.hi[a], boxes_[order_[i]].hi[a]);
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
    std::nth_element(order_.begin() + begin, order_.begin() + mid, order_.begin() + end,
                     [&](std::uint32_t l, std::uint32_t r) { return boxes_[l].lo[axis] + boxes_[l].hi[axis] < boxes_[r].lo[axis] + boxes_[r].hi[axis]; });
    build(begin, mid);
    nodes_[index].right = static_cast<std::uint32_t>(nodes_.size());
    build(mid, end);
  }

  template <class Visit>
  bool walk(std::size_t index, const AlignedBox& query, Visit&& visit) const {
    const Node& node = nodes_[index];
    if (!node.box.overlaps(query)) return true;
    if (node.right == 0) {
      for (std::uint32_t i = node.begin; i < node.end; ++i)
        if (boxes_[order_[i]].overlaps(query) && !visit(order_[i])) return false;
      return true;
    }
    return walk(index + 1, query, visit) && walk(node.right, query, visit);
  }

  const std::vector<AlignedBox>& boxes_;
  std::vector<std::uint32_t> order_;
  std::vector<Node> nodes_;
};

}  // namespace craft
