#include "InitialOverlap.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace craft {

namespace {

using V = std::array<double, 3>;
V sub(const V& a, const V& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V add(const V& a, const V& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V mul(const V& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
double dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V cross(const V& a, const V& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
double norm(const V& a) { return std::sqrt(dot(a, a)); }

struct Tri {
  V p[3];
  V n{};         // unit normal (zero for a degenerate triangle)
  double d = 0;  // plane: n . x = d
  V lo{}, hi{};
};

std::vector<Tri> trianglesOf(const MeshPayload& m) {
  std::vector<Tri> out;
  out.reserve(m.triangleCount());
  for (std::size_t t = 0; t < m.triangleCount(); ++t) {
    Tri tri;
    for (int k = 0; k < 3; ++k) {
      const std::size_t v = m.indices[3 * t + static_cast<std::size_t>(k)];
      tri.p[k] = {m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]};
    }
    const V c = cross(sub(tri.p[1], tri.p[0]), sub(tri.p[2], tri.p[0]));
    const double len = norm(c);
    if (!(len > 0)) continue;
    tri.n = mul(c, 1 / len);
    tri.d = dot(tri.n, tri.p[0]);
    for (int a = 0; a < 3; ++a) {
      tri.lo[a] = std::min({tri.p[0][a], tri.p[1][a], tri.p[2][a]});
      tri.hi[a] = std::max({tri.p[0][a], tri.p[1][a], tri.p[2][a]});
    }
    out.push_back(tri);
  }
  return out;
}

bool boxesApart(const Tri& a, const Tri& b, double slack) {
  for (int k = 0; k < 3; ++k)
    if (a.hi[k] < b.lo[k] - slack || b.hi[k] < a.lo[k] - slack) return true;
  return false;
}

/// The interval of triangle `t` along the line of the two planes (direction `dir`, origin-free parameter = dot(dir, x)), where its corners lie at signed distances `s` from the other plane.
bool intervalAlong(const Tri& t, const double s[3], const V& dir, double& lo, double& hi) {
  lo = std::numeric_limits<double>::infinity();
  hi = -std::numeric_limits<double>::infinity();
  bool any = false;
  for (int i = 0; i < 3; ++i) {
    const int j = (i + 1) % 3;
    if ((s[i] > 0 && s[j] < 0) || (s[i] < 0 && s[j] > 0)) {
      const double u = s[i] / (s[i] - s[j]);
      const double param = dot(dir, add(t.p[i], mul(sub(t.p[j], t.p[i]), u)));
      lo = std::min(lo, param);
      hi = std::max(hi, param);
      any = true;
    } else if (s[i] == 0) {
      const double param = dot(dir, t.p[i]);
      lo = std::min(lo, param);
      hi = std::max(hi, param);
      any = true;
    }
  }
  return any;
}

/// A proper crossing of two triangles: each has corners strictly on both sides of the other's plane, and the pieces of the line they share overlap by more than `tol`.
bool crossesProperly(const Tri& a, const Tri& b, double tol, V& at) {
  double sa[3], sb[3];
  for (int k = 0; k < 3; ++k) {
    sa[k] = dot(b.n, a.p[k]) - b.d;  // corners of a against the plane of b
    sb[k] = dot(a.n, b.p[k]) - a.d;
    if (std::fabs(sa[k]) <= tol) sa[k] = 0;
    if (std::fabs(sb[k]) <= tol) sb[k] = 0;
  }
  const auto bothSides = [](const double s[3]) { return (s[0] < 0 || s[1] < 0 || s[2] < 0) && (s[0] > 0 || s[1] > 0 || s[2] > 0); };
  if (!bothSides(sa) || !bothSides(sb)) return false;
  V dir = cross(a.n, b.n);
  const double len = norm(dir);
  if (!(len > 1e-12)) return false;  // parallel planes
  dir = mul(dir, 1 / len);
  double alo, ahi, blo, bhi;
  if (!intervalAlong(a, sa, dir, alo, ahi) || !intervalAlong(b, sb, dir, blo, bhi)) return false;
  const double lo = std::max(alo, blo), hi = std::min(ahi, bhi);
  if (!(hi - lo > tol)) return false;
  // a point on the shared segment: the line through the closest point of the two planes
  const double denom = len * len;
  const V p0 = mul(add(mul(cross(b.n, dir), a.d), mul(cross(dir, a.n), b.d)), 1 / denom);
  at = add(p0, mul(dir, 0.5 * (lo + hi) - dot(dir, p0)));
  return true;
}

double distanceToTriangle(const V& p, const Tri& t) {
  // closest point on a triangle (Ericson)
  const V ab = sub(t.p[1], t.p[0]), ac = sub(t.p[2], t.p[0]), ap = sub(p, t.p[0]);
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  V q;
  if (d1 <= 0 && d2 <= 0) q = t.p[0];
  else {
    const V bp = sub(p, t.p[1]);
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) q = t.p[1];
    else {
      const double vc = d1 * d4 - d3 * d2;
      if (vc <= 0 && d1 >= 0 && d3 <= 0) q = add(t.p[0], mul(ab, d1 / (d1 - d3)));
      else {
        const V cp = sub(p, t.p[2]);
        const double d5 = dot(ab, cp), d6 = dot(ac, cp);
        if (d6 >= 0 && d5 <= d6) q = t.p[2];
        else {
          const double vb = d5 * d2 - d1 * d6;
          if (vb <= 0 && d2 >= 0 && d6 <= 0) q = add(t.p[0], mul(ac, d2 / (d2 - d6)));
          else {
            const double va = d3 * d6 - d5 * d4;
            if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) q = add(t.p[1], mul(sub(t.p[2], t.p[1]), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
            else {
              const double denom = 1 / (va + vb + vc);
              q = add(t.p[0], add(mul(ab, vb * denom), mul(ac, vc * denom)));
            }
          }
        }
      }
    }
  }
  return norm(sub(p, q));
}

/// Number of crossings of the ray p + s d (s > 0) with the triangles, or -1 when a hit is too close to an edge or parallel to call.
int crossingsOfRay(const V& p, const V& d, const std::vector<Tri>& tris) {
  int count = 0;
  for (const Tri& t : tris) {
    const V e1 = sub(t.p[1], t.p[0]), e2 = sub(t.p[2], t.p[0]);
    const V h = cross(d, e2);
    const double det = dot(e1, h);
    if (std::fabs(det) < 1e-14) continue;
    const double f = 1 / det;
    const V s = sub(p, t.p[0]);
    const double u = f * dot(s, h);
    const V q = cross(s, e1);
    const double v = f * dot(d, q);
    const double w = f * dot(e2, q);
    if (w <= 0) continue;
    constexpr double kEdge = 1e-9;
    if (u < -kEdge || v < -kEdge || u + v > 1 + kEdge) continue;
    if (u < kEdge || v < kEdge || u + v > 1 - kEdge) return -1;  // grazes an edge or a corner: this direction cannot be trusted
    ++count;
  }
  return count;
}

enum class Place { Inside, Outside, OnSurface, Unresolved };

Place placeOf(const V& p, const std::vector<Tri>& tris, double tol) {
  for (const Tri& t : tris)
    if (distanceToTriangle(p, t) <= tol) return Place::OnSurface;
  static const V directions[] = {{0.5773502691896258, 0.3141592653589793, 0.7547095802227720}, {-0.2718281828459045, 0.8660254037844386, 0.4142135623730951}, {0.1234567890123456, -0.6180339887498949, 0.7761252312344556}};
  int inside = 0, outside = 0;
  for (const V& raw : directions) {
    const V d = mul(raw, 1 / norm(raw));
    const int c = crossingsOfRay(p, d, tris);
    if (c < 0) continue;
    ++(c % 2 == 1 ? inside : outside);
    if (inside >= 2 || outside >= 2) break;
  }
  if (inside >= 2) return Place::Inside;
  if (outside >= 2) return Place::Outside;
  return Place::Unresolved;
}

}  // namespace

StartOverlapResult bodiesOverlapAtStart(const MeshPayload& a, const MeshPayload& b, double toleranceMm, double probeMm) {
  StartOverlapResult r;
  const std::vector<Tri> ta = trianglesOf(a), tb = trianglesOf(b);
  const auto found = [&](const V& w) {
    if (r.verdict == StartOverlap::Clear) r.witness = w;
    r.verdict = StartOverlap::Overlap;
  };
  for (const Tri& x : ta)
    for (const Tri& y : tb) {
      if (boxesApart(x, y, toleranceMm)) continue;
      V at;
      if (crossesProperly(x, y, toleranceMm, at)) {
        ++r.crossings;
        found(at);
      }
    }
  const auto probe = [&](const std::vector<Tri>& from, const std::vector<Tri>& into) {
    bool unresolved = false;
    const auto judge = [&](const V& p, int& counter) {
      const Place place = placeOf(p, into, toleranceMm);
      if (place == Place::Inside) {
        ++counter;
        found(p);
      } else if (place == Place::Unresolved) {
        unresolved = true;
      }
    };
    for (const Tri& t : from) {
      for (int k = 0; k < 3; ++k) judge(t.p[k], r.cornersInside);
      const V centre = mul(add(add(t.p[0], t.p[1]), t.p[2]), 1.0 / 3.0);
      {  // a probe point counts only if it is inside its own body too (a body thinner than the probe would put it outside, and in the other body: a false overlap)
        const V probePoint = sub(centre, mul(t.n, probeMm));
        if (placeOf(probePoint, from, toleranceMm) == Place::Inside) judge(probePoint, r.probesInside);
      }
    }
    return unresolved;
  };
  const bool u1 = probe(ta, tb), u2 = probe(tb, ta);
  if (r.verdict == StartOverlap::Clear && (u1 || u2)) r.verdict = StartOverlap::Unresolved;
  return r;
}

}  // namespace craft
