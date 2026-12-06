#include "master/MasterPourOrientation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "master/MasterSplit.h"
#include "master/PlannerCommon.h"

namespace craft {

std::vector<PourOption> analyzePourOptions(const MeshPayload& half, const Point3& ownDirection, int columns, double thinMm, const MasterMoldEngineHooks& hooks) {
  std::vector<PourOption> out;
  if (half.indices.size() < 3 || half.vertexCount() == 0) return out;
  const std::vector<float> positions(half.positions.begin(), half.positions.end());
  std::vector<Point3> directions;
  const auto add = [&](const Point3& raw, bool own) {
    const double len = std::sqrt(raw.x * raw.x + raw.y * raw.y + raw.z * raw.z);
    if (!(len > 0)) return;
    const Point3 u{raw.x / len, raw.y / len, raw.z / len};
    for (const PourOption& o : out)
      if (o.direction.x * u.x + o.direction.y * u.y + o.direction.z * u.z > 0.99966) return;
    PourOption option;
    option.direction = u;
    option.isOwn = own;
    out.push_back(option);
  };
  add(ownDirection, true);
  add({-ownDirection.x, -ownDirection.y, -ownDirection.z}, false);
  for (const Point3& axis : {Point3{1, 0, 0}, Point3{-1, 0, 0}, Point3{0, 1, 0}, Point3{0, -1, 0}, Point3{0, 0, 1}, Point3{0, 0, -1}}) add(axis, false);
  for (PourOption& o : out) {
    throwIfCancelled(hooks);
    // the extent along the direction and the bounding rectangle across it
    double lo = 1e300, hi = -1e300;
    const Point3 e1 = std::fabs(o.direction.x) < 0.9 ? Point3{1, 0, 0} : Point3{0, 1, 0};
    Point3 u{e1.x - o.direction.x * (e1.x * o.direction.x + e1.y * o.direction.y + e1.z * o.direction.z), e1.y - o.direction.y * (e1.x * o.direction.x + e1.y * o.direction.y + e1.z * o.direction.z),
             e1.z - o.direction.z * (e1.x * o.direction.x + e1.y * o.direction.y + e1.z * o.direction.z)};
    const double un = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
    u = {u.x / un, u.y / un, u.z / un};
    const Point3 w{o.direction.y * u.z - o.direction.z * u.y, o.direction.z * u.x - o.direction.x * u.z, o.direction.x * u.y - o.direction.y * u.x};
    double ulo = 1e300, uhi = -1e300, wlo = 1e300, whi = -1e300;
    for (std::size_t i = 0; i < half.vertexCount(); ++i) {
      const double x = half.positions[3 * i], y = half.positions[3 * i + 1], z = half.positions[3 * i + 2];
      const double d = x * o.direction.x + y * o.direction.y + z * o.direction.z, a = x * u.x + y * u.y + z * u.z, b = x * w.x + y * w.y + z * w.z;
      lo = std::min(lo, d);
      hi = std::max(hi, d);
      ulo = std::min(ulo, a);
      uhi = std::max(uhi, a);
      wlo = std::min(wlo, b);
      whi = std::max(whi, b);
    }
    o.heightMm = hi - lo;
    o.footprintMm2 = (uhi - ulo) * (whi - wlo);
    const TrapClassification c = classifyTrappedMold(positions, half.indices, o.direction, columns, thinMm, hooks);
    o.undercutRegions = c.realRegions;
    o.thickestUndercutMm = c.thickestGapMm;
    o.releasable = c.freeWithinTolerance();
  }
  return out;
}

std::string describePourOptions(const std::string& halfName, const std::vector<PourOption>& options) {
  const auto text = [](const Point3& d) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "(%.2f, %.2f, %.2f)", d.x, d.y, d.z);
    return std::string(buf);
  };
  std::string s = halfName + " pour orientations: ";
  bool first = true;
  for (const PourOption& o : options) {
    if (!first) s += "; ";
    first = false;
    s += text(o.direction) + (o.isOwn ? " (its own release direction)" : "") + (o.releasable ? ": releasable, " + planner::fmt(o.heightMm) + " mm tall" : ": blocked by an undercut " + planner::fmt(o.thickestUndercutMm) + " mm thick");
  }
  return s + ".";
}

}  // namespace craft
