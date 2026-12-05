#include "master/MasterPartition.h"

#include <algorithm>
#include <cmath>

namespace craft {

namespace {

constexpr double kContactSwellMm = 0.05;

double length(const Point3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double dotp(const Point3& a, const Point3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
bool isUnit3(const Point3& v) { return std::fabs(length(v) - 1.0) < 1e-6; }

Point3 rotate3(const std::array<double, 16>& m, const Point3& d) {
  return {m[0] * d.x + m[4] * d.y + m[8] * d.z, m[1] * d.x + m[5] * d.y + m[9] * d.z, m[2] * d.x + m[6] * d.y + m[10] * d.z};
}

/// The film a kernel can leave on a shared interface: float32 spacing at the largest coordinate times the surface area, on top of 1e-2 mm^3 (the bound the independent check uses).
double filmBoundOf(const MeshPayload& m) {
  double maxAbs = 0, area = 0;
  for (const double c : m.positions) maxAbs = std::max(maxAbs, std::fabs(c));
  for (std::size_t t = 0; t < m.triangleCount(); ++t) {
    double p[3][3];
    for (std::size_t k = 0; k < 3; ++k)
      for (std::size_t a = 0; a < 3; ++a) p[k][a] = m.positions[3 * m.indices[3 * t + k] + a];
    const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2], vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
    const double cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
    area += 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
  }
  return 1e-2 + 4 * 1.2e-7 * maxAbs * area;
}

}  // namespace

MasterPartition partitionOf(const MasterMoldPlan& plan) {
  MasterPartition p;
  p.sourceGeometryVersion = plan.sourceGeometryVersion;
  p.seamKind = plan.seam.kind;
  p.pullAxis = plan.seam.pullAxis;
  p.planeOffsetMm = plan.seam.planeOffsetMm;
  for (const VirtualWorkingHalf& h : plan.halves) {
    p.domains.push_back({h.id, h.facts.volumeMm3, h.facts.bounds});
    p.releases.push_back({h.id, h.releaseDirection, static_cast<int>(p.releases.size())});
  }
  if (p.releases.size() >= 2) p.orderIndependent = dotp(p.releases[0].direction, p.releases[1].direction) < -1.0 + 1e-6;
  for (std::size_t i = 0; i < plan.masters.size() && i < plan.halves.size(); ++i)
    p.frames.push_back({plan.masters[i].id, plan.masters[i].printFromModel, plan.masters[i].pourDirection, rotate3(plan.masters[i].printFromModel, plan.halves[i].releaseDirection)});
  return p;
}

std::vector<std::string> checkPartition(const MasterMoldPlan& plan) {
  std::vector<std::string> v;
  const MasterPartition p = partitionOf(plan);
  const bool threePiece = plan.seam.kind == "three-piece";
  if (!threePiece && p.domains.size() != 2) v.push_back("a two-part plan has exactly two domains, not " + std::to_string(p.domains.size()) + ".");
  if (threePiece && (p.domains.size() < 3 || p.domains.size() > static_cast<std::size_t>(kMaxMasterTools))) v.push_back("a three-piece plan has the two halves and one to three cores, not " + std::to_string(p.domains.size()) + " pieces.");
  if (p.domains.size() != plan.masters.size() || p.releases.size() != p.domains.size() || p.frames.size() != p.domains.size()) {
    v.push_back("the domains, release paths, pour frames and masters do not correspond one to one.");
    return v;
  }
  for (std::size_t i = 0; i < p.domains.size(); ++i) {
    const std::string name = masterToolName(static_cast<MasterToolId>(i));
    if (static_cast<std::size_t>(p.domains[i].id) != i || static_cast<std::size_t>(p.frames[i].id) != i || static_cast<std::size_t>(p.releases[i].half) != i) v.push_back(name + ": domain, release and frame are not in id order.");
    if (!(p.domains[i].volumeMm3 > 0)) v.push_back(name + ": the domain has no volume.");
    if (!isUnit3(p.releases[i].direction)) v.push_back(name + ": the release direction is not a unit vector.");
    if (p.releases[i].rank != static_cast<int>(i)) v.push_back(name + ": the release rank is not its place in the order.");
    // the pour frame: a rigid transform (orthonormal columns, right-handed), and the cast half lifts out of its master along the pour direction
    const std::array<double, 16>& m = p.frames[i].printFromModel;
    const Point3 c0{m[0], m[1], m[2]}, c1{m[4], m[5], m[6]}, c2{m[8], m[9], m[10]};
    const double det = c0.x * (c1.y * c2.z - c1.z * c2.y) - c0.y * (c1.x * c2.z - c1.z * c2.x) + c0.z * (c1.x * c2.y - c1.y * c2.x);
    if (std::fabs(length(c0) - 1) > 1e-6 || std::fabs(length(c1) - 1) > 1e-6 || std::fabs(length(c2) - 1) > 1e-6 || std::fabs(dotp(c0, c1)) > 1e-6 || std::fabs(dotp(c0, c2)) > 1e-6 || std::fabs(dotp(c1, c2)) > 1e-6 || det < 0.999999)
      v.push_back(name + ": the pour frame is not a rigid transform.");
    if (!isUnit3(p.frames[i].pourDirection)) v.push_back(name + ": the pour direction is not a unit vector.");
    else if (std::fabs(dotp(p.frames[i].releaseInPrintFrame, p.frames[i].pourDirection) - 1.0) > 1e-6)
      v.push_back(name + ": the cast half does not lift out of its master along the pour direction.");
  }
  if (!threePiece && p.domains.size() == 2) {
    const bool planarOrField = plan.seam.kind == "planar" || plan.seam.kind == "height-field";
    if (planarOrField) {
      if (!isUnit3(p.pullAxis)) v.push_back("the seam's pull axis is not a unit vector.");
      if (dotp(p.releases[0].direction, p.pullAxis) < 1.0 - 1e-6) v.push_back("half A does not leave along +pullAxis.");
      if (dotp(p.releases[1].direction, p.pullAxis) > -1.0 + 1e-6) v.push_back("half B does not leave along -pullAxis.");
      if (!p.orderIndependent) v.push_back("opposing translation was declared but the two release directions are not opposite.");
    }
  }
  return v;
}

std::vector<std::string> checkPartitionGeometry(IMeshGeometryEngine& engine, const MasterMoldPlan& plan, const MeshPayload& product) {
  std::vector<std::string> v;
  if (plan.halves.size() < 2) return {"the plan has no halves."};
  std::vector<SolidPtr> solids;
  std::vector<std::string> names;
  for (const VirtualWorkingHalf& h : plan.halves) {
    solids.push_back(engine.solidFromMesh(h.mesh, 5e-7, "partition half"));
    names.push_back(masterToolName(h.id));
  }
  const SolidPtr part = engine.solidFromMesh(product, 5e-7, "partition product");
  const double film = std::max(filmBoundOf(product), filmBoundOf(plan.halves[0].mesh));
  const auto overlap = [&](const SolidPtr& a, const SolidPtr& b) {
    const SolidPtr both = engine.intersect(a, b);
    return both->isEmpty() ? 0.0 : both->volume();
  };
  for (std::size_t i = 0; i < solids.size(); ++i) {
    if (const double o = overlap(solids[i], part); o > film) v.push_back(names[i] + " overlaps the product by " + std::to_string(o) + " mm^3 (film bound " + std::to_string(film) + ").");
    for (std::size_t j = i + 1; j < solids.size(); ++j)
      if (const double o = overlap(solids[i], solids[j]); o > film) v.push_back(names[i] + " and " + names[j] + " overlap by " + std::to_string(o) + " mm^3 (film bound " + std::to_string(film) + ").");
  }
  // No gap: the halves and the product form one connected whole. Two solids are in contact when one, swollen by a twentieth of a millimetre, overlaps the other by more than the film (a kernel
  // keeps two solids that touch within its own rounding as two bodies, so a count of bodies cannot say this). The contact graph over the domains and the product must be connected.
  std::vector<SolidPtr> all = solids;
  all.push_back(part);
  std::vector<SolidPtr> swollen;
  for (const SolidPtr& s : all) swollen.push_back(engine.minkowskiSphere(s, kContactSwellMm, 8));
  std::vector<int> group(all.size());
  for (std::size_t i = 0; i < group.size(); ++i) group[i] = static_cast<int>(i);
  const std::vector<std::string> labels = [&] {
    std::vector<std::string> l = names;
    l.push_back("the product");
    return l;
  }();
  for (std::size_t i = 0; i < all.size(); ++i)
    for (std::size_t j = i + 1; j < all.size(); ++j)
      if (overlap(swollen[i], all[j]) > film) {
        const int from = group[j], to = group[i];
        for (int& g : group)
          if (g == from) g = to;
      }
  std::vector<std::string> apart;
  for (std::size_t i = 1; i < all.size(); ++i)
    if (group[i] != group[0]) apart.push_back(labels[i]);
  if (!apart.empty()) {
    std::string list;
    for (const std::string& n : apart) list += (list.empty() ? "" : ", ") + n;
    v.push_back("not one connected whole: " + list + " is not in contact with " + labels[0] + " through the others (a gap wider than " + std::to_string(kContactSwellMm) + " mm).");
  }
  // and what is there adds up: the parts are disjoint, so the union holds the sum of their volumes
  const SolidPtr whole = engine.unionOf(all);
  double sum = 0;
  for (const SolidPtr& s : all) sum += s->volume();
  if (std::fabs(whole->volume() - sum) > film * static_cast<double>(all.size())) v.push_back("the union is " + std::to_string(whole->volume()) + " mm^3 and the parts add to " + std::to_string(sum) + " mm^3.");
  return v;
}

}  // namespace craft
