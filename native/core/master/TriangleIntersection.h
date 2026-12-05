#pragma once

// Triangle/triangle intersection with the semantics of three-mesh-bvh
// ExtendedTriangle.intersectsTriangle (Moller test, SAT for coplanar pairs,
// explicit degenerate-triangle handling). Used by the Master Mold preflight
// self-intersection pass, so results agree with the reference on borderline
// pairs.

namespace craft {

struct TriVec {
  double x = 0, y = 0, z = 0;
};

struct IntersectTriangle {
  TriVec a, b, c;
};

/// `planeToleranceMm` > 0 makes two triangles that lie in each other's plane to within that distance count as coplanar and be judged by their overlap in that
/// plane. The exact test (tolerance 0, the three-mesh-bvh behaviour) takes triangles that are coplanar only up to the rounding of float32 coordinates, as the
/// walls of a real model are, for two planes crossing at an angle of 1e-7, and the line they share is then arbitrary: it flags triangles that are apart.
bool trianglesIntersect(const IntersectTriangle& first, const IntersectTriangle& second, double planeToleranceMm = 0);

/// How two intersecting triangles meet. Only a crossing (each triangle has vertices strictly on both sides of the other's plane) or an overlap in one plane
/// (two sheets lying on each other) is a self-intersection of a solid; a touch (an edge or corner of one resting on the other, nothing passing through) encloses
/// no volume twice and is only a contact.
enum class TriangleContact { None, Touch, Cross, Coplanar };
TriangleContact classifyTriangleContact(const IntersectTriangle& first, const IntersectTriangle& second, double planeToleranceMm);

/// For two triangles that share one vertex or one edge: true when they also meet in more than that, i.e. one passes through the other (the edge away from the
/// shared vertex crosses its inside) or, lying in one plane, they cover common area (a face folded back onto its neighbour). `firstShared` and `secondShared`
/// are bit masks (corner a = 1, b = 2, c = 4) of the shared corners of each. Ordinary mesh neighbours return false.
bool adjacentTrianglesOverlap(const IntersectTriangle& first, const IntersectTriangle& second, unsigned firstShared, unsigned secondShared, double planeToleranceMm);

}  // namespace craft
