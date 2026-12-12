#pragma once

// The orientation in which a master is poured and printed, chosen for each working half on its own (step 054).
//
// A master holds the impression of one working half W: printed standing on its floor with its pour face open toward +d, filled with mold-making material, from which the cast half W is lifted out
// along +d. The product's release axis is one candidate for d, not the only one: W has its own shape, and any direction along which W can be lifted out of the container that took its impression
// is a way to pour it. That is the case exactly when W has no undercut along d: no line along d meets W in two separate pieces, because the master's material between the two would sit above the
// lower piece and hold it (the trapped-mold test of step 049, applied to the half instead of the product, with the same thickness rule: a gap thinner than the contact tolerance is contact).
// The sign of d does not change that (a line meets W in one piece along d if it does along -d); it decides which face of W is the open top, and with it the printed height and base.
//
// For each candidate direction this reports whether the half is releasable, how thick its worst undercut is, how tall the master stands and what footprint it has, and which is the half's own
// release direction. It is analysis: nothing here builds a master. The planner's masters are still poured along the half's own release direction, which is checked by sweeping the built solids;
// what this adds is that the alternatives are known, and for each whether it is a real alternative.

#include <string>
#include <vector>

#include "contracts/Geometry.h"
#include "master/MasterEngine.h"

namespace craft {

struct PourOption {
  Point3 direction;              // unit, the half's frame: the way the cast half lifts out of its master
  bool isOwn = false;            // the half's own release direction (what the planner pours along)
  bool releasable = false;       // no region of undercut thicker than the contact tolerance
  int undercutRegions = 0;       // regions of trapped material thicker than the tolerance (the real ones)
  double thickestUndercutMm = 0; // the tallest gap, thin or real
  double heightMm = 0;           // the half's extent along `direction` (the master adds its base)
  double footprintMm2 = 0;       // the bounding rectangle of the half across `direction`
};

/// Options for `half` (a closed surface): the half's own direction first, then +/- the three axes of its frame and the two senses of the own direction, distinct within 1.5 degrees,
/// each analysed on a grid of `columns` along its longest side with the undercut tolerance `thinMm`.
std::vector<PourOption> analyzePourOptions(const MeshPayload& half, const Point3& ownDirection, int columns, double thinMm, const MasterMoldEngineHooks& hooks);

/// One line per option, for a plan's log.
std::string describePourOptions(const std::string& halfName, const std::vector<PourOption>& options);

}  // namespace craft
