#include "master/MasterSplit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <exception>
#include <mutex>
#include <numbers>
#include <thread>

namespace craft {

namespace {

using Dir3 = std::array<double, 3>;


double dot3(const Dir3& a, const Dir3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/// The solid intervals of every column of the product along one axis: the sorted crossings of the vertical line through each sampled column with the surface
/// (consecutive pairs are the solid intervals of a closed surface). `frame` maps a world point to (u, v, w): u and v across the columns, w along the axis.
struct AxisColumns {
  Dir3 e1{}, e2{}, w{};
  double lo[2] = {0, 0};
  double cell = 1;
  int nu = 0, nv = 0;
  int oddColumns = 0;                // columns whose crossings were odd in number (a grazing hit) and lost their last one
  std::vector<std::uint32_t> start;  // nu * nv + 1 offsets into `z`
  std::vector<float> z;
};

/// A finer grid laid over the cells of a coarser one that a caller flagged: every flagged cell is split `factor` x `factor`, the others are not rayed at all.
struct Refinement {
  const AxisColumns* coarse = nullptr;
  int factor = 1;
  const std::vector<char>* flagged = nullptr;  // per coarse column
};

AxisColumns buildColumns(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Dir3& axisIn, int resolution, const Refinement* refine = nullptr) {
  AxisColumns out;
  const double len = std::sqrt(dot3(axisIn, axisIn));
  out.w = {axisIn[0] / len, axisIn[1] / len, axisIn[2] / len};
  // A right-handed frame (e1, e2, w).
  const Dir3 helper{std::fabs(out.w[0]) < 0.9 ? 1.0 : 0.0, std::fabs(out.w[0]) < 0.9 ? 0.0 : 1.0, 0.0};
  const double hw = dot3(helper, out.w);
  out.e1 = {helper[0] - out.w[0] * hw, helper[1] - out.w[1] * hw, helper[2] - out.w[2] * hw};
  const double e1n = std::sqrt(dot3(out.e1, out.e1));
  for (double& c : out.e1) c /= e1n;
  out.e2 = {out.w[1] * out.e1[2] - out.w[2] * out.e1[1], out.w[2] * out.e1[0] - out.w[0] * out.e1[2], out.w[0] * out.e1[1] - out.w[1] * out.e1[0]};

  const std::size_t vc = positions.size() / 3, tc = indices.size() / 3;
  std::vector<double> U(vc), V(vc), W(vc);
  double hi[2] = {-1e300, -1e300};
  out.lo[0] = out.lo[1] = 1e300;
  for (std::size_t i = 0; i < vc; ++i) {
    const Dir3 p{positions[3 * i], positions[3 * i + 1], positions[3 * i + 2]};
    U[i] = dot3(out.e1, p);
    V[i] = dot3(out.e2, p);
    W[i] = dot3(out.w, p);
    out.lo[0] = std::min(out.lo[0], U[i]); hi[0] = std::max(hi[0], U[i]);
    out.lo[1] = std::min(out.lo[1], V[i]); hi[1] = std::max(hi[1], V[i]);
  }
  if (refine) {  // the same origin and frame as the coarse grid, cells `factor` times finer
    out.lo[0] = refine->coarse->lo[0];
    out.lo[1] = refine->coarse->lo[1];
    out.cell = refine->coarse->cell / refine->factor;
    out.nu = refine->coarse->nu * refine->factor;
    out.nv = refine->coarse->nv * refine->factor;
  } else {
    out.cell = std::max(hi[0] - out.lo[0], hi[1] - out.lo[1]) / resolution;
    out.nu = std::max(1, static_cast<int>(std::ceil((hi[0] - out.lo[0]) / out.cell)));
    out.nv = std::max(1, static_cast<int>(std::ceil((hi[1] - out.lo[1]) / out.cell)));
  }
  const double jitterU = 0.01234 * out.cell, jitterV = 0.00771 * out.cell;  // a hair off the cell centres so a ray never runs along an edge shared by two triangles
  const std::size_t columnCount = static_cast<std::size_t>(out.nu) * static_cast<std::size_t>(out.nv);
  // The crossings are collected in one array of (column, height) and laid out by column afterwards (a counting sort), not in a vector for each column: a plan casts hundreds of thousands of
  // columns for each of a hundred axes, and a heap block for each of them was most of its allocations (step 085).
  std::vector<std::pair<std::uint32_t, float>> hits;
  hits.reserve(static_cast<std::size_t>(tc) * 2 + 16);
  for (std::size_t t = 0; t < tc; ++t) {
    const std::uint32_t a = indices[3 * t], b = indices[3 * t + 1], c = indices[3 * t + 2];
    const double minU = std::min({U[a], U[b], U[c]}), maxU = std::max({U[a], U[b], U[c]}), minV = std::min({V[a], V[b], V[c]}), maxV = std::max({V[a], V[b], V[c]});
    const int i0 = std::max(0, static_cast<int>(std::ceil((minU - jitterU - out.lo[0]) / out.cell - 0.5))), i1 = std::min(out.nu - 1, static_cast<int>(std::floor((maxU - jitterU - out.lo[0]) / out.cell - 0.5)));
    const int j0 = std::max(0, static_cast<int>(std::ceil((minV - jitterV - out.lo[1]) / out.cell - 0.5))), j1 = std::min(out.nv - 1, static_cast<int>(std::floor((maxV - jitterV - out.lo[1]) / out.cell - 0.5)));
    const double au = U[b] - U[a], av = V[b] - V[a], bu = U[c] - U[a], bv = V[c] - V[a];
    const double det = au * bv - av * bu;
    if (det == 0) continue;
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) {
        if (refine && !(*refine->flagged)[static_cast<std::size_t>(j / refine->factor) * static_cast<std::size_t>(refine->coarse->nu) + static_cast<std::size_t>(i / refine->factor)]) continue;
        const double qu = out.lo[0] + (i + 0.5) * out.cell + jitterU - U[a], qv = out.lo[1] + (j + 0.5) * out.cell + jitterV - V[a];
        const double s = (qu * bv - qv * bu) / det, r = (au * qv - av * qu) / det;
        if (s < 0 || r < 0 || s + r > 1) continue;
        hits.emplace_back(static_cast<std::uint32_t>(static_cast<std::size_t>(j) * static_cast<std::size_t>(out.nu) + static_cast<std::size_t>(i)), static_cast<float>(W[a] + s * (W[b] - W[a]) + r * (W[c] - W[a])));
      }
  }
  // Offsets by counting, the heights placed by column, each column sorted; an odd count is a grazing hit on an edge: its last height is dropped rather than invert the column (and counted, so a
  // figure can say how many columns it could not read).
  out.start.assign(columnCount + 1, 0);
  for (const auto& h : hits) ++out.start[h.first + 1];
  for (std::size_t k = 0; k < columnCount; ++k) out.start[k + 1] += out.start[k];
  out.z.resize(hits.size());
  {
    std::vector<std::uint32_t> next(out.start.begin(), out.start.end() - 1);
    for (const auto& h : hits) out.z[next[h.first]++] = h.second;
  }
  std::uint32_t written = 0;  // the columns are moved down over the heights dropped before them
  for (std::size_t k = 0; k < columnCount; ++k) {
    const std::uint32_t from = out.start[k], to = out.start[k + 1];
    std::sort(out.z.begin() + from, out.z.begin() + to);
    std::uint32_t count = to - from;
    if (count % 2 == 1) {
      --count;
      ++out.oddColumns;
    }
    if (written != from) std::copy(out.z.begin() + from, out.z.begin() + from + count, out.z.begin() + written);
    out.start[k] = written;
    written += count;
  }
  out.start[columnCount] = written;
  out.z.resize(written);
  return out;
}

struct HalfSpace {
  Dir3 n;
  double d = 0;
  bool above = true;  // the side where n . x >= d (true) or n . x < d (false)
};

struct Measure {
  double trapped = 0;  // mm^3 of mold between two solid intervals of a column
  double solid = 0;    // mm^3 of the piece
};

/// The piece bounded by `region` (all of its half-spaces), along one axis: each column's intervals are clipped by the half-spaces (a plane is a limit on w in each
/// column, so a cap is just an interval's end), and the gaps between the clipped intervals are the trapped mold.
Measure measure(const AxisColumns& ac, const std::vector<HalfSpace>& region) {
  struct Lim { double nu, nv, nw, d, s; };
  std::vector<Lim> lims;
  for (const HalfSpace& h : region) lims.push_back({dot3(h.n, ac.e1), dot3(h.n, ac.e2), dot3(h.n, ac.w), h.d, h.above ? 1.0 : -1.0});
  Measure m;
  for (int j = 0; j < ac.nv; ++j)
    for (int i = 0; i < ac.nu; ++i) {
      const std::size_t col = static_cast<std::size_t>(j) * static_cast<std::size_t>(ac.nu) + static_cast<std::size_t>(i);
      const std::uint32_t b = ac.start[col], e = ac.start[col + 1];
      if (b == e) continue;
      const double u = ac.lo[0] + (i + 0.5) * ac.cell, v = ac.lo[1] + (j + 0.5) * ac.cell;
      double wlo = -1e300, whi = 1e300;
      bool excluded = false;
      for (const Lim& l : lims) {
        const double rhs = l.s * (l.d - l.nu * u - l.nv * v);  // s * nw * w >= rhs
        const double coeff = l.s * l.nw;
        if (std::fabs(coeff) < 1e-12) {
          if (rhs > 0) { excluded = true; break; }
        } else if (coeff > 0) {
          wlo = std::max(wlo, rhs / coeff);
        } else {
          whi = std::min(whi, rhs / coeff);
        }
      }
      if (excluded || wlo >= whi) continue;
      bool havePrevious = false;
      double previousEnd = 0;
      for (std::uint32_t k = b; k + 1 < e; k += 2) {
        const double s0 = std::max(static_cast<double>(ac.z[k]), wlo), s1 = std::min(static_cast<double>(ac.z[k + 1]), whi);
        if (s1 <= s0) continue;
        m.solid += s1 - s0;
        if (havePrevious) m.trapped += s0 - previousEnd;
        previousEnd = s1;
        havePrevious = true;
      }
    }
  const double area = ac.cell * ac.cell;
  m.trapped *= area;
  m.solid *= area;
  return m;
}

struct Best {
  double trapped = 1e300, solid = 0;
  std::size_t axis = 0;
};

/// Least trapped mold over all the axes (`first` tried first; an axis at or under `enough` ends the search).
Best bestAxis(const std::vector<AxisColumns>& all, const std::vector<HalfSpace>& region, std::size_t first, double enough, const MasterMoldEngineHooks& hooks) {
  Best best;
  for (std::size_t k = 0; k < all.size(); ++k) {
    const std::size_t a = k == 0 ? first : (k <= first ? k - 1 : k);
    if (k > 0 && a == first) continue;
    if ((k & 15) == 0) throwIfCancelled(hooks);
    const Measure m = measure(all[a], region);
    if (m.trapped < best.trapped) {
      best.trapped = m.trapped;
      best.solid = m.solid;
      best.axis = a;
      if (m.trapped <= enough) break;
    }
  }
  return best;
}

/// Eigenvectors of a symmetric 3 x 3 matrix by Jacobi rotations (columns of the result, any order).
std::array<Dir3, 3> principalAxes(std::array<double, 9> a) {
  double v[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  for (int sweep = 0; sweep < 24; ++sweep) {
    const double off = std::fabs(a[1]) + std::fabs(a[2]) + std::fabs(a[5]);
    if (off < 1e-14) break;
    for (int p = 0; p < 2; ++p)
      for (int q = p + 1; q < 3; ++q) {
        const double apq = a[static_cast<std::size_t>(p * 3 + q)];
        if (std::fabs(apq) < 1e-18) continue;
        const double theta = (a[static_cast<std::size_t>(q * 3 + q)] - a[static_cast<std::size_t>(p * 3 + p)]) / (2 * apq);
        const double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1));
        const double c = 1 / std::sqrt(t * t + 1), s = t * c;
        for (int k = 0; k < 3; ++k) {
          const double akp = a[static_cast<std::size_t>(k * 3 + p)], akq = a[static_cast<std::size_t>(k * 3 + q)];
          a[static_cast<std::size_t>(k * 3 + p)] = c * akp - s * akq;
          a[static_cast<std::size_t>(k * 3 + q)] = s * akp + c * akq;
        }
        for (int k = 0; k < 3; ++k) {
          const double apk = a[static_cast<std::size_t>(p * 3 + k)], aqk = a[static_cast<std::size_t>(q * 3 + k)];
          a[static_cast<std::size_t>(p * 3 + k)] = c * apk - s * aqk;
          a[static_cast<std::size_t>(q * 3 + k)] = s * apk + c * aqk;
        }
        for (int k = 0; k < 3; ++k) {
          const double vkp = v[k * 3 + p], vkq = v[k * 3 + q];
          v[k * 3 + p] = c * vkp - s * vkq;
          v[k * 3 + q] = s * vkp + c * vkq;
        }
      }
  }
  return {Dir3{v[0], v[3], v[6]}, Dir3{v[1], v[4], v[7]}, Dir3{v[2], v[5], v[8]}};
}

std::vector<Dir3> hemisphereAxes(int count) {
  std::vector<Dir3> axes{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  for (int i = 0; i < count; ++i) {
    const double z = 1.0 - (i + 0.5) / count, r = std::sqrt(std::max(0.0, 1 - z * z)), phi = std::numbers::pi * (3.0 - std::sqrt(5.0)) * i;
    axes.push_back({r * std::cos(phi), r * std::sin(phi), z});
  }
  return axes;
}

}  // namespace

TrapProfile trapProfileAlong(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis, int resolution) {
  TrapProfile out;
  if (indices.size() < 3 || resolution < 8) return out;
  const AxisColumns ac = buildColumns(positions, indices, {axis.x, axis.y, axis.z}, resolution);
  out.cellMm = ac.cell;
  const double area = ac.cell * ac.cell;
  for (std::size_t col = 0; col + 1 < ac.start.size(); ++col)
    for (std::uint32_t k = ac.start[col]; k + 2 < ac.start[col + 1]; k += 2) {
      const double gap = static_cast<double>(ac.z[k + 2]) - static_cast<double>(ac.z[k + 1]);
      if (gap <= 0) continue;
      std::size_t bucket = 0;
      while (bucket < TrapProfile::kEdgesMm.size() && gap > TrapProfile::kEdgesMm[bucket]) ++bucket;
      out.byGapMm3[bucket] += gap * area;
      out.totalMm3 += gap * area;
      out.maxGapMm = std::max(out.maxGapMm, gap);
    }
  return out;
}

std::vector<Point3> sampleHemisphere(int count) {
  std::vector<Point3> out;
  for (const Dir3& d : hemisphereAxes(count)) out.push_back({d[0], d[1], d[2]});
  return out;
}

namespace {

/// The height of the mold between the solid intervals of one column (the same sum `measure` makes with no region).
double columnTrapped(const AxisColumns& ac, std::size_t col) {
  double sum = 0, previousEnd = 0;
  bool have = false;
  for (std::uint32_t k = ac.start[col]; k + 1 < ac.start[col + 1]; k += 2) {
    const double s0 = ac.z[k], s1 = ac.z[k + 1];
    if (s1 <= s0) continue;
    if (have) sum += s0 - previousEnd;
    previousEnd = s1;
    have = true;
  }
  return sum;
}

/// What the rays of one grid witnessed: the tallest gap and where it is, the columns that have a gap of at least the floor (`count` false: do not add to the count, for a grid laid over one already counted), the volume of the hairlines.
void inspectColumns(const AxisColumns& ac, AxisTrap& out, bool count) {
  const double area = ac.cell * ac.cell;
  for (int j = 0; j < ac.nv; ++j)
    for (int i = 0; i < ac.nu; ++i) {
      const std::size_t col = static_cast<std::size_t>(j) * static_cast<std::size_t>(ac.nu) + static_cast<std::size_t>(i);
      bool witnessed = false;
      for (std::uint32_t k = ac.start[col]; k + 2 < ac.start[col + 1]; k += 2) {
        const double gap = static_cast<double>(ac.z[k + 2]) - static_cast<double>(ac.z[k + 1]);
        if (gap <= 0) continue;
        if (gap < kWitnessFloorMm) {
          if (count) out.hairlineMm3 += gap * area;
          continue;
        }
        witnessed = true;
        if (gap > out.witnessGapMm) {
          const double u = ac.lo[0] + (i + 0.5) * ac.cell, v = ac.lo[1] + (j + 0.5) * ac.cell, w = 0.5 * (static_cast<double>(ac.z[k + 1]) + static_cast<double>(ac.z[k + 2]));
          out.witnessGapMm = gap;
          out.witnessAt = {ac.e1[0] * u + ac.e2[0] * v + ac.w[0] * w, ac.e1[1] * u + ac.e2[1] * v + ac.w[1] * w, ac.e1[2] * u + ac.e2[2] * v + ac.w[2] * w};
        }
      }
      if (count && witnessed) ++out.witnessedColumns;
    }
}

AxisTrap trapAlong(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& a, int resolution, const ColumnOptions& options) {
  const AxisColumns ac = buildColumns(positions, indices, {a.x, a.y, a.z}, resolution);
  const Measure m = measure(ac, {});
  AxisTrap r;
  r.axis = {ac.w[0], ac.w[1], ac.w[2]};
  r.trappedMm3 = m.trapped;
  r.cellMm = ac.cell;
  r.oddColumns = ac.oddColumns;
  for (std::size_t col = 0; col + 1 < ac.start.size(); ++col)
    if (ac.start[col] != ac.start[col + 1]) ++r.columnsHit;
  inspectColumns(ac, r, true);
  double trapped = m.trapped;
  if (options.refineFactor > 1 && m.trapped > 0) {
    // The columns on the edge of a trapped region are the ones whose height is a guess about where the edge lies: the columns whose trapped height differs from a neighbour's (beyond the grid, none).
    const std::size_t nu = static_cast<std::size_t>(ac.nu), nv = static_cast<std::size_t>(ac.nv);
    std::vector<double> height(nu * nv, 0.0);
    for (std::size_t col = 0; col < nu * nv; ++col) height[col] = columnTrapped(ac, col);
    std::vector<char> flagged(nu * nv, 0);
    std::size_t count = 0;
    for (std::size_t j = 0; j < nv; ++j)
      for (std::size_t i = 0; i < nu; ++i) {
        const double h = height[j * nu + i];
        const double left = i > 0 ? height[j * nu + i - 1] : 0.0, right = i + 1 < nu ? height[j * nu + i + 1] : 0.0;
        const double down = j > 0 ? height[(j - 1) * nu + i] : 0.0, up = j + 1 < nv ? height[(j + 1) * nu + i] : 0.0;
        const bool edge = std::fabs(h - left) > 1e-9 || std::fabs(h - right) > 1e-9 || std::fabs(h - down) > 1e-9 || std::fabs(h - up) > 1e-9;
        if (!edge || (h <= 0 && left <= 0 && right <= 0 && down <= 0 && up <= 0)) continue;
        flagged[j * nu + i] = 1;
        ++count;
      }
    if (count > 0) {
      const Refinement refine{&ac, options.refineFactor, &flagged};
      const AxisColumns fine = buildColumns(positions, indices, {a.x, a.y, a.z}, resolution, &refine);
      const double coarseArea = ac.cell * ac.cell, fineArea = fine.cell * fine.cell;
      double sum = 0;
      for (std::size_t col = 0; col < nu * nv; ++col)
        if (!flagged[col]) sum += height[col] * coarseArea;
      const std::size_t fnu = static_cast<std::size_t>(fine.nu);
      for (std::size_t fj = 0; fj < static_cast<std::size_t>(fine.nv); ++fj)
        for (std::size_t fi = 0; fi < fnu; ++fi) sum += columnTrapped(fine, fj * fnu + fi) * fineArea;
      trapped = sum;
      r.refinedColumns = static_cast<int>(count);
      inspectColumns(fine, r, false);
    }
  }
  r.trappedMm3 = trapped;
  r.trappedFraction = m.solid > 0 ? trapped / m.solid : 0;
  return r;
}

}  // namespace

TrapClassification classifyTrappedMold(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Point3& axis, int resolution, double thinMm, const MasterMoldEngineHooks& hooks) {
  TrapClassification out;
  if (indices.size() < 3 || resolution < 8 || !(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z > 0)) return out;
  throwIfCancelled(hooks);
  const AxisColumns ac = buildColumns(positions, indices, {axis.x, axis.y, axis.z}, resolution);
  out.axis = {ac.w[0], ac.w[1], ac.w[2]};
  out.cellMm = ac.cell;
  const std::size_t nu = static_cast<std::size_t>(ac.nu), nv = static_cast<std::size_t>(ac.nv);
  const double area = ac.cell * ac.cell;
  // per column: the tallest gap at or above the floor, where it is (its middle along the axis), and the volume of the gaps at or above the floor
  std::vector<double> maxGap(nu * nv, 0.0), midAt(nu * nv, 0.0), gapSum(nu * nv, 0.0);
  for (std::size_t col = 0; col < nu * nv; ++col)
    for (std::uint32_t k = ac.start[col]; k + 2 < ac.start[col + 1]; k += 2) {
      const double gap = static_cast<double>(ac.z[k + 2]) - static_cast<double>(ac.z[k + 1]);
      if (gap <= 0) continue;
      if (gap < kWitnessFloorMm) {
        out.hairlineMm3 += gap * area;
        continue;
      }
      gapSum[col] += gap;
      if (gap > maxGap[col]) {
        maxGap[col] = gap;
        midAt[col] = 0.5 * (static_cast<double>(ac.z[k + 1]) + static_cast<double>(ac.z[k + 2]));
      }
    }
  // regions: columns that share a side and each hold a gap of at least the floor
  std::vector<int> label(nu * nv, -1);
  std::vector<std::size_t> stack;
  for (std::size_t start = 0; start < nu * nv; ++start) {
    if (maxGap[start] <= 0 || label[start] >= 0) continue;
    const int id = static_cast<int>(out.regions.size());
    TrapRegion r;
    std::size_t widest = start;
    stack.assign(1, start);
    label[start] = id;
    while (!stack.empty()) {
      const std::size_t col = stack.back();
      stack.pop_back();
      ++r.columns;
      r.volumeMm3 += gapSum[col] * area;
      if (maxGap[col] > maxGap[widest]) widest = col;
      const std::size_t i = col % nu, j = col / nu;
      const std::size_t next[4] = {i > 0 ? col - 1 : col, i + 1 < nu ? col + 1 : col, j > 0 ? col - nu : col, j + 1 < nv ? col + nu : col};
      for (const std::size_t n : next)
        if (n != col && maxGap[n] > 0 && label[n] < 0) {
          label[n] = id;
          stack.push_back(n);
        }
    }
    r.areaMm2 = r.columns * area;
    r.meanGapMm = r.areaMm2 > 0 ? r.volumeMm3 / r.areaMm2 : 0;
    r.maxGapMm = maxGap[widest];
    const double u = ac.lo[0] + (static_cast<double>(widest % nu) + 0.5) * ac.cell, v = ac.lo[1] + (static_cast<double>(widest / nu) + 0.5) * ac.cell, w = midAt[widest];
    r.widestAt = {ac.e1[0] * u + ac.e2[0] * v + ac.w[0] * w, ac.e1[1] * u + ac.e2[1] * v + ac.w[1] * w, ac.e1[2] * u + ac.e2[2] * v + ac.w[2] * w};
    r.thin = r.maxGapMm <= thinMm;
    out.regions.push_back(r);
  }
  std::stable_sort(out.regions.begin(), out.regions.end(), [](const TrapRegion& a, const TrapRegion& b) { return a.thin != b.thin ? !a.thin : a.maxGapMm > b.maxGapMm; });
  for (const TrapRegion& r : out.regions) {
    out.thickestGapMm = std::max(out.thickestGapMm, r.maxGapMm);
    if (r.thin) {
      ++out.thinRegions;
      out.thinMm3 += r.volumeMm3;
    } else {
      ++out.realRegions;
      out.realMm3 += r.volumeMm3;
    }
  }
  return out;
}

std::vector<AxisTrap> rankAxesByTrappedMold(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const std::vector<Point3>& axes, int resolution,
                                            const MasterMoldEngineHooks& hooks, const ColumnOptions& options) {
  std::vector<AxisTrap> out;
  if (indices.size() < 3 || resolution < 8) return out;
  std::vector<Point3> usable;
  for (const Point3& a : axes)
    if (a.x * a.x + a.y * a.y + a.z * a.z > 0) usable.push_back(a);
  std::vector<AxisTrap> results(usable.size());
  // Each axis is its own grid over the same read-only mesh, written to its own slot, so the answer does not depend on how many threads share the work (up to four, the job's cap applying).
  std::size_t threads = usable.size() < 2 ? 1 : std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 4);
  if (hooks.maxThreads > 0) threads = std::min<std::size_t>(threads, static_cast<std::size_t>(hooks.maxThreads));
  threads = std::min(threads, std::max<std::size_t>(1, usable.size()));
  std::atomic<std::size_t> next{0};
  std::atomic<bool> failed{false};
  std::exception_ptr error;
  std::mutex errorMutex;
  const auto work = [&] {
    try {
      for (;;) {
        const std::size_t i = next.fetch_add(1);
        if (i >= usable.size() || failed.load()) return;
        throwIfCancelled(hooks);
        results[i] = trapAlong(positions, indices, usable[i], resolution, options);
      }
    } catch (...) {
      failed = true;
      const std::lock_guard<std::mutex> lock(errorMutex);
      if (!error) error = std::current_exception();
    }
  };
  if (threads <= 1) {
    work();
  } else {
    std::vector<std::thread> helpers;
    for (std::size_t t = 1; t < threads; ++t) helpers.emplace_back(work);
    work();
    for (std::thread& t : helpers) t.join();
  }
  if (error) std::rethrow_exception(error);
  out = std::move(results);
  std::stable_sort(out.begin(), out.end(), [](const AxisTrap& x, const AxisTrap& y) { return x.trappedMm3 < y.trappedMm3; });
  return out;
}

SplitProposal proposeSplit(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const MasterMoldEngineHooks& hooks, const SplitOptions& options) {
  SplitProposal out;
  if (positions.empty() || indices.size() < 3 || options.resolution < 16) return out;
  const auto started = std::chrono::steady_clock::now();
  const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };

  const std::vector<Dir3> dirs = hemisphereAxes(options.axes);
  std::vector<AxisColumns> all;
  all.reserve(dirs.size());
  for (const Dir3& d : dirs) {
    throwIfCancelled(hooks);
    all.push_back(buildColumns(positions, indices, d, options.resolution));
  }
  out.voxelMm = all.front().cell;

  struct State {
    std::vector<HalfSpace> sides;
    Best best;
    bool stuck = false;
  };
  const double wholeSolid = measure(all.front(), {}).solid;
  if (!(wholeSolid > 0)) return out;
  const auto enoughFor = [&](double solid) { return options.acceptTrappedFraction * solid; };
  std::vector<State> states(1);
  states[0].best = bestAxis(all, {}, 2, enoughFor(wholeSolid), hooks);
  out.wholeTrappedFraction = states[0].best.trapped / wholeSolid;
  const auto fractionOf = [](const State& s) { return s.best.trapped / std::max(1e-12, s.best.solid); };

  // Solid sample points (centre of every solid interval of axis 0, weighted by its volume) for the necks and the principal axes of a piece.
  struct Sample { Dir3 p; double weight; };
  std::vector<Sample> samples;
  {
    const AxisColumns& ac = all.front();
    for (int j = 0; j < ac.nv; ++j)
      for (int i = 0; i < ac.nu; ++i) {
        const std::size_t col = static_cast<std::size_t>(j) * static_cast<std::size_t>(ac.nu) + static_cast<std::size_t>(i);
        for (std::uint32_t k = ac.start[col]; k + 1 < ac.start[col + 1]; k += 2) {
          const double u = ac.lo[0] + (i + 0.5) * ac.cell, v = ac.lo[1] + (j + 0.5) * ac.cell, w = 0.5 * (ac.z[k] + ac.z[k + 1]);
          samples.push_back({{ac.e1[0] * u + ac.e2[0] * v + ac.w[0] * w, ac.e1[1] * u + ac.e2[1] * v + ac.w[1] * w, ac.e1[2] * u + ac.e2[2] * v + ac.w[2] * w}, (ac.z[k + 1] - ac.z[k]) * ac.cell * ac.cell});
        }
      }
  }
  const auto inside = [](const std::vector<HalfSpace>& sides, const Dir3& p) {
    for (const HalfSpace& h : sides)
      if ((dot3(h.n, p) >= h.d) != h.above) return false;
    return true;
  };

  while (out.cuts < options.maxCuts) {
    std::size_t worst = states.size();
    for (std::size_t i = 0; i < states.size(); ++i)
      if (!states[i].stuck && fractionOf(states[i]) > options.acceptTrappedFraction && (worst == states.size() || fractionOf(states[i]) > fractionOf(states[worst]))) worst = i;
    if (worst == states.size()) break;
    if (elapsed() > options.budgetSeconds) { out.budgetSpent = true; break; }
    State& s = states[worst];

    // The piece's own sample points: centre, principal axes.
    std::vector<const Sample*> mine;
    double centre[3] = {0, 0, 0}, total = 0;
    for (const Sample& p : samples)
      if (inside(s.sides, p.p)) {
        mine.push_back(&p);
        total += p.weight;
        for (int a = 0; a < 3; ++a) centre[a] += p.weight * p.p[static_cast<std::size_t>(a)];
      }
    if (mine.empty()) { s.stuck = true; continue; }
    for (double& c : centre) c /= total;
    std::array<double, 9> cov{};
    for (const Sample* p : mine)
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) cov[static_cast<std::size_t>(r * 3 + c)] += p->weight * (p->p[static_cast<std::size_t>(r)] - centre[r]) * (p->p[static_cast<std::size_t>(c)] - centre[c]) / total;
    std::vector<Dir3> normals{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const auto addNormal = [&](const Dir3& cand) {
      for (const Dir3& n : normals)
        if (std::fabs(dot3(n, cand)) > 0.985) return;
      normals.push_back(cand);
    };
    for (const Dir3& pa : principalAxes(cov)) addNormal(pa);
    addNormal(dirs[s.best.axis]);  // a cut square to the piece's best release axis leaves a flat cap on the pour side

    struct Candidate { HalfSpace plane; double score = 1e300; Best above, below; double solidAbove = 0, solidBelow = 0; };
    Candidate best;
    const double currentFraction = fractionOf(s);
    for (const Dir3& n : normals) {
      throwIfCancelled(hooks);
      double lo = 1e300, hi = -1e300;
      for (const Sample* p : mine) {
        const double t = dot3(n, p->p);
        lo = std::min(lo, t);
        hi = std::max(hi, t);
      }
      if (hi - lo < 6 * out.voxelMm) continue;
      // Cross-section profile (volume per slab); its local minima away from the ends are the necks.
      constexpr int kSlabs = 40;
      std::vector<double> profile(kSlabs, 0);
      for (const Sample* p : mine) profile[static_cast<std::size_t>(std::min(kSlabs - 1, static_cast<int>((dot3(n, p->p) - lo) / (hi - lo) * kSlabs)))] += p->weight;
      std::vector<double> smooth(kSlabs, 0);
      for (int i = 0; i < kSlabs; ++i) {
        double sum = 0;
        int count = 0;
        for (int k = std::max(0, i - 1); k <= std::min(kSlabs - 1, i + 1); ++k) { sum += profile[static_cast<std::size_t>(k)]; ++count; }
        smooth[static_cast<std::size_t>(i)] = sum / count;
      }
      std::vector<std::pair<double, int>> minima;
      for (int i = 4; i < kSlabs - 4; ++i) {
        if (!(smooth[static_cast<std::size_t>(i)] <= smooth[static_cast<std::size_t>(i - 1)] && smooth[static_cast<std::size_t>(i)] < smooth[static_cast<std::size_t>(i + 1)])) continue;
        double left = 0, right = 0;
        for (int k = 0; k < i; ++k) left = std::max(left, smooth[static_cast<std::size_t>(k)]);
        for (int k = i + 1; k < kSlabs; ++k) right = std::max(right, smooth[static_cast<std::size_t>(k)]);
        minima.push_back({std::min(left, right) - smooth[static_cast<std::size_t>(i)], i});
      }
      std::sort(minima.begin(), minima.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
      std::vector<double> offsets;
      for (std::size_t k = 0; k < minima.size() && k < 4; ++k) offsets.push_back(lo + (minima[k].second + 0.5) / kSlabs * (hi - lo));
      for (const double f : {0.2, 0.35, 0.5, 0.65, 0.8}) offsets.push_back(lo + f * (hi - lo));
      std::vector<double> kept;
      for (const double o : offsets) {
        bool near = false;
        for (const double k : kept)
          if (std::fabs(k - o) < 0.025 * (hi - lo)) near = true;
        if (!near) kept.push_back(o);
      }
      for (const double offset : kept) {
        if (elapsed() > options.budgetSeconds) { out.budgetSpent = true; break; }
        Candidate c;
        c.plane = {n, offset, true};
        std::vector<HalfSpace> upper = s.sides, lower = s.sides;
        upper.push_back({n, offset, true});
        lower.push_back({n, offset, false});
        c.above = bestAxis(all, upper, s.best.axis, 0, hooks);
        c.below = bestAxis(all, lower, s.best.axis, 0, hooks);
        c.solidAbove = c.above.solid;
        c.solidBelow = c.below.solid;
        if (std::min(c.solidAbove, c.solidBelow) < options.minPieceFraction * s.best.solid) continue;
        c.score = (c.above.trapped + c.below.trapped) / std::max(1e-12, s.best.solid) + options.cutPenaltyFraction;
        if (c.score < best.score) best = std::move(c);
      }
    }
    if (best.score >= currentFraction || best.above.trapped + best.below.trapped > options.requiredReduction * s.best.trapped) {  // no cut reduces the trapped mold enough
      s.stuck = true;
      continue;
    }
    State above, below;
    above.sides = below.sides = s.sides;
    above.sides.push_back({best.plane.n, best.plane.d, true});
    below.sides.push_back({best.plane.n, best.plane.d, false});
    above.best = best.above;
    below.best = best.below;
    states[worst] = std::move(above);
    states.push_back(std::move(below));
    ++out.cuts;
  }

  out.clean = true;
  for (const State& s : states) {
    SplitRegion r;
    for (const HalfSpace& h : s.sides) r.sides.push_back({SplitPlane{{h.n[0], h.n[1], h.n[2]}, h.d}, h.above});
    r.volumeMm3 = s.best.solid;
    r.trappedMm3 = s.best.trapped;
    r.trappedFraction = fractionOf(s);
    r.axis = {dirs[s.best.axis][0], dirs[s.best.axis][1], dirs[s.best.axis][2]};
    if (r.trappedFraction > options.acceptTrappedFraction) out.clean = false;
    out.regions.push_back(std::move(r));
  }
  out.seconds = elapsed();
  out.ran = true;
  out.note = std::to_string(out.cuts) + " cut(s), " + std::to_string(out.regions.size()) + " piece(s), columns " + std::to_string(out.voxelMm) + " mm wide; uncut, " + std::to_string(100 * out.wholeTrappedFraction) +
             " % of the product's volume is trapped mold for the best of " + std::to_string(dirs.size()) + " axes";
  return out;
}

}  // namespace craft
