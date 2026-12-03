#include "TranslationClearance.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "geometry/TriangleTree.h"

namespace craft {

namespace {

/// A face seen along the motion: z is flipped for a motion toward -z, so "ahead" is always "greater z".
struct Face {
  std::array<double, 3> x{}, y{}, z{};
  double slopeX = 0, slopeY = 0;  // z = z[0] + slopeX (x - x[0]) + slopeY (y - y[0])
  double nz = 0;                  // |n_z| of the unit normal
  double zAt(double px, double py) const {
    // Clamped to the face's own heights: on a face nearly parallel to the motion the plane formula magnifies the rounding of (px, py).
    return std::clamp(z[0] + slopeX * (px - x[0]) + slopeY * (py - y[0]), std::min({z[0], z[1], z[2]}), std::max({z[0], z[1], z[2]}));
  }
  AlignedBox box() const {
    return {{std::min({x[0], x[1], x[2]}), std::min({y[0], y[1], y[2]}), std::min({z[0], z[1], z[2]})},
            {std::max({x[0], x[1], x[2]}), std::max({y[0], y[1], y[2]}), std::max({z[0], z[1], z[2]})}};
  }
};

/// A tree over some faces: their corners are copied once into one array (a Face keeps its x, y and z apart) and the tree reads them there.
struct FaceTree {
  std::vector<double> positions;
  std::vector<std::uint32_t> indices;
  TriangleTree<double> tree;
  static std::vector<double> corners(const std::vector<Face>& faces) {
    std::vector<double> p;
    p.reserve(9 * faces.size());
    for (const Face& f : faces)
      for (std::size_t k = 0; k < 3; ++k) p.insert(p.end(), {f.x[k], f.y[k], f.z[k]});
    return p;
  }
  explicit FaceTree(const std::vector<Face>& faces) : positions(corners(faces)), indices(3 * faces.size()), tree(positions.data(), fill(indices), faces.size()) {}
  static const std::uint32_t* fill(std::vector<std::uint32_t>& v) {
    std::iota(v.begin(), v.end(), std::uint32_t{0});
    return v.data();
  }
};

/// Appends the faces of `mesh` whose outward normal makes `side` x direction x n_z exceed the sliding sine (+1: leading faces, -1: trailing faces).
void collect(const MeshPayload& mesh, double direction, double side, double slidingSine, std::vector<Face>& out) {
  for (std::size_t t = 0; t < mesh.triangleCount(); ++t) {
    double p[3][3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t v = mesh.indices[3 * t + k];
      for (std::size_t a = 0; a < 3; ++a) p[k][a] = mesh.positions[3 * v + a];
    }
    const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2];
    const double vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
    const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (!(length > 0) || !std::isfinite(length) || !(side * direction * nz / length > slidingSine)) continue;
    Face f;
    for (std::size_t k = 0; k < 3; ++k) {
      f.x[k] = p[k][0];
      f.y[k] = p[k][1];
      f.z[k] = direction * p[k][2];
    }
    f.slopeX = -direction * nx / nz;
    f.slopeY = -direction * ny / nz;
    f.nz = std::fabs(nz) / length;
    out.push_back(f);
  }
}

struct Polygon {
  std::array<std::array<double, 2>, 24> p;
  std::size_t n = 0;
};

/// The overlap of the two footprints: `a`'s triangle cut by the three sides of `b`'s.
Polygon footprintOverlap(const Face& a, const Face& b) {
  Polygon poly;
  for (std::size_t k = 0; k < 3; ++k) poly.p[poly.n++] = {a.x[k], a.y[k]};
  const double turn = (b.x[1] - b.x[0]) * (b.y[2] - b.y[0]) - (b.y[1] - b.y[0]) * (b.x[2] - b.x[0]);
  const double sign = turn >= 0 ? 1.0 : -1.0;
  for (std::size_t e = 0; e < 3 && poly.n > 0; ++e) {
    const std::size_t f = (e + 1) % 3;
    const auto inside = [&](const std::array<double, 2>& q) { return sign * ((b.x[f] - b.x[e]) * (q[1] - b.y[e]) - (b.y[f] - b.y[e]) * (q[0] - b.x[e])); };
    Polygon next;
    for (std::size_t i = 0; i < poly.n; ++i) {
      const auto& s = poly.p[i];
      const auto& t = poly.p[(i + 1) % poly.n];
      const double ds = inside(s), dt = inside(t);
      if (ds >= 0 && next.n < next.p.size()) next.p[next.n++] = s;
      if ((ds >= 0) != (dt >= 0) && next.n < next.p.size()) {
        const double k = ds / (ds - dt);
        next.p[next.n++] = {s[0] + k * (t[0] - s[0]), s[1] + k * (t[1] - s[1])};
      }
    }
    poly = next;
  }
  return poly;
}

/// Twice the area over the perimeter: for a strip, its width.
double widthOf(const Polygon& poly) {
  double twice = 0, perimeter = 0;
  for (std::size_t i = 0; i < poly.n; ++i) {
    const auto& u = poly.p[i];
    const auto& v = poly.p[(i + 1) % poly.n];
    twice += (u[0] - poly.p[0][0]) * (v[1] - poly.p[0][1]) - (v[0] - poly.p[0][0]) * (u[1] - poly.p[0][1]);
    perimeter += std::hypot(v[0] - u[0], v[1] - u[1]);
  }
  return perimeter > 0 ? std::fabs(twice) / perimeter : 0.0;
}

}  // namespace

TranslationClearance translationClearance(const MeshPayload& moving, const std::vector<const MeshPayload*>& obstacles, double direction, double slidingSine,
                                          const MasterMoldEngineHooks& hooks, double minWidthMm) {
  TranslationClearance result;
  const double dir = direction >= 0 ? 1.0 : -1.0;
  std::vector<Face> ahead, trailing;
  for (const MeshPayload* mesh : obstacles) collect(*mesh, dir, 1.0, slidingSine, ahead);
  collect(moving, dir, -1.0, slidingSine, trailing);
  if (ahead.empty() || trailing.empty()) return result;
  const FaceTree aheadTree(ahead);
  const TriangleTree<double>& tree = aheadTree.tree;
  // The moving body's whole surface, to measure how much of it a line holds below a height: sum over its faces under that line of (leaving ? + : -) min(z, h).
  std::vector<Face> surface = trailing;
  const std::size_t entering = surface.size();
  collect(moving, dir, 1.0, 0.0, surface);
  const FaceTree surfaceFaces(surface);
  const TriangleTree<double>& surfaceTree = surfaceFaces.tree;
  const double inf = std::numeric_limits<double>::infinity();
  const auto materialBelow = [&](double x, double y, double h) {
    double length = 0;
    int balance = 0;  // a line through a closed body leaves it as often as it enters
    surfaceTree.queryBox({{x, y, -inf}, {x, y, inf}}, [&](std::uint32_t j) {
      const Face& f = surface[j];
      const double turn = (f.x[1] - f.x[0]) * (f.y[2] - f.y[0]) - (f.y[1] - f.y[0]) * (f.x[2] - f.x[0]);
      for (std::size_t e = 0; e < 3; ++e) {
        const std::size_t n = (e + 1) % 3;
        if (!(turn * ((f.x[n] - f.x[e]) * (y - f.y[e]) - (f.y[n] - f.y[e]) * (x - f.x[e])) > 0)) return true;  // the line misses this face
      }
      balance += j < entering ? -1 : 1;
      length += (j < entering ? -1.0 : 1.0) * std::min(f.zAt(x, y), h);
      return true;
    });
    if (balance != 0) {
      ++result.columnsDiscarded;
      return 0.0;
    }
    return std::max(0.0, length);
  };
  for (std::size_t g = 0; g < trailing.size(); ++g) {
    if ((g & 0x3FF) == 0) throwIfCancelled(hooks);
    const Face& s = trailing[g];
    AlignedBox query = s.box();
    query.hi[2] = std::numeric_limits<double>::infinity();  // every obstacle face over this footprint that reaches past the face's rearmost point
    tree.queryBox(query, [&](std::uint32_t i) {
      const Face& o = ahead[i];
      const double reach = o.box().hi[2] - query.lo[2];  // the most this pair could penetrate
      if (!(reach > result.thicknessMm) && !(reach > result.depthMm) && !(reach > result.columnThicknessMm)) return true;
      ++result.pairsTested;
      const Polygon poly = footprintOverlap(o, s);
      if (poly.n < 3 || !(widthOf(poly) > minWidthMm)) return true;
      // Column samples inside the overlap (its middle and points toward each corner), never on an edge, where a line would meet two faces.
      double cx = 0, cy = 0;
      for (std::size_t k = 0; k < poly.n; ++k) {
        cx += poly.p[k][0] / static_cast<double>(poly.n);
        cy += poly.p[k][1] / static_cast<double>(poly.n);
      }
      for (std::size_t k = 0; k <= poly.n; ++k) {
        const double px = k == poly.n ? cx : 0.9 * poly.p[k][0] + 0.1 * cx, py = k == poly.n ? cy : 0.9 * poly.p[k][1] + 0.1 * cy;
        const double h = o.zAt(px, py);
        if (!(h - s.zAt(px, py) > 0)) continue;
        const double thickness = materialBelow(px, py, h) * std::max(o.nz, s.nz);
        result.columnThicknessMm = std::max(result.columnThicknessMm, thickness);
      }
      for (std::size_t k = 0; k < poly.n; ++k) {
        const double px = poly.p[k][0], py = poly.p[k][1];
        const double depth = o.zAt(px, py) - s.zAt(px, py);
        if (depth <= 0) continue;
        result.depthMm = std::max(result.depthMm, depth);
        const double thickness = depth * std::max(o.nz, s.nz);
        if (thickness > result.thicknessMm) {
          result.thicknessMm = thickness;
          result.witness = {px, py, dir * s.zAt(px, py)};
        }
      }
      return true;
    });
  }
  return result;
}

}  // namespace craft
