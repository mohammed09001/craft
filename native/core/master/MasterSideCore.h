#pragma once

// A three-piece split for a product that two cast halves cannot release: half A leaves along u, a side core leaves along v, half B leaves along -u.
//
// The two-direction census says only that no mold is trapped between two directions u and v. It is not enough for two halves that are each poured in their own
// master, because B, made pourable open at the top, becomes a channel through the mold around the product and blocks the part of A behind it. A pocket that is
// closed along u and along -u but open along v needs a piece of its own.
//
//   A    = the mold whose ray along +u meets no product                      (leaves along +u, first)
//   hidden = the mold inside the product's shadow along -u (a ray along +u meets product)
//   B    = hidden whose ray along -u meets no product                        (leaves along -u, last)
//   core = hidden that is neither: seen along neither u nor -u               (leaves along +v, between)
//
// This module only decides and reports (planning stage one): nothing is built from it. Every figure is measured by Boolean volumes and finite translations,
// not proved.

#include <string>
#include <vector>

#include "contracts/Geometry.h"
#include "master/MasterEngine.h"

namespace craft {

struct SideCoreSplit {
  std::vector<Point3> coreDirections;  // each core's release direction (model frame), in the order the cores come out; the first is `core`
  bool tried = false;
  bool valid = false;           // the pieces fill the mold, release in order without overlap, and every core is flat-topped along v
  int cores = 0;                // separate cores
  Point3 a, core, b;            // release directions: A, the core(s), B
  double moldMm3 = 0, aMm3 = 0, bMm3 = 0, coreMm3 = 0;
  std::string note;             // why it is not valid, or what was measured
};

/// The three kinds of mold around a product, by what they see along +u: `a` sees out along +u, `b` along -u, `core` along neither. `mold` is their sum.
/// Built from shadows (the product swept along +u and -u), with the envelope `env` around the product; `partMesh` is the product's own mesh in the same frame.
struct ShadowSplit {
  SolidPtr mold, a, b, core;
  double reach = 0;  // how far the product was swept
};
ShadowSplit splitByShadows(IMeshGeometryEngine& engine, const SolidPtr& part, const MeshPayload& partMesh, const SolidPtr& env, const Point3& u, double toleranceMm,
                           double resolutionMm, const MasterMoldEngineHooks& hooks);

/// Which way each core leaves, and in what order. `cores` are the bodies of the mold seen along neither +u nor -u; `candidates` the directions a core may leave along (the same frame as the
/// solids); `b` and `part` stay where they are while a core leaves, as do the cores that come out after it (and, for a core that shares its direction with another, that other). A core is
/// free along a direction when, translated along it in finite steps up to `0.5 * reach`, it overlaps neither `b` nor the product, and is flat-topped along it (it can be poured open at the top as
/// one piece). The directions are chosen to use as few distinct ones as possible, then the earliest candidates; `direction[k]` is the direction of the core that comes out k-th, `order[k]` its
/// index in `cores`.
struct CoreDirections {
  bool valid = false;
  std::vector<std::size_t> order;
  std::vector<Point3> direction;
  std::string note;
};
CoreDirections assignCoreDirections(IMeshGeometryEngine& engine, const SolidPtr& b, const std::vector<SolidPtr>& cores, const SolidPtr& part, const std::vector<Point3>& candidates, double reach,
                                    const MasterMoldEngineHooks& hooks);

/// The same split with the cores free to leave along different directions: `vs` are the directions to choose among (model frame, the first sets the frame, as `v` does above). With one direction it is
/// `analyzeSideCore`.
SideCoreSplit analyzeSideCores(IMeshGeometryEngine& engine, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, double margin, double toleranceMm, const Point3& u,
                               const std::vector<Point3>& vs, const MasterMoldEngineHooks& hooks, double minResolutionMm = 0);

/// `positions` / `indices`: the product in the model frame. `margin`: mold thickness around its bounds. Throws CodedError("cancelled").
SideCoreSplit analyzeSideCore(IMeshGeometryEngine& engine, const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, double margin, double toleranceMm,
                              const Point3& u, const Point3& v, const MasterMoldEngineHooks& hooks, double minResolutionMm = 0);

}  // namespace craft
