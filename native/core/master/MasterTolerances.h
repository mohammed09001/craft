#pragma once

// The planner's fixed limits that are not user settings, in one place and by what they are. Process settings a user could change (clearances, walls, draft,
// seam tolerances) are fields of MasterProcessProfile; tolerances that follow the coordinates' size come from geometry/GeometryTolerance and inputResolution.

#include <cstddef>

namespace craft {

// --- numerical contact: statements about rounding, never about what a mold can feel ------------------------------------------------------------
/// A body of a release overlap may be this thick on average and still be contact, if the whole overlap passes the mean-thickness test. 10 um: below what a
/// printed tool resolves; at 1 um a curved seam's own micrometre wedges refused a releasable plan.
inline constexpr double kContactLumpFloorMm = 0.01;
/// A face of the product within this of a curved seam's height is on the seam and is extended through it before the halves are cut.
inline constexpr double kSeamTouchMm = 1e-3;
/// A disconnected body of working mold smaller than this on a refined seam is a speck of the Boolean, not mold anyone could fill: removed, counted, reported.
inline constexpr double kSeamSpeckMm3 = 1e-3;
/// The largest connected stretch of mold the pieces may leave where the product is, or fill where it is not (a pin eaten away, a hole left open or plugged), in the
/// reproduction check: 0.05 mm^3, the same bound as the overlap of the independent check. The mean deviation over the product's whole area, and a sample of surface
/// distances, can both miss a hole 1.2 mm across.
inline constexpr double kLostFeatureMm3 = 5e-2;

/// The most mold or product that may overlap once a part of a thin-column plan has actually been moved along its release (the film rule bounds how thick an
/// overlap is, not how much of it there is).
inline constexpr double kThinSeamMovedOverlapMm3 = 1e-2;

// --- the meshes a plan hands out, read back ----------------------------------------------------------------------------------------------------
/// A cast half may overlap its master, both read back from the exported meshes, by this much plus what float32 rounding can leave on a shared surface
/// (the float32 spacing at the largest coordinate times the master's area).
inline constexpr double kExportedCastOverlapFloorMm3 = 1e-2;
/// The exported halves may overlap each other or the product by less than this.
inline constexpr double kExportedHalfOverlapMm3 = 5e-2;

// --- allowed shape change when a source must be rebuilt --------------------------------------------------------------------------------------
/// The rebuilt surface may deviate (sampled, both ways) by this share of the longest side, and never by less than the floor being allowed.
inline constexpr double kRepairBudgetShareOfLongestSide = 0.005;
inline constexpr double kRepairBudgetFloorMm = 0.2;
/// The lattice a surface rebuild is made on: its cell edge is this share of the error budget (the rebuilt surface lies within about half a cell of the field's level, and the field's
/// own sign is a vote of rays), but no finer than the floor, and never more cells than the cap (two values of 8 bytes each: about 24 MB).
inline constexpr double kRepairLatticeShareOfBudget = 0.6;
inline constexpr double kRepairLatticeFloorMm = 0.3;
inline constexpr double kRepairLatticeMaxCells = 1.5e6;
/// The coordinates' resolution, as a share of a typical triangle's extent, above which the preflight cannot tell a touch from a crossing (see the self-intersection pass).
inline constexpr double kPreflightResolutionShareOfTriangle = 5e-3;

// --- print constraints -----------------------------------------------------------------------------------------------------------------------
inline constexpr double kThinFeatureLimitMm = 1.2;  // about three nozzle widths of a filament printer

// --- computation -----------------------------------------------------------------------------------------------------------------------------
/// A model centred farther from the origin than this is planned in a frame at its centre (float32 spacing grows with the coordinates).
inline constexpr double kLocalFrameBeyondMm = 500;
/// Samples per surface for the reported reproduction deviation (30,000 cost 1.2 s on an 80,000-triangle part).
inline constexpr std::size_t kFidelitySamples = 5000;

}  // namespace craft
