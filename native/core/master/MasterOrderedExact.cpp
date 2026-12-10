#include "master/MasterOrderedExact.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace craft::planner {

namespace {

/// Whether a triangle of an outward-oriented mesh leads along `shift` (its normal points along it by more than 1e-4 of its length): a face along the shift or facing back sweeps nothing that the solid and the
/// leading faces' prisms do not, because a line along the shift that leaves the solid leaves it through a leading face.
bool leadsAlong(const MeshPayload& mesh, std::size_t t, const V3& shift) {
  V3 p[3];
  for (std::size_t k = 0; k < 3; ++k) {
    const std::size_t v = mesh.indices[3 * t + k];
    p[k] = {mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]};
  }
  const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
  const double crLen = norm(cr), shiftLen = norm(shift);
  return crLen > 0 && dot(cr, shift) >= 1e-4 * crLen * shiftLen;
}
std::size_t leadingFaces(const MeshPayload& mesh, const V3& shift) {
  std::size_t n = 0;
  for (std::size_t t = 0; t < mesh.triangleCount(); ++t) n += leadsAlong(mesh, t, shift) ? 1 : 0;
  return n;
}

/// `solid` swept by `shift`: the solid and the prism of every leading face of `mesh` (the solid's own export) along `shift`.
SolidPtr sweptBy(IMeshGeometryEngine& engine, const SolidPtr& solid, const MeshPayload& mesh, const V3& shift, double toleranceMm, const MasterMoldEngineHooks& hooks) {
  std::vector<SolidPtr> parts{solid};
  std::vector<SolidPtr> chunk;
  const auto flush = [&] {
    if (chunk.empty()) return;
    parts.push_back(chunk.size() == 1 ? chunk[0] : engine.unionOf(chunk));
    chunk.clear();
  };
  for (std::size_t t = 0; t < mesh.triangleCount(); ++t) {
    V3 p[3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t v = mesh.indices[3 * t + k];
      p[k] = {mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]};
    }
    // A face within 1e-4 of along the shift sweeps a sliver (a facet of a cylinder, turned by the rounding of single precision): a prism of it is a sheet thinner than the kernel
    // can hold and 100 mm long, which is what leaves a layer of nothing on the cut. Both are left out; what they would have swept is within 1e-4 of the line they lie along.
    if (!leadsAlong(mesh, t, shift)) continue;
    chunk.push_back(engine.solidFromMesh(prismMesh(p[0], p[1], p[2], shift), toleranceMm, "Sweep prism"));
    if (chunk.size() >= 128) {
      throwIfCancelled(hooks);
      flush();
    }
  }
  flush();
  return engine.unionOf(parts);
}

}  // namespace

constexpr std::size_t kMaxOrderedFaces = 800;  // leading faces of half B along the second direction (a sweep of 983 took 53 s where 200 take 0.4 s)

static OrderedHalves makeOrderedHalvesOnce(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, const Bounds3& env, const V3& dB, double toleranceMm, double reachFactor, const MasterMoldEngineHooks& hooks) {
  OrderedHalves out;
  const SolidPtr envBox = engine.box(env);
  const double reach = reachFactor * std::max({env.max.x - env.min.x, env.max.y - env.min.y, env.max.z - env.min.z});
  const V3 along = {dB[0] * reach, dB[1] * reach, dB[2] * reach}, down = {0, 0, -reach};
  const auto volumeOf = [](const SolidPtr& s) { return s->isEmpty() ? 0.0 : s->volume(); };
  throwIfCancelled(hooks);
  const SolidPtr shadow = engine.intersect(sweptBy(engine, part, partMesh, down, toleranceMm, hooks), envBox);
  // B starts as what A cannot have. Half B is cast in a master that is poured from the side it leaves by, so the end of B that faces +dB must be a flat face, the envelope's: B must contain every line from
  // each of its points along +dB to the envelope (up-closed along dB); and A must leave along +z clear of B, so B must contain every line from each of its points down to the floor (down-closed along z)
  // through the mold. The two closures are repeated until nothing is added; where a line along +dB meets the product, B cannot leave that way and there are no such halves.
  SolidPtr b = engine.subtract(shadow, part);
  // A product that arrived rotated, in single precision, has its walls parallel to a direction only to 1e-8 or so, so the product's wall and the shadow's wall (exactly parallel) leave specks of mold, bodies of
  // 1e-6 mm^3 and less with four to twelve triangles, along it. Swept along the second direction a speck is a slab through the product, so bodies that are specks (the planner's own measure: under 1e-3 mm^3
  // plus 1e-5 of the mold) are dropped before anything is swept, and again after each step that adds mold.
  const double speckMm3 = 1e-3 + 1e-5 * std::max(0.0, volumeOf(envBox) - volumeOf(part));
  const auto withoutSpecks = [&](const SolidPtr& solid) {
    if (solid->isEmpty()) return solid;
    const std::vector<SolidPtr> bodies = engine.decompose(solid);
    std::vector<SolidPtr> real;
    for (const SolidPtr& body : bodies)
      if (!body->isEmpty() && std::fabs(body->volume()) >= speckMm3) real.push_back(body);
    if (real.size() == bodies.size()) return solid;
    if (real.empty()) return SolidPtr{engine.subtract(solid, solid)};
    return real.size() == 1 ? real[0] : engine.unionOf(real);
  };
  b = withoutSpecks(b);
  double volume = volumeOf(b);
  int rounds = 0;
  for (; rounds < 3; ++rounds) {
    throwIfCancelled(hooks);
    const MeshPayload bMesh = exportMesh(engine, b, "Half B so far");
    // A sweep is a union of one prism per face: the cost grows with the faces faster than they are counted (1,966 faces took 53 s where 400 take 0.4 s), and a half that complex is the mark of an oblique pair of
    // directions that does not fit the product. The pair is given up, not waited for; the three-piece search below it still runs.
    if (const std::size_t leading = leadingFaces(bMesh, along); leading > kMaxOrderedFaces) {
      out.why = "half B is too complex to sweep along the second direction (" + std::to_string(leading) + " leading faces against a limit of " + std::to_string(kMaxOrderedFaces) + ")";
      return out;
    }
    const SolidPtr path = engine.intersect(sweptBy(engine, b, bMesh, along, toleranceMm, hooks), envBox);
    const SolidPtr hit = engine.intersect(path, part);
    if (!hit->isEmpty() && hit->volume() > 1e-6) {
      out.why = "a part of the mold under the product meets the product along the second direction (" + std::to_string(hit->volume()) + " mm^3 in x " + std::to_string(hit->bounds().min.x) + " to " + std::to_string(hit->bounds().max.x) + ", y " + std::to_string(hit->bounds().min.y) + " to " + std::to_string(hit->bounds().max.y) + ", z " + std::to_string(hit->bounds().min.z) + " to " + std::to_string(hit->bounds().max.z) + "; half B so far had " + std::to_string(bMesh.triangleCount()) + " triangles, round " + std::to_string(rounds) + ")";
      return out;
    }
    const SolidPtr columns = engine.intersect(sweptBy(engine, path, exportMesh(engine, path, "Half B path"), down, toleranceMm, hooks), envBox);
    // what the two closures add to B (nothing, for a product whose B is already closed both ways: B is then left exactly as it was, with no union to leave a seam on its own faces)
    const SolidPtr added = withoutSpecks(engine.subtract(engine.subtract(engine.unionOf({path, columns}), b), part));
    const double addedVolume = volumeOf(added);
    if (addedVolume <= 1e-6 * std::max(1.0, volume)) break;
    b = engine.unionOf({b, added});
    volume += addedVolume;
  }
  if (rounds >= 3) {
    out.why = "the closure of half B along the second direction and down did not settle in 3 rounds";
    return out;
  }
  out.a = engine.subtract(engine.subtract(envBox, part), b);
  out.b = b;
  out.pockets = rounds;
  out.made = true;
  return out;
}

OrderedHalves makeOrderedHalves(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, const Bounds3& env, const V3& dB, double toleranceMm, const MasterMoldEngineHooks& hooks) {
  // Where an end of a swept prism falls on a face of the envelope or the Booleans meet coincident edges, the kernel can leave a half with an edge shared by four faces. The sweep reaches are only required to pass beyond
  // the envelope, so a half that does not come out one clean closed solid is made again with a different reach; the first clean pair is kept, and the last attempt's answer is given when none is.
  // A half is clean when, leaving out the specks the planner itself leaves out, it is one closed manifold body.
  const double speckMm3 = 1e-3 + 1e-5 * std::max(0.0, engine.box(env)->volume() - part->volume());
  const auto clean = [&](const SolidPtr& solid) {
    std::vector<SolidPtr> real;
    for (const SolidPtr& body : engine.decompose(solid))
      if (!body->isEmpty() && std::fabs(body->volume()) >= speckMm3) real.push_back(body);
    if (real.size() != 1) return false;
    const MasterBodyFacts f = analyzeSolidBody(exportMesh(engine, real.front(), "Half"));
    return f.componentCount == 1 && f.watertight && f.manifold;
  };
  // The retries change the reach of the sweeps (a different reach can leave a half clean where another leaves an edge shared by four faces). Moving the scene by a fraction of a millimetre instead made it
  // worse: a translation that is not exact destroys the equalities the snaps made (B0 of the shadow went from 0 to 56 to 122 bad edges).
  static const double factors[4] = {2.0, 2.71, 3.37, 4.19};
  OrderedHalves first;
  bool haveFirst = false;
  for (int k = 0; k < 4; ++k) {
    OrderedHalves tried = makeOrderedHalvesOnce(engine, part, partMesh, env, dB, toleranceMm, factors[k], hooks);
    if (!haveFirst) {
      if (!tried.made) return tried;  // infeasibility is a property of the product: it is believed from the first attempt only (a different reach can fail on noise alone)
      first = tried;
      haveFirst = true;
    } else if (!tried.made) {
      continue;
    }
    if (clean(tried.a) && clean(tried.b)) return tried;
  }
  return first;
}

}  // namespace craft::planner
