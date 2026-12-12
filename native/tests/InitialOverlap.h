#pragma once

// TEST CODE ONLY: whether two closed bodies interpenetrate before any motion (step 072), the part of continuous release collision that `TranslationClearance` assumes away ("the bodies do not
// overlap at the start"). It shares nothing with the planner's Boolean checks.
//
// Two closed triangle meshes overlap at the start when their interiors share a point. They do not when they are apart or only touch: a face against a face, an edge along a face, an edge against an edge,
// a vertex against anything. Three things are looked for, and any one of them is an overlap:
//   1. a proper crossing: a triangle of one has corners strictly on both sides of the plane of a triangle of the other, and the other likewise, and the segment they share has length;
//   2. a corner of one strictly inside the other (containment with no crossing: a small body in a cavity of a large one);
//   3. a point a little way inside a face of one (the face's centre, `probeMm` below the surface; it must itself be inside that body) strictly inside the other: two bodies that coincide or share a wall, and nothing crosses.
// "Strictly" means farther than `toleranceMm` from the other's surface. A point exactly on a surface, or an overlap thinner than `probeMm` that has no crossing, is NOT found (documented below).
// The inside test is a ray parity along two fixed directions that have to agree; when three directions disagree the answer is `Unresolved`, which a caller must treat as an overlap.

#include <array>
#include <cstdint>

#include "contracts/Geometry.h"

namespace craft {

enum class StartOverlap { Clear, Overlap, Unresolved };

struct StartOverlapResult {
  StartOverlap verdict = StartOverlap::Clear;
  int crossings = 0;           // pairs of triangles that cross properly
  int cornersInside = 0;       // corners of either body strictly inside the other
  int probesInside = 0;        // inward probe points strictly inside the other
  std::array<double, 3> witness{};  // a point of the first overlap found
};

/// Limits: a crossing needs a shared segment longer than `toleranceMm`; an overlap thinner than `probeMm` is found only if the surfaces cross. Both bodies must be closed and consistently wound.
StartOverlapResult bodiesOverlapAtStart(const MeshPayload& a, const MeshPayload& b, double toleranceMm = 1e-6, double probeMm = 1e-4);

}  // namespace craft
