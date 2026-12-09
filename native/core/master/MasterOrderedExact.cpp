#include "master/MasterOrderedExact.h"

#include <algorithm>
#include <cmath>

namespace craft::planner {

namespace {

/// `solid` swept by `shift`: the solid and the prism of every face of `mesh` (the solid's own export) along `shift`, the faces along the shift sweeping nothing.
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
    // A face along the shift sweeps no volume, and one within 1e-4 of along it sweeps a sliver (a facet of a cylinder, turned by the rounding of single precision): a prism of it is a sheet thinner than the kernel
    // can hold and 100 mm long, which is what leaves a layer of nothing on the cut. Both are left out; what they would have swept is within 1e-4 of the line they lie along.
    const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
    const double crLen = norm(cr), shiftLen = norm(shift);
    if (!(crLen > 0) || std::fabs(dot(cr, shift)) < 1e-4 * crLen * shiftLen) continue;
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

constexpr std::size_t kMaxOrderedFaces = 1200;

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
  double volume = volumeOf(b);
  int rounds = 0;
  for (; rounds < 3; ++rounds) {
    throwIfCancelled(hooks);
    const MeshPayload bMesh = exportMesh(engine, b, "Half B so far");
    // A sweep is a union of one prism per face: the cost grows with the faces faster than they are counted (1,966 faces took 53 s where 400 take 0.4 s), and a half that complex is the mark of an oblique pair of
    // directions that does not fit the product. The pair is given up, not waited for; the three-piece search below it still runs.
    if (bMesh.triangleCount() > kMaxOrderedFaces) {
      out.why = "half B is too complex to sweep along the second direction (" + std::to_string(bMesh.triangleCount()) + " faces against a limit of " + std::to_string(kMaxOrderedFaces) + ")";
      return out;
    }
    const SolidPtr path = engine.intersect(sweptBy(engine, b, bMesh, along, toleranceMm, hooks), envBox);
    const SolidPtr hit = engine.intersect(path, part);
    if (!hit->isEmpty() && hit->volume() > 1e-6) {
      out.why = "a part of the mold under the product meets the product along the second direction (" + std::to_string(hit->volume()) + " mm^3; half B so far had " + std::to_string(bMesh.triangleCount()) + " triangles, round " + std::to_string(rounds) + ")";
      return out;
    }
    const SolidPtr columns = engine.intersect(sweptBy(engine, path, exportMesh(engine, path, "Half B path"), down, toleranceMm, hooks), envBox);
    // what the two closures add to B (nothing, for a product whose B is already closed both ways: B is then left exactly as it was, with no union to leave a seam on its own faces)
    const SolidPtr added = engine.subtract(engine.subtract(engine.unionOf({path, columns}), b), part);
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
  OrderedHalves first;
  bool haveFirst = false;
  for (const double factor : {2.0, 2.71, 3.37, 4.19}) {
    OrderedHalves tried = makeOrderedHalvesOnce(engine, part, partMesh, env, dB, toleranceMm, factor, hooks);
    if (!haveFirst) {
      if (!tried.made) return tried;  // infeasibility is a property of the product: it is believed from the first attempt only (a different reach can fail on noise alone)
      first = tried;
      haveFirst = true;
    } else if (!tried.made) {
      continue;
    }
    const MeshPayload am = exportMesh(engine, tried.a, "Half A"), bm = exportMesh(engine, tried.b, "Half B");
    const MasterBodyFacts fa = analyzeSolidBody(am), fb = analyzeSolidBody(bm);
    if (fa.componentCount == 1 && fa.watertight && fa.manifold && fb.componentCount == 1 && fb.watertight && fb.manifold) return tried;
  }
  return first;
}

}  // namespace craft::planner
