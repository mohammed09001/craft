#include "master/MasterPrintability.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "geometry/TriangleTree.h"
#include "master/MasterTolerances.h"

namespace craft {

namespace {

struct Face {
  double nx = 0, ny = 0, nz = 0, area = 0, cx = 0, cy = 0, cz = 0;
};

Face faceOf(const MeshPayload& m, std::size_t t) {
  const double* p[3];
  for (int k = 0; k < 3; ++k) p[k] = &m.positions[3 * m.indices[3 * t + static_cast<std::size_t>(k)]];
  const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2], vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
  const double cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx, len = std::sqrt(cx * cx + cy * cy + cz * cz);
  Face f;
  f.area = 0.5 * len;
  if (len > 0) {
    f.nx = cx / len;
    f.ny = cy / len;
    f.nz = cz / len;
  }
  f.cx = (p[0][0] + p[1][0] + p[2][0]) / 3;
  f.cy = (p[0][1] + p[1][1] + p[2][1]) / 3;
  f.cz = (p[0][2] + p[1][2] + p[2][2]) / 3;
  return f;
}

}  // namespace

std::string PrintabilityReport::summary() const {
  std::string s;
  for (const PrintCriterion& c : criteria) {
    char buf[200];
    if (c.limit != 0 || c.measured != 0) std::snprintf(buf, sizeof buf, "%s%s %s (%.4g against %.4g)", s.empty() ? "" : "; ", c.name.c_str(), c.met ? "met" : "NOT MET", c.measured, c.limit);
    else std::snprintf(buf, sizeof buf, "%s%s %s", s.empty() ? "" : "; ", c.name.c_str(), c.met ? "met" : "NOT MET");
    s += buf;
    if (!c.note.empty()) s += " [" + c.note + "]";
  }
  return s;
}

PrintabilityReport checkPrintability(const MasterTool& tool, const std::optional<Point3>& printerBuildVolume) {
  PrintabilityReport r;
  const MeshPayload& m = tool.mesh;
  const MasterBodyFacts facts = analyzeSolidBody(m);
  {
    PrintCriterion c;
    c.name = "one closed body";
    c.measured = facts.componentCount;
    c.limit = 1;
    c.met = facts.componentCount == 1 && facts.watertight && facts.manifold && facts.volumeMm3 > 0;
    if (!c.met) c.note = std::to_string(facts.componentCount) + " body(ies), " + (facts.watertight ? "watertight" : "open") + ", " + (facts.manifold ? "manifold" : "non-manifold");
    r.criteria.push_back(c);
  }
  if (m.triangleCount() == 0) return r;
  const Bounds3 b = facts.bounds;
  std::vector<Face> faces(m.triangleCount());
  for (std::size_t t = 0; t < faces.size(); ++t) faces[t] = faceOf(m, t);
  {
    double flat = 0;
    for (const Face& f : faces)
      if (f.nz < -0.999 && f.cz < 1e-6 + 1e-9) flat += f.area;
    PrintCriterion c;
    c.name = "stands on the bed";
    c.measured = b.min.z;
    c.limit = 0;
    c.met = std::fabs(b.min.z) <= 1e-6 && flat >= 1.0;
    c.note = c.met ? "" : "lowest point " + std::to_string(b.min.z) + " mm, flat underside " + std::to_string(flat) + " mm^2";
    r.criteria.push_back(c);
  }
  {
    PrintCriterion c;
    c.name = "fits the printer";
    const double w = b.max.x - b.min.x, d = b.max.y - b.min.y, h = b.max.z - b.min.z;
    if (printerBuildVolume) {
      const Point3& v = *printerBuildVolume;
      c.met = h <= v.z && ((w <= v.x && d <= v.y) || (d <= v.x && w <= v.y));
      c.measured = h;
      c.limit = v.z;
      c.note = std::to_string(w) + " x " + std::to_string(d) + " x " + std::to_string(h) + " mm in " + std::to_string(v.x) + " x " + std::to_string(v.y) + " x " + std::to_string(v.z);
    } else {
      c.note = "no build volume given";
    }
    r.criteria.push_back(c);
  }
  // walls: a ray inward from the faces on the outside of the box (vertical ones) and from the underside, to the first face it meets
  {
    std::vector<double> pos(m.positions.begin(), m.positions.end());
    const TriangleTree<double> tree(pos.data(), m.indices.data(), m.triangleCount());
    double thinnest = 1e300;
    const double edge = 1e-3 + 1e-6 * std::max({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z});
    for (const Face& f : faces) {
      const bool side = std::fabs(f.nz) < 0.05 && (std::fabs(f.cx - b.min.x) < edge || std::fabs(f.cx - b.max.x) < edge || std::fabs(f.cy - b.min.y) < edge || std::fabs(f.cy - b.max.y) < edge);
      const bool underside = f.nz < -0.999 && f.cz < 1e-6 + 1e-9;
      if (!side && !underside) continue;
      double nearest = 1e300;
      tree.rayCast({f.cx, f.cy, f.cz}, {-f.nx, -f.ny, -f.nz}, 1e-6, [&](std::uint32_t, double t) {
        nearest = std::min(nearest, t);
        return true;
      });
      thinnest = std::min(thinnest, nearest);
    }
    r.measuredWallMm = thinnest < 1e299 ? thinnest : 0.0;
    PrintCriterion declared;
    declared.name = "wall as declared";
    declared.measured = r.measuredWallMm;
    declared.limit = tool.minimumWallMm;
    declared.met = r.measuredWallMm >= 0.98 * tool.minimumWallMm - 1e-3;
    r.criteria.push_back(declared);
    PrintCriterion printable;
    printable.name = "wall at least the thin-feature limit";
    printable.measured = r.measuredWallMm;
    printable.limit = kThinFeatureLimitMm;
    printable.met = r.measuredWallMm >= kThinFeatureLimitMm;
    r.criteria.push_back(printable);
  }
  for (const Face& f : faces)
    if (f.nz < -0.7071 && f.cz > 0.01) r.overhangAreaMm2 += f.area;
  {
    PrintCriterion c;
    c.name = "overhang";
    c.measured = r.overhangAreaMm2;
    c.note = r.overhangAreaMm2 > 1.0 ? "assumes print support for " + std::to_string(r.overhangAreaMm2) + " mm^2 facing down steeper than 45 degrees" : "no support needed";
    r.criteria.push_back(c);  // reported, never a failure
  }
  return r;
}

}  // namespace craft
