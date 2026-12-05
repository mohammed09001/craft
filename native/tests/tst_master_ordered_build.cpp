// Step 052: ways to make the two halves of an ordered partition (step 051) as solids, compared on examples. A partition of the voxel model is, on every line along the first direction (here +Z),
// a cut: B is under it and A over it. So the two regions are R_B = {z < c(x, y)} and R_A = the rest of the envelope, and the halves are the envelope's parts less the product, exactly:
//   B = R_B - P,   A = E - R_B - P.
// Where the cut meets the product the halves are the product's own surface; only the cut itself is free. The methods differ in the cut:
//   M1 staircase  c is the voxel partition's own cut (columns of boxes, joined);
//   M2 smooth     c is a continuous height field kept inside the bounds of each column (the product's last point on the line below it, the first point blocked along the second direction above it),
//                 smoothed by relaxation, and used only if the voxel partition it makes passes the checker again.
// Both are built with the Boolean kernel, then held to what a plan needs: each half one closed solid, the two and the product exactly filling the envelope, A out along +Z clear of B and the
// product, B out along the second direction clear of the product (the kernel's own sweep, `verifySweep`), the time, the triangles, and the smoothness of the cut.

#include <QtTest>

#include <chrono>
#include <cmath>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterOrderedPartition.h"
#include "master/MasterSeamField.h"
#include "master/MasterSweep.h"
#include "geometry/TriangleTree.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

using V = std::array<double, 3>;

OrderedProblem problemOf(const MeshPayload& mesh, const V& second, int resolution) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Bounds3 bounds = emptyBounds();
  for (std::size_t i = 0; i < mesh.vertexCount(); ++i)
    for (int a = 0; a < 3; ++a) {
      bounds.min[a] = std::min(bounds.min[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
      bounds.max[a] = std::max(bounds.max[a], mesh.positions[3 * i + static_cast<std::size_t>(a)]);
    }
  OrderedProblem p;
  const double margin = 6, longest = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z}) + 2 * margin;
  p.grid.voxel = longest / resolution;
  for (int a = 0; a < 3; ++a) {
    p.grid.origin[a] = bounds.min[a] - margin;
    p.grid.n[a] = std::max(1, static_cast<int>(std::ceil((bounds.max[a] - bounds.min[a] + 2 * margin) / p.grid.voxel)));
  }
  p.solid = voxels::voxelise(p.grid, positions, mesh.indices, {});
  p.blockedFirst = exactBlockedMask(p.grid, p.solid, positions, mesh.indices, {0, 0, 1});
  p.blockedSecond = exactBlockedMask(p.grid, p.solid, positions, mesh.indices, second);
  p.axis = 2;
  p.positive = true;
  return p;
}

struct Built {
  bool built = false;
  std::string why;
  MeshPayload a, b;
  double ms = 0;
  int conflicts = 0;             // M2: vertices where the bounds of the columns around them do not meet
  int steps = 0;                 // distinct heights of the cut (M1) or vertices (M2)
  std::size_t checkerViolations = 0;  // M2: what the voxel partition made from the smooth cut still breaks
};

enum class Method { Staircase, Smooth, ExactStaircase };

Built buildHalves(IMeshGeometryEngine& engine, const MeshPayload& product, const OrderedProblem& p, const std::vector<std::uint8_t>& labels, Method method) {
  Built out;
  const auto t0 = std::chrono::steady_clock::now();
  const voxels::Grid& g = p.grid;
  const int nx = g.n[0], ny = g.n[1], nz = g.n[2];
  const double v = g.voxel, z0 = g.origin[2];
  const auto col = [&](int i, int j) { return static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i); };
  std::vector<double> c0(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny), nz), lo(c0.size(), 0), hi(c0.size(), nz);
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) {
      int lastSolid = -1, firstA = nz;
      for (int k = 0; k < nz; ++k) {
        const std::size_t idx = g.index(i, j, k);
        if (p.solid[idx]) lastSolid = k;
        else if (labels[idx] == 1 && firstA == nz) firstA = k;
      }
      c0[col(i, j)] = firstA;
      lo[col(i, j)] = lastSolid + 1;
      int firstBlocked = nz;
      for (int k = lastSolid + 1; k < nz && firstBlocked == nz; ++k)
        if (p.blockedSecond[g.index(i, j, k)]) firstBlocked = k;
      hi[col(i, j)] = firstBlocked;
    }
  const SolidPtr envelope = engine.box({{g.origin[0], g.origin[1], g.origin[2]}, {g.origin[0] + nx * v, g.origin[1] + ny * v, g.origin[2] + nz * v}});
  const SolidPtr part = engine.solidFromMesh(product, 5e-7, "product");
  SolidPtr regionB;
  if (method == Method::ExactStaircase) {
    // M4a: the staircase of M1 with every column's height lifted to the product's front surface over that column (measured by rays down from above at 7 x 7 points of the column and at the
    // product's vertices in it) and held under the first point the second direction cannot clear.
    const TriangleTree<double> tree(product.positions.data(), product.indices.data(), product.indices.size() / 3);
    std::vector<double> exactLo(c0.size(), -1e300);
    const double top = g.origin[2] + nz * v + 1.0;
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        double best = -1e300;
        for (int sy = 0; sy < 7; ++sy)
          for (int sx = 0; sx < 7; ++sx) {
            const double x = g.origin[0] + (i + (sx + 0.5) / 7.0) * v, y = g.origin[1] + (j + (sy + 0.5) / 7.0) * v;
            double hitZ = -1e300;
            tree.rayCast({x, y, top}, {0, 0, -1}, 0.0, [&](std::uint32_t, double t) {
              hitZ = top - t;
              return false;
            });
            best = std::max(best, hitZ);
          }
        exactLo[col(i, j)] = best;
      }
    for (std::size_t k = 0; k < product.vertexCount(); ++k) {
      const int i = static_cast<int>(std::floor((product.positions[3 * k] - g.origin[0]) / v)), j = static_cast<int>(std::floor((product.positions[3 * k + 1] - g.origin[1]) / v));
      if (i >= 0 && j >= 0 && i < nx && j < ny) exactLo[col(i, j)] = std::max(exactLo[col(i, j)], product.positions[3 * k + 2]);
    }
    std::vector<SolidPtr> boxes;
    std::vector<double> heights;
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        double c = z0 + c0[col(i, j)] * v;
        const double lowest = exactLo[col(i, j)] > -1e299 ? exactLo[col(i, j)] + 1e-3 : -1e300, highest = z0 + hi[col(i, j)] * v;
        if (lowest > highest) ++out.conflicts;
        c = std::max(c, lowest);
        if (lowest <= highest) c = std::min(c, std::max(highest, lowest));
        if (c <= z0 + 1e-6) continue;
        heights.push_back(c);
        boxes.push_back(engine.box({{g.origin[0] + i * v, g.origin[1] + j * v, z0}, {g.origin[0] + (i + 1) * v, g.origin[1] + (j + 1) * v, std::min(c, g.origin[2] + nz * v)}}));
      }
    std::sort(heights.begin(), heights.end());
    out.steps = static_cast<int>(std::unique(heights.begin(), heights.end()) - heights.begin());
    if (boxes.empty()) {
      out.why = "no B";
      return out;
    }
    regionB = engine.unionOf(boxes);
  } else if (method == Method::Staircase) {
    std::vector<SolidPtr> boxes;
    std::vector<double> heights;
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx;) {
        const double c = c0[col(i, j)];
        int e = i;
        while (e + 1 < nx && c0[col(e + 1, j)] == c) ++e;
        if (c > 0) boxes.push_back(engine.box({{g.origin[0] + i * v, g.origin[1] + j * v, z0}, {g.origin[0] + (e + 1) * v, g.origin[1] + (j + 1) * v, z0 + c * v}}));
        heights.push_back(c);
        i = e + 1;
      }
    std::sort(heights.begin(), heights.end());
    out.steps = static_cast<int>(std::unique(heights.begin(), heights.end()) - heights.begin());
    if (boxes.empty()) {
      out.why = "no B";
      return out;
    }
    regionB = engine.unionOf(boxes);
  } else {
    HeightField f;
    f.nx = nx;
    f.ny = ny;
    f.x0 = g.origin[0];
    f.y0 = g.origin[1];
    f.dx = f.dy = v;
    const std::size_t W = static_cast<std::size_t>(nx + 1);
    std::vector<double> vlo(W * static_cast<std::size_t>(ny + 1)), vhi(vlo.size()), val(vlo.size());
    for (int q = 0; q <= ny; ++q)
      for (int pi = 0; pi <= nx; ++pi) {
        double l = 0, h = nz, sum = 0;
        int count = 0;
        for (int dj = -1; dj <= 0; ++dj)
          for (int di = -1; di <= 0; ++di) {
            const int i = pi + di, j = q + dj;
            if (i < 0 || j < 0 || i >= nx || j >= ny) continue;
            l = std::max(l, lo[col(i, j)]);
            h = std::min(h, hi[col(i, j)]);
            sum += c0[col(i, j)];
            ++count;
          }
        const std::size_t at = static_cast<std::size_t>(q) * W + static_cast<std::size_t>(pi);
        if (l > h) {
          ++out.conflicts;
          const double mid = 0.5 * (l + h);
          l = h = mid;
        }
        vlo[at] = l;
        vhi[at] = h;
        val[at] = std::clamp(count > 0 ? sum / count : 0.0, l, h);
      }
    for (int sweep = 0; sweep < 300; ++sweep)
      for (int q = 0; q <= ny; ++q)
        for (int pi = 0; pi <= nx; ++pi) {
          double s = 0;
          int n = 0;
          if (pi > 0) { s += val[static_cast<std::size_t>(q) * W + static_cast<std::size_t>(pi - 1)]; ++n; }
          if (pi < nx) { s += val[static_cast<std::size_t>(q) * W + static_cast<std::size_t>(pi + 1)]; ++n; }
          if (q > 0) { s += val[static_cast<std::size_t>(q - 1) * W + static_cast<std::size_t>(pi)]; ++n; }
          if (q < ny) { s += val[static_cast<std::size_t>(q + 1) * W + static_cast<std::size_t>(pi)]; ++n; }
          const std::size_t at = static_cast<std::size_t>(q) * W + static_cast<std::size_t>(pi);
          val[at] = std::clamp(s / n, vlo[at], vhi[at]);
        }
    f.h.resize(val.size());
    for (std::size_t k = 0; k < val.size(); ++k) f.h[k] = z0 + val[k] * v;
    out.steps = static_cast<int>(f.h.size());
    // what the voxel partition made from this cut still breaks
    std::vector<std::uint8_t> remade(g.count(), 0);
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t idx = g.index(i, j, k);
          if (p.solid[idx]) continue;
          const double cx = (g.centre(0, i) - f.x0) / v, cy = (g.centre(1, j) - f.y0) / v;
          const int ci = std::clamp(static_cast<int>(cx), 0, nx - 1), cj = std::clamp(static_cast<int>(cy), 0, ny - 1);
          const double fx = cx - ci, fy = cy - cj;
          const double h = (1 - fx) * (1 - fy) * f.at(ci, cj) + fx * (1 - fy) * f.at(ci + 1, cj) + (1 - fx) * fy * f.at(ci, cj + 1) + fx * fy * f.at(ci + 1, cj + 1);
          remade[idx] = g.centre(2, k) < h ? 2 : 1;
        }
    out.checkerViolations = checkOrderedPartition(p, remade).violations.size();
    regionB = engine.solidFromMesh(heightFieldBody(f, z0 - 1.0), 5e-7, "cut");
    regionB = engine.intersect(regionB, envelope);
  }
  const SolidPtr b = engine.subtract(regionB, part);
  const SolidPtr a = engine.subtract(engine.subtract(envelope, regionB), part);
  out.a = engine.meshFromSolid(a, {}, "half A");
  out.b = engine.meshFromSolid(b, {}, "half B");
  out.built = !a->isEmpty() && !b->isEmpty();
  out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  return out;
}

}  // namespace

class TstMasterOrderedBuild : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();
  MasterProcessProfile profile_;

  MeshPayload blockWithHoles(bool x, bool y, bool z) {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    if (x) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));
    if (y) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {5.17, 4, 4.91}));
    if (z) part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 0, 1}, {-5.21, 5.07, 4}));
    return engine_->meshFromSolid(part, {}, "block with blind holes");
  }

  double sweepOverlap(const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles) {
    return verifySweep(*engine_, moving, movingMesh, dz, obstacles, profile_, 5e-7, 1e-3, {}, 0).overlapMm3;
  }

  /// A mesh turned so that `axis` becomes +Z.
  MeshPayload turned(const MeshPayload& m, const V& axis) {
    const std::vector<float> positions(m.positions.begin(), m.positions.end());
    return rotatedMesh(positions, m.indices, frameForAxis(axis));
  }

  void evaluate(const char* name, const MeshPayload& product, const V& second, Method method, bool expectFeasible, int thickness = 0) {
    OrderedProblem p = problemOf(product, second, 48);
    p.thicknessVoxels = thickness;
    const OrderedResult r = searchOrderedPartition(p);
    QVERIFY2(r.verdict == OrderedVerdict::Feasible, r.reason.c_str());
    const Built built = buildHalves(*engine_, product, p, r.labels, method);
    const char* label = method == Method::Staircase ? "M1 staircase" : method == Method::Smooth ? "M2 smooth   " : "M4a exact   ";
    if (!built.built) {
      qInfo("%-24s %s not built: %s", name, label, built.why.c_str());
      QVERIFY(!expectFeasible);
      return;
    }
    const MasterBodyFacts fa = analyzeSolidBody(built.a), fb = analyzeSolidBody(built.b);
    const SolidPtr sa = engine_->solidFromMesh(built.a, 5e-7, "A"), sb = engine_->solidFromMesh(built.b, 5e-7, "B"), sp = engine_->solidFromMesh(product, 5e-7, "P");
    const double envelopeVolume = (p.grid.n[0] * p.grid.voxel) * (p.grid.n[1] * p.grid.voxel) * (p.grid.n[2] * p.grid.voxel);
    const double sum = sa->volume() + sb->volume() + sp->volume();
    // A out along +Z against B and the product; B out along the second direction against the product, in a frame where that direction is +Z
    const double aOverlap = sweepOverlap(sa, built.a, 1, {&built.b, &product});
    const MeshPayload bTurned = turned(built.b, second), pTurned = turned(product, second);
    const double bOverlap = sweepOverlap(engine_->solidFromMesh(bTurned, 5e-7, "B turned"), bTurned, 1, {&pTurned});
    qInfo("%-24s bridge %d %s %6.0f ms; A: %zu triangles, %d body(ies), closed %s; B: %zu triangles, %d body(ies), closed %s; volumes add to %.3f of the envelope; A sweep overlap %.4f mm^3, B sweep overlap %.4f mm^3; cut: %d %s%s",
          name, 2 * thickness + 1, label, built.ms, built.a.triangleCount(), fa.componentCount, fa.watertight && fa.manifold ? "yes" : "NO", built.b.triangleCount(), fb.componentCount, fb.watertight && fb.manifold ? "yes" : "NO", sum / envelopeVolume,
          aOverlap, bOverlap, built.steps, method == Method::Smooth ? "vertices" : "distinct heights", method == Method::Smooth ? (", " + std::to_string(built.conflicts) + " conflict(s), the voxel check on it: " + std::to_string(built.checkerViolations) + " violation(s)").c_str() : "");
    QVERIFY(std::fabs(sum / envelopeVolume - 1.0) < 1e-3);
    if (fb.componentCount > 1) {
      std::string sizes;
      for (const SolidPtr& piece : engine_->decompose(sb)) sizes += (sizes.empty() ? "" : ", ") + std::to_string(piece->volume()) + " mm^3 at z " + std::to_string(piece->bounds().min.z) + ".." + std::to_string(piece->bounds().max.z);
      qInfo("    B's bodies: %s", sizes.c_str());
    }
  }

 private slots:
  void theStaircaseCutIsBuiltAndMeasuredOnTwoExamplesAndABox() {
    evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, Method::Staircase, true);
    evaluate("holes +z and +x", blockWithHoles(true, false, true), {1, 0, 0}, Method::Staircase, true);
    evaluate("box, +z then -z", box(30, 20, 40), {0, 0, -1}, Method::Staircase, true);
  }

  void theSmoothCutIsBuiltAndMeasuredOnTheSameExamples() {
    evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, Method::Smooth, true);
    evaluate("holes +z and +x", blockWithHoles(true, false, true), {1, 0, 0}, Method::Smooth, true);
    evaluate("box, +z then -z", box(30, 20, 40), {0, 0, -1}, Method::Smooth, true);
  }

  void aThickerBridgeIsTriedBeforeTheHalvesAreBuilt() {
    // bridges of 3 and 5 voxels: B is still two bodies in the continuum (below); 7 voxels is more than the mold allows
    for (const int t : {1, 2}) {
      evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, Method::Staircase, true, t);
      evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, Method::Smooth, true, t);
    }
  }

  void aCylinderWithASilhouetteIsBuiltToo() {
    evaluate("cylinder, +z then -z", cylinder(15, 40, 48), {0, 0, -1}, Method::Staircase, true);
    evaluate("cylinder, +z then -z", cylinder(15, 40, 48), {0, 0, -1}, Method::Smooth, true);
    // (a sphere is not built: its voxel model has 10 mold voxels that the exact rays call blocked both ways, a disagreement between the voxel solid and the rays at the surface, so the partition
    // search itself says "trapped" there)
  }

  void anExactStaircaseIsTriedToo() {
    evaluate("holes +z and +y", blockWithHoles(false, true, true), {0, 1, 0}, Method::ExactStaircase, true);
    evaluate("holes +z and +x", blockWithHoles(true, false, true), {1, 0, 0}, Method::ExactStaircase, true);
    evaluate("box, +z then -z", box(30, 20, 40), {0, 0, -1}, Method::ExactStaircase, true);
    evaluate("cylinder, +z then -z", cylinder(15, 40, 48), {0, 0, -1}, Method::ExactStaircase, true);
  }
};

QTEST_GUILESS_MAIN(TstMasterOrderedBuild)
#include "tst_master_ordered_build.moc"
