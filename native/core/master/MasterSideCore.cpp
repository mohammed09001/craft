#include "master/MasterSideCore.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

#include "master/MasterContract.h"
#include "master/MasterGuard.h"
#include "master/MasterPlanning.h"
#include "master/PlannerCommon.h"

namespace craft {

using namespace planner;

namespace {

/// The most mold or product that may overlap after a piece has moved along its release.
constexpr double kMovedOverlapMm3 = 1e-2;

std::string num(double v) {
  char buf[48];
  std::snprintf(buf, sizeof buf, "%.3g", v);
  return buf;
}

std::string dirText(const Point3& d) {
  char buf[80];
  std::snprintf(buf, sizeof buf, "(%.3f, %.3f, %.3f)", d.x, d.y, d.z);
  return buf;
}

double volumeOf(const SolidPtr& s) { return s->isEmpty() ? 0.0 : s->volume(); }

/// What a moving piece overlaps: each obstacle on its own, added. The union of obstacles that only touch (the pieces and the product share faces) is where the
/// kernel went wrong: 0.64 mm^3 for obstacles that overlapped the piece by 0.0002 mm^3 one by one.
double overlapWithEach(IMeshGeometryEngine& engine, const SolidPtr& moving, const std::vector<SolidPtr>& obstacles) {
  double total = 0;
  for (const SolidPtr& o : obstacles) total += std::max(0.0, volumeOf(engine.intersect(moving, o)));
  return total;
}

/// A direction near a pull axis, made exact: the faces that run nearly along it are walls of the pocket or boss that the piece slides along, so their normals
/// are all square to the true axis. Fits the direction to those normals (the weakest direction of their area-weighted covariance), a few times over.
/// A plug in a straight hole leaves freely only along its exact axis; a tilt of 0.1 degrees already collides.
Point3 alignedToParallelWalls(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, Point3 d) {
  // The census direction can be 12 degrees off, so the window starts wide and narrows as the direction firms up.
  const double degrees[] = {25, 18, 12, 8, 5, 3, 2, 2};
  for (const double degreesNow : degrees) {
    const double window = std::sin(degreesNow * kPi / 180.0);
    std::array<double, 9> cov{};
    double weight = 0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
      V3 q[3];
      for (std::size_t k = 0; k < 3; ++k) q[k] = {positions[3 * indices[t + k]], positions[3 * indices[t + k] + 1], positions[3 * indices[t + k] + 2]};
      const V3 n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
      const double len = norm(n);
      if (!(len > 1e-12) || std::fabs(n[0] * d.x + n[1] * d.y + n[2] * d.z) > window * len) continue;
      const double area = 0.5 * len;
      for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 3; ++c) cov[3 * r + c] += area * (n[r] / len) * (n[c] / len);
      weight += area;
    }
    if (!(weight > 0)) return d;
    const std::vector<Point3> axes = principalAxesOfCovariance(cov);
    double bestVariance = kInf;
    Point3 best = d;
    for (const Point3& axis : axes) {
      if (std::fabs(axis.x * d.x + axis.y * d.y + axis.z * d.z) < 0.9) continue;  // not the direction being refined
      double variance = 0;
      const double a[3] = {axis.x, axis.y, axis.z};
      for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 3; ++c) variance += a[r] * cov[3 * r + c] * a[c];
      if (variance < bestVariance) {
        bestVariance = variance;
        best = axis;
      }
    }
    const double sign = best.x * d.x + best.y * d.y + best.z * d.z < 0 ? -1.0 : 1.0;
    d = {sign * best.x, sign * best.y, sign * best.z};
  }
  const double len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  return {d.x / len, d.y / len, d.z / len};
}

/// Every face of a core that looks along `side` lies on one plane, its own highest (it can be poured open at the top as one piece). Returns the face that does not, or an empty string.
std::string pouredOpenAlong(IMeshGeometryEngine& engine, const SolidPtr& core, const V3& side) {
  const MeshPayload m = exportMesh(engine, core, "Side core");
  double top = -kInf;
  for (std::size_t i = 0; i < m.vertexCount(); ++i) top = std::max(top, side[0] * m.positions[3 * i] + side[1] * m.positions[3 * i + 1] + side[2] * m.positions[3 * i + 2]);
  for (std::size_t t = 0; t < m.triangleCount(); ++t) {
    V3 q[3];
    double along = 0;
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t vi = m.indices[3 * t + k];
      q[k] = {m.positions[3 * vi], m.positions[3 * vi + 1], m.positions[3 * vi + 2]};
      along = std::max(along, side[0] * q[k][0] + side[1] * q[k][1] + side[2] * q[k][2]);
    }
    const V3 n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
    const double len = norm(n);
    if (len > 1e-12 && dot(n, side) > 1e-3 * len && along < top - 1e-3) return "a face looking along " + dirText({side[0], side[1], side[2]}) + " below its top";
  }
  return {};
}

}  // namespace

ShadowSplit splitByShadows(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, const SolidPtr& env, const Point3& uDir, double toleranceMm,
                           double resolutionMm, const MasterMoldEngineHooks& hooks) {
  ShadowSplit out;
  const Bounds3 eb = env->bounds();
  out.reach = 2 * std::sqrt((eb.max.x - eb.min.x) * (eb.max.x - eb.min.x) + (eb.max.y - eb.min.y) * (eb.max.y - eb.min.y) + (eb.max.z - eb.min.z) * (eb.max.z - eb.min.z));
  // The product swept along d: every point with product ahead of it along d, and the product itself. Faces parallel to d add nothing and are skipped (a prism of
  // one is flat).
  const auto swept = [&](const V3& d) {
    std::vector<SolidPtr> prisms{part};
    for (std::size_t t = 0; t < partMesh.triangleCount(); ++t) {
      if ((t & 0x1FF) == 0) throwIfCancelled(hooks);
      V3 q[3];
      for (std::size_t k = 0; k < 3; ++k) {
        const std::size_t vi = partMesh.indices[3 * t + k];
        q[k] = {partMesh.positions[3 * vi], partMesh.positions[3 * vi + 1], partMesh.positions[3 * vi + 2]};
      }
      const V3 n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
      const double len = norm(n);
      // A face that runs along d to within the input's own resolution across its own size is parallel: its prism would be a sliver the kernel cannot hold,
      // and the sweep that follows treats the face as sliding contact in any case.
      const double longest = std::max({norm(sub(q[1], q[0])), norm(sub(q[2], q[1])), norm(sub(q[0], q[2]))});
      if (!(len > 1e-12) || std::fabs(dot(n, d)) / len * longest <= 2 * resolutionMm) continue;
      prisms.push_back(engine.solidFromMesh(prismMesh(q[0], q[1], q[2], {d[0] * out.reach, d[1] * out.reach, d[2] * out.reach}), toleranceMm, "Shadow prism"));
    }
    return engine.unionOf(prisms);
  };
  const V3 up{uDir.x, uDir.y, uDir.z}, down{-uDir.x, -uDir.y, -uDir.z};
  out.mold = engine.subtract(env, part);
  const SolidPtr facing = swept(down);  // product on the +u side of these points, and the product itself
  const SolidPtr behind = swept(up);    // product on the -u side of these points, and the product itself
  // Each shadow contains the product, so the product is never subtracted separately: a second cut along the same faces is how a Boolean leaves fins of no
  // thickness. A sees out along +u (outside the shadow facing it), B is inside that shadow but outside the one behind it, the core is inside both.
  const SolidPtr inFacing = engine.intersect(env, facing);
  out.a = engine.subtract(env, facing);
  out.b = engine.subtract(inFacing, behind);
  out.core = engine.subtract(engine.intersect(inFacing, behind), part);
  return out;
}

CoreDirections assignCoreDirections(IMeshGeometryEngine& engine, const SolidPtr& b, const std::vector<SolidPtr>& cores, const SolidPtr& part, const std::vector<Point3>& candidates, double reach,
                                    const MasterMoldEngineHooks& hooks) {
  CoreDirections out;
  const std::size_t n = cores.size(), m = candidates.size();
  if (n == 0 || m == 0) {
    out.note = "no core or no direction to choose among.";
    return out;
  }
  const double steps[] = {0.05, 1.0, 5.0, 20.0, 0.5 * reach};
  // free[c][d]: core c leaves along candidate d past B and the product; blocks[c][d][o]: it would overlap core o on the way.
  std::vector<std::vector<char>> free(n, std::vector<char>(m, 0));
  std::vector<std::vector<std::vector<char>>> blocks(n, std::vector<std::vector<char>>(m, std::vector<char>(n, 0)));
  std::vector<std::string> why(n);
  for (std::size_t c = 0; c < n; ++c) {
    for (std::size_t d = 0; d < m; ++d) {
      const Point3& dir = candidates[d];
      std::string reason;
      bool clear = true;
      for (const double t : steps) {
        throwIfCancelled(hooks);
        const SolidPtr moved = engine.translate(cores[c], dir.x * t, dir.y * t, dir.z * t);
        if (const double ov = overlapWithEach(engine, moved, {b, part}); ov >= kMovedOverlapMm3) {
          clear = false;
          reason = "does not leave along " + dirText(dir) + ": " + num(ov) + " mm^3 overlap after " + num(t) + " mm";
          break;
        }
        for (std::size_t o = 0; o < n; ++o)
          if (o != c && volumeOf(engine.intersect(moved, cores[o])) >= kMovedOverlapMm3) blocks[c][d][o] = 1;
      }
      if (clear)
        if (const std::string open = pouredOpenAlong(engine, cores[c], {dir.x, dir.y, dir.z}); !open.empty()) {
          clear = false;
          reason = "has " + open + ", so it could not be poured open at the top as one piece";
        }
      free[c][d] = clear;
      if (!clear && (why[c].empty() || m == 1)) why[c] = reason;
    }
  }
  for (std::size_t c = 0; c < n; ++c) {
    bool any = false;
    for (std::size_t d = 0; d < m; ++d) any = any || free[c][d];
    if (!any) {
      out.note = "side core " + std::to_string(c + 1) + (m == 1 ? " " + why[c] : " leaves along none of the " + std::to_string(m) + " directions (the first: " + why[c] + ")") + ".";
      return out;
    }
  }
  // One direction for each core and an order in which they come out: a core must be free of every core still in place, and of any other that leaves along the same direction.
  std::vector<std::size_t> choice(n, 0), best;
  std::vector<std::size_t> bestOrder;
  long bestScore = -1;
  const auto consider = [&]() {
    std::vector<std::size_t> distinct = choice;
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    long score = 0;
    for (std::size_t c = 0; c < n; ++c) score += static_cast<long>(choice[c]);
    score += 1000 * static_cast<long>(distinct.size());
    if (bestScore >= 0 && score >= bestScore) return;
    std::vector<std::size_t> perm(n);
    for (std::size_t i = 0; i < n; ++i) perm[i] = i;
    do {
      bool ok = true;
      for (std::size_t p = 0; p < n && ok; ++p) {
        const std::size_t c = perm[p];
        for (std::size_t q = 0; q < n && ok; ++q) {
          const std::size_t o = perm[q];
          if (o == c) continue;
          if ((q > p || choice[o] == choice[c]) && blocks[c][choice[c]][o]) ok = false;
        }
      }
      if (ok) {
        bestScore = score;
        best = choice;
        bestOrder = perm;
        return;
      }
    } while (std::next_permutation(perm.begin(), perm.end()));
  };
  std::function<void(std::size_t)> enumerate = [&](std::size_t c) {
    if (c == n) {
      consider();
      return;
    }
    for (std::size_t d = 0; d < m; ++d)
      if (free[c][d]) {
        choice[c] = d;
        enumerate(c + 1);
      }
  };
  enumerate(0);
  if (bestScore < 0) {
    out.note = "each of the " + std::to_string(n) + " cores leaves along some direction, but not all of them in any order and choice of directions: each is in another's way.";
    return out;
  }
  for (std::size_t k = 0; k < n; ++k) {
    out.order.push_back(bestOrder[k]);
    out.direction.push_back(candidates[best[bestOrder[k]]]);
  }
  out.valid = true;
  return out;
}

SideCoreSplit analyzeSideCore(IMeshGeometryEngine& engine, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, double margin, double toleranceMm,
                              const Point3& censusU, const Point3& censusV, const MasterMoldEngineHooks& hooks, double minResolutionMm) {
  return analyzeSideCores(engine, positions, indices, margin, toleranceMm, censusU, {censusV}, hooks, minResolutionMm);
}

SideCoreSplit analyzeSideCores(IMeshGeometryEngine& engine, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, double margin, double toleranceMm,
                               const Point3& censusU, const std::vector<Point3>& censusVs, const MasterMoldEngineHooks& hooks, double minResolutionMm) {
  SideCoreSplit out;
  out.tried = true;
  const Point3 uModel = alignedToParallelWalls(positions, indices, censusU);
  std::vector<Point3> vModels;
  for (const Point3& cv : censusVs) vModels.push_back(alignedToParallelWalls(positions, indices, cv));
  const Point3 vModel = vModels.front();
  out.a = uModel;
  out.core = vModel;
  out.b = {-uModel.x, -uModel.y, -uModel.z};
  try {
    // When the two directions are square to each other (a block with holes in two faces) the product is put in the frame of the two, z along u and x along v, and its square
    // faces on exact planes: the shadows and the pieces then have faces that coincide exactly where they should, whatever the product's turn in the model.
    Frame square;
    const bool squareFrame = squareFrameFor({uModel.x, uModel.y, uModel.z}, {vModel.x, vModel.y, vModel.z}, square);
    const Point3 u = squareFrame ? Point3{0, 0, 1} : uModel;
    // the candidate directions in the analysis frame (the first is exactly +x when the frame is square; the others are put on an exact axis of the frame when they are within 1e-6 of one)
    std::vector<Point3> candidates;
    for (std::size_t k = 0; k < vModels.size(); ++k) {
      if (!squareFrame) {
        candidates.push_back(vModels[k]);
        continue;
      }
      V3 f = unit(square.apply({vModels[k].x, vModels[k].y, vModels[k].z}));
      if (k == 0) f = {1, 0, 0};
      for (std::size_t q = 0; q < 3; ++q)
        if (std::fabs(std::fabs(f[q]) - 1) < 1e-6) f = {q == 0 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0, q == 1 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0, q == 2 ? (f[q] > 0 ? 1.0 : -1.0) : 0.0};
      candidates.push_back({f[0], f[1], f[2]});
    }
    MeshPayload source;
    if (squareFrame) {
      source = rotatedMesh(positions, indices, square);
      double moved = 0;
      snapSquareFacesToPlanes(source, 5e-5, 1e-6, moved);
    } else {
      source.positions.assign(positions.begin(), positions.end());
      source.indices = indices;
    }
    const SolidPtr part = engine.solidFromMesh(source, toleranceMm, "Product");
    const Bounds3 pb = part->bounds();
    const SolidPtr env = engine.box(boundsFromCorners(pb.min.x - margin, pb.min.y - margin, pb.min.z - margin, pb.max.x + margin, pb.max.y + margin, pb.max.z + margin));
    const MeshPayload partMesh = exportMesh(engine, part, "Product");
    const ShadowSplit split = splitByShadows(engine, part, partMesh, env, u, toleranceMm, std::max(inputResolution(buildTriSet(positions, indices)), minResolutionMm), hooks);
    const V3 up{u.x, u.y, u.z}, down{-u.x, -u.y, -u.z};
    const double reach = split.reach;
    const SolidPtr &mold = split.mold, &a = split.a, &b = split.b, &core = split.core;
    out.moldMm3 = volumeOf(mold);
    out.aMm3 = volumeOf(a);
    out.bMm3 = volumeOf(b);
    out.coreMm3 = volumeOf(core);
    if (std::fabs(out.aMm3 + out.bMm3 + out.coreMm3 - out.moldMm3) > 1e-4 * out.moldMm3) {
      out.note = "the three pieces do not add up to the mold (" + num(out.aMm3 + out.bMm3 + out.coreMm3) + " of " + num(out.moldMm3) + " mm^3).";
      return out;
    }
    if (out.coreMm3 <= 1e-4 * out.moldMm3) {
      out.note = "nothing is hidden from both +u and -u, so no side core is needed for these directions.";
      return out;
    }
    std::vector<SolidPtr> cores;
    for (const SolidPtr& piece : engine.decompose(core))
      if (volumeOf(piece) >= 1e-3 + 1e-5 * out.moldMm3) cores.push_back(piece);
    out.cores = static_cast<int>(cores.size());
    if (cores.size() > static_cast<std::size_t>(kMaxMasterTools - kMasterToolCount)) {
      out.note = "the mold hidden from both +u and -u is in " + std::to_string(cores.size()) + " separate cores; a plan holds at most " + std::to_string(kMaxMasterTools - kMasterToolCount) + ".";
      return out;
    }
    if (cores.empty()) {
      out.note = "the part hidden from both directions is smaller than the kernel's resolution.";
      return out;
    }
    // Release in order: A along +u from everything, then each core along +v from B and the product, then B along -u from the product. Finite steps up to the
    // mold's own size.
    const double steps[] = {0.05, 1.0, 5.0, 20.0, 0.5 * reach};
    for (const double t : steps) {
      throwIfCancelled(hooks);
      const SolidPtr aMoved = engine.translate(a, up[0] * t, up[1] * t, up[2] * t);
      if (const double ov = overlapWithEach(engine, aMoved, {b, core, part}); ov >= kMovedOverlapMm3) {
        out.note = "half A does not leave along " + dirText(uModel) + ": " + num(ov) + " mm^3 overlap after " + num(t) + " mm (with B " + num(volumeOf(engine.intersect(aMoved, b))) + ", the core " +
                   num(volumeOf(engine.intersect(aMoved, core))) + ", the product " + num(volumeOf(engine.intersect(aMoved, part))) + ").";
        return out;
      }
      const SolidPtr bMoved = engine.translate(b, down[0] * t, down[1] * t, down[2] * t);
      if (const double ov = volumeOf(engine.intersect(bMoved, part)); ov >= kMovedOverlapMm3) {
        out.note = "half B does not leave along " + dirText(out.b) + ": " + num(ov) + " mm^3 overlap after " + num(t) + " mm.";
        return out;
      }
    }
    // Each core leaves along one of the candidate directions, in an order in which none is in another's way, and can be poured open at the top (assignCoreDirections).
    const CoreDirections assigned = assignCoreDirections(engine, b, cores, part, candidates, reach, hooks);
    if (!assigned.valid) {
      out.note = assigned.note;
      return out;
    }
    for (const Point3& d : assigned.direction) out.coreDirections.push_back(squareFrame ? toPoint(square.inverse({d.x, d.y, d.z})) : d);
    out.core = out.coreDirections.front();
    out.valid = true;
    std::string coreWays;
    for (const Point3& d : out.coreDirections) coreWays += (coreWays.empty() ? "" : ", ") + dirText(d);
    out.note = "A along " + dirText(uModel) + " (" + num(out.aMm3) + " mm^3), then " + std::to_string(out.cores) + " side core(s) along " + coreWays + " (" + num(out.coreMm3) + " mm^3), then B along " +
               dirText(out.b) + " (" + num(out.bMm3) + " mm^3); the pieces fill the mold, left each other free in finite steps up to " + num(0.5 * reach) +
               " mm, and each core is flat-topped along its pull.";
    return out;
  } catch (const CodedError& error) {
    if (isJobStop(error)) throw;
    out.note = std::string("the geometry kernel could not evaluate the split: ") + error.what();
    return out;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& error) {
    out.note = std::string("the geometry kernel could not evaluate the split: ") + error.what();
    return out;
  }
}

}  // namespace craft
