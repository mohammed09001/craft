#include "master/MasterOrderedPartition.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>

#include "geometry/TriangleTree.h"

namespace craft {

namespace {

using voxels::Grid;

/// The labelled components of the voxels for which `in` is true (6-connected); `id` holds each voxel's component (-1 outside); returns how many.
int components(const Grid& g, const std::vector<std::uint8_t>& in, std::vector<int>& id) {
  id.assign(g.count(), -1);
  int count = 0;
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        const std::size_t i = g.index(x, y, z);
        if (!in[i] || id[i] >= 0) continue;
        std::queue<std::array<int, 3>> open;
        open.push({x, y, z});
        id[i] = count;
        while (!open.empty()) {
          const auto q = open.front();
          open.pop();
          const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
          for (const auto& s : steps) {
            const int nx = q[0] + s[0], ny = q[1] + s[1], nz = q[2] + s[2];
            if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
            const std::size_t n = g.index(nx, ny, nz);
            if (!in[n] || id[n] >= 0) continue;
            id[n] = count;
            open.push({nx, ny, nz});
          }
        }
        ++count;
      }
  return count;
}

/// Calls `visit(index)` for the voxels of the line through (x, y, z) along `axis`, from the back (index 0) to the front.
template <class F>
void walkLine(const Grid& g, int axis, bool positive, int p[3], F&& visit) {
  const int len = g.n[axis];
  int q[3] = {p[0], p[1], p[2]};
  for (int k = 0; k < len; ++k) {
    q[axis] = positive ? k : len - 1 - k;
    if (!visit(g.index(q[0], q[1], q[2]), k)) return;
  }
}

}  // namespace

std::vector<std::uint8_t> exactBlockedMask(const Grid& g, const std::vector<std::uint8_t>& solid, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const std::array<double, 3>& d) {
  std::vector<double> pos(positions.begin(), positions.end());
  const TriangleTree<double> tree(pos.data(), indices.data(), indices.size() / 3);
  std::array<double, 3> u{d[1], -d[0], 0};
  if (std::fabs(u[0]) + std::fabs(u[1]) < 1e-6) u = {1, 0, 0};
  const double un = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
  for (double& c : u) c /= un;
  const std::array<double, 3> w{d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
  const double eps = 0.01 * g.voxel;
  std::vector<std::uint8_t> out(g.count(), 0);
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        const std::size_t i = g.index(x, y, z);
        if (solid[i]) continue;
        const std::array<double, 3> c{g.centre(0, x), g.centre(1, y), g.centre(2, z)};
        bool all = true;
        for (const std::array<double, 3>& s : {std::array<double, 3>{0, 0, 0}, std::array<double, 3>{eps * u[0], eps * u[1], eps * u[2]}, std::array<double, 3>{eps * w[0], eps * w[1], eps * w[2]}}) {
          bool hit = false;
          tree.rayCast({c[0] + s[0], c[1] + s[1], c[2] + s[2]}, d, 1e-9, [&](std::uint32_t, double) {
            hit = true;
            return false;
          });
          if (!hit) {
            all = false;
            break;
          }
        }
        out[i] = all ? 1 : 0;
      }
  return out;
}

OrderedChecked checkOrderedPartition(const OrderedProblem& p, const std::vector<std::uint8_t>& labels) {
  OrderedChecked out;
  const Grid& g = p.grid;
  std::size_t unlabelled = 0, labelledSolid = 0, trapped = 0, aBlocked = 0, bBlockedSecond = 0, bAhead = 0;
  std::vector<std::uint8_t> isA(g.count(), 0), isB(g.count(), 0);
  for (std::size_t i = 0; i < g.count(); ++i) {
    if (p.solid[i]) {
      if (labels[i] != 0) ++labelledSolid;
      continue;
    }
    if (labels[i] != 1 && labels[i] != 2) ++unlabelled;
    if (p.blockedFirst[i] && p.blockedSecond[i]) ++trapped;
    isA[i] = labels[i] == 1;
    isB[i] = labels[i] == 2;
    if (isA[i] && p.blockedFirst[i]) ++aBlocked;
    if (isB[i] && p.blockedSecond[i]) ++bBlockedSecond;
  }
  if (unlabelled > 0) out.violations.push_back(std::to_string(unlabelled) + " mold voxel(s) are in neither half.");
  if (labelledSolid > 0) out.violations.push_back(std::to_string(labelledSolid) + " product voxel(s) are labelled as mold.");
  if (trapped > 0) out.violations.push_back("P1: " + std::to_string(trapped) + " mold voxel(s) are blocked along both directions.");
  if (aBlocked > 0) out.violations.push_back("P4: " + std::to_string(aBlocked) + " voxel(s) of the first half are blocked along the first direction (they meet the product).");
  // P4, the march: from every A voxel along the first direction, to the end of the line: a B voxel or a product voxel in the way is a collision
  std::size_t aMeetsProduct = 0;
  for (int z = 0; z < g.n[2]; ++z)
    for (int y = 0; y < g.n[1]; ++y)
      for (int x = 0; x < g.n[0]; ++x) {
        if (!isA[g.index(x, y, z)]) continue;
        int pt[3] = {x, y, z};
        bool ahead = false, product = false;
        for (int k = pt[p.axis] + (p.positive ? 1 : -1); k >= 0 && k < g.n[p.axis] && !(ahead && product); k += p.positive ? 1 : -1) {
          pt[p.axis] = k;
          const std::size_t j = g.index(pt[0], pt[1], pt[2]);
          if (isB[j]) ahead = true;
          if (p.solid[j]) product = true;
        }
        if (ahead) ++bAhead;
        if (product) ++aMeetsProduct;
      }
  if (bAhead > 0) out.violations.push_back("P4: " + std::to_string(bAhead) + " voxel(s) of the first half have a voxel of the second in front of them along the first direction.");
  if (aMeetsProduct > 0) out.violations.push_back("P4: " + std::to_string(aMeetsProduct) + " voxel(s) of the first half meet the product along the first direction.");
  if (bBlockedSecond > 0) out.violations.push_back("P5: " + std::to_string(bBlockedSecond) + " voxel(s) of the second half are blocked along the second direction (they meet the product).");
  // P2, P3
  std::vector<int> id;
  out.piecesA = components(g, isA, id);
  out.piecesB = components(g, isB, id);
  if (out.piecesA != 1) out.violations.push_back("P2: the first half is " + std::to_string(out.piecesA) + " bodies.");
  if (out.piecesB != 1) out.violations.push_back("P3: the second half is " + std::to_string(out.piecesB) + " bodies.");
  // P6, the motions reversed: the first half is placed from the front along the reverse of the first direction, into the product and the second half; this is the march above run the other
  // way (a collision on the way out is a collision on the way in), kept as its own count so that a plan states it: the voxels of A whose path to its place meets B or the product.
  if (bAhead > 0 || aMeetsProduct > 0) out.violations.push_back("P6: assembling the first half along the reverse of the first direction meets the second half or the product (" + std::to_string(bAhead + aMeetsProduct) + " voxel path(s)).");
  return out;
}

OrderedResult searchOrderedPartition(const OrderedProblem& p) {
  OrderedResult r;
  const Grid& g = p.grid;
  std::vector<std::uint8_t> inMold(g.count(), 0), bMin(g.count(), 0), bMax(g.count(), 0);
  for (std::size_t i = 0; i < g.count(); ++i) {
    inMold[i] = p.solid[i] ? 0 : 1;
    if (!inMold[i]) continue;
    if (p.blockedFirst[i] && p.blockedSecond[i]) ++r.trapped;
  }
  if (r.trapped > 0) {
    r.verdict = OrderedVerdict::Trapped;
    r.reason = std::to_string(r.trapped) + " mold voxel(s) are blocked along both directions: no partition for this ordered pair.";
    return r;
  }
  // B_min: blocked along the first direction. B_max: B_min and, on every line, the last stretch's voxels up to the first one blocked along the second.
  const int other1 = (p.axis + 1) % 3, other2 = (p.axis + 2) % 3;
  for (int u = 0; u < g.n[other1]; ++u)
    for (int v = 0; v < g.n[other2]; ++v) {
      int pt[3];
      pt[other1] = u;
      pt[other2] = v;
      pt[p.axis] = 0;
      bool prefix = true;
      walkLine(g, p.axis, p.positive, pt, [&](std::size_t i, int) {
        if (!inMold[i]) {
          prefix = true;  // a stretch behind the product ends here: the next stretch starts a prefix again
          return true;
        }
        if (p.blockedFirst[i]) {
          bMin[i] = bMax[i] = 1;
          return true;
        }
        // not blocked along the first direction: the last stretch of the line
        if (p.blockedSecond[i]) prefix = false;
        if (prefix) bMax[i] = 1;
        return true;
      });
    }
  for (std::size_t i = 0; i < g.count(); ++i) {
    r.bMin += bMin[i];
    r.bMax += bMax[i];
  }
  std::vector<int> idMax, idMin;
  r.piecesBMax = components(g, bMax, idMax);
  r.piecesBMin = components(g, bMin, idMin);
  // B_min's voxels must all be in one component of B_max
  int home = -1;
  for (std::size_t i = 0; i < g.count(); ++i)
    if (bMin[i]) {
      if (home < 0) home = idMax[i];
      else if (idMax[i] != home) {
        r.verdict = OrderedVerdict::BNotConnectable;
        r.reason = "the mold behind the product along the first direction lies in " + std::to_string(r.piecesBMin) + " pieces that no set of mold the second half may hold joins: B_min is in more than one component of B_max.";
        return r;
      }
    }
  // B starts as B_min, closed behind (a prefix on every line), and is joined into one piece by the shortest paths inside B_max: a path voxel is given to B with the voxels behind it on its line
  // (which B_max holds, being closed behind). B stays as small as that, so that A, which is what is left, is cut as little as possible.
  std::vector<std::uint8_t> labels(g.count(), 0);
  std::vector<std::uint8_t> isB(g.count(), 0);
  const int radius = std::max(0, p.thicknessVoxels);
  r.thinnestBridgeVoxels = radius;
  // the mold the second half may hold in which a cube of 2r + 1 voxels fits: where a bridge of that thickness may run
  std::vector<std::uint8_t> bMaxEroded = bMax;
  if (radius > 0)
    for (int z = 0; z < g.n[2]; ++z)
      for (int y = 0; y < g.n[1]; ++y)
        for (int x = 0; x < g.n[0]; ++x) {
          const std::size_t i = g.index(x, y, z);
          if (!bMax[i]) continue;
          bool fits = true;
          for (int dz = -radius; dz <= radius && fits; ++dz)
            for (int dy = -radius; dy <= radius && fits; ++dy)
              for (int dx = -radius; dx <= radius && fits; ++dx) {
                const int nx = x + dx, ny = y + dy, nz = z + dz;
                if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
                if (!bMax[g.index(nx, ny, nz)]) fits = false;
              }
          bMaxEroded[i] = fits ? 1 : 0;
        }
  const auto closeBehind = [&](std::size_t index, std::vector<std::uint8_t>& set) {
    const std::size_t sx = static_cast<std::size_t>(g.n[0]), sy = static_cast<std::size_t>(g.n[1]);
    int pt[3] = {static_cast<int>(index % sx), static_cast<int>((index / sx) % sy), static_cast<int>(index / (sx * sy))};
    for (int k = pt[p.axis] + (p.positive ? -1 : 1); k >= 0 && k < g.n[p.axis]; k += p.positive ? -1 : 1) {
      pt[p.axis] = k;
      const std::size_t j = g.index(pt[0], pt[1], pt[2]);
      if (!inMold[j]) break;
      set[j] = 1;
    }
    set[index] = 1;
  };
  for (std::size_t i = 0; i < g.count(); ++i)
    if (bMin[i]) closeBehind(i, isB);
  for (int round = 0; round < 1000 && home >= 0; ++round) {
    std::vector<int> idB;
    const int pieces = components(g, isB, idB);
    if (pieces <= 1) break;
    // breadth first from piece 0 through B_max to the nearest voxel of another piece
    std::vector<std::int64_t> parent(g.count(), -2);
    std::queue<std::size_t> open;
    for (std::size_t i = 0; i < g.count(); ++i)
      if (idB[i] == 0) {
        parent[i] = -1;
        open.push(i);
      }
    std::int64_t reached = -1;
    const std::size_t sx = static_cast<std::size_t>(g.n[0]), sy = static_cast<std::size_t>(g.n[1]);
    while (!open.empty() && reached < 0) {
      const std::size_t i = open.front();
      open.pop();
      const int c[3] = {static_cast<int>(i % sx), static_cast<int>((i / sx) % sy), static_cast<int>(i / (sx * sy))};
      const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
      for (const auto& st : steps) {
        const int nx = c[0] + st[0], ny = c[1] + st[1], nz = c[2] + st[2];
        if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
        const std::size_t n = g.index(nx, ny, nz);
        if (parent[n] != -2 || !(bMaxEroded[n] || idB[n] >= 0)) continue;
        parent[n] = static_cast<std::int64_t>(i);
        if (idB[n] > 0) {
          reached = static_cast<std::int64_t>(n);
          break;
        }
        open.push(n);
      }
    }
    if (reached < 0) {
      r.verdict = OrderedVerdict::BNotConnectable;
      r.reason = "the second half cannot be joined into one body at a thickness of " + std::to_string(radius) + " voxel(s) either side of the bridge: no path of mold it may hold, with room for that cube all along it, links its pieces.";
      return r;
    }
    const auto addDilated = [&](std::size_t at) {
      const std::size_t sx2 = static_cast<std::size_t>(g.n[0]), sy2 = static_cast<std::size_t>(g.n[1]);
      const int c[3] = {static_cast<int>(at % sx2), static_cast<int>((at / sx2) % sy2), static_cast<int>(at / (sx2 * sy2))};
      for (int dz = -radius; dz <= radius; ++dz)
        for (int dy = -radius; dy <= radius; ++dy)
          for (int dx = -radius; dx <= radius; ++dx) {
            const int nx = c[0] + dx, ny = c[1] + dy, nz = c[2] + dz;
            if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
            const std::size_t j = g.index(nx, ny, nz);
            if (bMax[j]) closeBehind(j, isB);
          }
    };
    for (std::int64_t at = parent[static_cast<std::size_t>(reached)]; at >= 0; at = parent[static_cast<std::size_t>(at)]) addDilated(static_cast<std::size_t>(at));
    addDilated(static_cast<std::size_t>(reached));
  }
  for (std::size_t i = 0; i < g.count(); ++i)
    if (inMold[i]) labels[i] = isB[i] ? 2 : 1;
  // A in several pieces: a piece that B_max allows is given to B when B stays one piece
  std::vector<std::uint8_t> isA(g.count(), 0);
  for (std::size_t i = 0; i < g.count(); ++i) isA[i] = inMold[i] && !isB[i];
  std::vector<int> idA;
  r.piecesAFirst = components(g, isA, idA);
  if (r.piecesAFirst > 1) {
    std::vector<std::size_t> size(static_cast<std::size_t>(r.piecesAFirst), 0);
    for (std::size_t i = 0; i < g.count(); ++i)
      if (idA[i] >= 0) ++size[static_cast<std::size_t>(idA[i])];
    const int main = static_cast<int>(std::max_element(size.begin(), size.end()) - size.begin());
    for (int piece = 0; piece < r.piecesAFirst; ++piece) {
      if (piece == main) continue;
      // allowed when B_max holds all of it, it touches B (so B stays one piece) and everything behind it on its lines is already B or part of it (B stays closed behind)
      bool allowed = true, touches = false;
      const std::size_t sx = static_cast<std::size_t>(g.n[0]), sy = static_cast<std::size_t>(g.n[1]);
      for (std::size_t i = 0; i < g.count() && allowed; ++i) {
        if (idA[i] != piece) continue;
        if (!bMax[i]) {
          allowed = false;
          break;
        }
        int pt[3] = {static_cast<int>(i % sx), static_cast<int>((i / sx) % sy), static_cast<int>(i / (sx * sy))};
        const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& st : steps) {
          const int nx = pt[0] + st[0], ny = pt[1] + st[1], nz = pt[2] + st[2];
          if (nx < 0 || ny < 0 || nz < 0 || nx >= g.n[0] || ny >= g.n[1] || nz >= g.n[2]) continue;
          if (isB[g.index(nx, ny, nz)]) touches = true;
        }
        for (int k = pt[p.axis] + (p.positive ? -1 : 1); k >= 0 && k < g.n[p.axis]; k += p.positive ? -1 : 1) {
          pt[p.axis] = k;
          const std::size_t j = g.index(pt[0], pt[1], pt[2]);
          if (!inMold[j]) break;
          if (!isB[j] && idA[j] != piece) {
            allowed = false;
            break;
          }
        }
      }
      if (!allowed || !touches) continue;
      for (std::size_t i = 0; i < g.count(); ++i)
        if (idA[i] == piece) {
          isB[i] = 1;
          labels[i] = 2;
        }
    }
  }
  const OrderedChecked checked = checkOrderedPartition(p, labels);
  if (!checked.violations.empty()) {
    r.verdict = OrderedVerdict::Unresolved;
    r.reason = "the partition this search makes does not satisfy the obligations: " + checked.violations.front();
    return r;
  }
  for (std::size_t i = 0; i < g.count(); ++i) {
    r.a += labels[i] == 1;
    r.b += labels[i] == 2;
  }
  r.verdict = OrderedVerdict::Feasible;
  r.labels = std::move(labels);
  return r;
}

}  // namespace craft
