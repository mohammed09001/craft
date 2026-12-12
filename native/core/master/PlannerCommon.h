#pragma once

// Vectors, rigid frames and mesh helpers shared by the planner modules.
// Internal to the Master Mold planner: nothing outside core/master includes this.

#include <array>
#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "master/MasterTwoPart.h"

namespace craft::planner {

using V3 = std::array<double, 3>;
double dot(const V3& a, const V3& b);

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kInf = std::numeric_limits<double>::infinity();

/// Proper rotation whose rows are (e1, e2, u): it maps the release axis u onto +Z.
struct Frame {
  V3 row[3];
  V3 apply(const V3& p) const { return {dot(row[0], p), dot(row[1], p), dot(row[2], p)}; }
  V3 inverse(const V3& p) const {
    return {row[0][0] * p[0] + row[1][0] * p[1] + row[2][0] * p[2], row[0][1] * p[0] + row[1][1] * p[1] + row[2][1] * p[2],
            row[0][2] * p[0] + row[1][2] * p[1] + row[2][2] * p[2]};
  }
};

/// Column-major 3x4 affine matrix: three linear columns, then the translation.
struct Affine {
  std::array<double, 12> m{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
  V3 apply(const V3& p) const {
    return {m[0] * p[0] + m[3] * p[1] + m[6] * p[2] + m[9], m[1] * p[0] + m[4] * p[1] + m[7] * p[2] + m[10], m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11]};
  }
};

struct TriSet {
  std::vector<double> v;  // 9 per triangle
  std::vector<double> n;  // 3 per triangle, unit; (0,0,0) for a degenerate triangle
  std::size_t count() const { return n.size() / 3; }
};

/// The edge-connected bodies of a mesh: which body each triangle is in, and each body's signed volume and bounding-box diagonal.
struct BodySplit {
  std::vector<std::size_t> bodyOfTriangle;
  std::vector<double> volume, diagonal;
  std::vector<Bounds3> bounds;
};

V3 sub(const V3& a, const V3& b);
V3 cross(const V3& a, const V3& b);
double norm(const V3& a);
V3 scaled(const V3& a, double s);
V3 unit(const V3& a);
V3 toV3(const Point3& p);
Point3 toPoint(const V3& v);
Frame frameForAxis(const V3& axis);
Affine fromFrame(const Frame& f);
Affine compose(const Affine& outer, const Affine& inner);  // outer o inner (inner applied first)
std::array<double, 16> toColumnMajor4(const Affine& a);
TriSet buildTriSet(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices);
double inputResolution(const TriSet& t);
double meshArea(const MeshPayload& m);
MeshPayload prismMesh(const V3& a, const V3& b, const V3& c, const V3& shift);
/// The prisms of a set of faces extruded by one `shift`, with the faces that share an edge made into ONE solid each (step 060): the faces are joined into edge-connected patches, and each patch is
/// extruded as a whole: its faces below, the same faces shifted above, a wall along its boundary. For faces that project one to one along the shift (the faces of a seam plane, the faces
/// on a height field) this is the union of their separate prisms, without the shared walls that the union would have to dissolve (and without a solid, an import and a Boolean for each face).
/// A patch the single solid cannot represent safely (a vertex shared by two boundary loops, an edge used by more than two faces or twice the same way) is returned as its separate prisms.
std::vector<MeshPayload> patchPrismMeshes(const std::vector<std::array<V3, 3>>& faces, const V3& shift);
MasterFailure failureOf(MasterOutcomeCode code, MasterReleaseStage stage, std::string message, std::vector<std::string> diagnostics = {}, std::string subcode = {});
std::string fmt(double v);
MeshPayload cleanMesh(const MeshPayload& in);
MeshPayload exportMesh(IMeshGeometryEngine& engine, const SolidPtr& solid, const char* operation);
std::string factsText(const MeshPayload& m);
std::string axisText(const V3& u);
MeshPayload rotatedMesh(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices, const Frame& frame);

/// The frame of two release directions that are square to one another: z along u, x along the part of v square to u. False (and `frame` untouched) when they are not
/// square to within 0.02.
bool squareFrameFor(const V3& u, const V3& v, Frame& frame);
/// Puts the faces that are square to a coordinate axis on exact planes (see the definition).
void snapSquareFacesToPlanes(MeshPayload& mesh, double gapMm, double maxTilt, double& moved);
/// Puts the edges that run along a coordinate axis on exact lines: the vertices joined by edges within `maxTilt` (radians) of an axis go to a common line parallel to it, when none has to move more than
/// `gapMm` (the same tolerance as the planes), so that the facets of a hole drilled along an axis are exactly parallel to it. `moved` is the farthest a vertex was moved.
void snapEdgesAlongAxes(MeshPayload& mesh, double gapMm, double maxTilt, double& moved);
MeshPayload mapMesh(const MeshPayload& in, const std::function<V3(const V3&)>& f);
Bounds3 boundsFromCorners(double x0, double y0, double z0, double x1, double y1, double z1);
BodySplit splitBodies(const MeshPayload& m);
std::string pinchEdges(const MeshPayload& m);
MeshPayload withoutSlivers(const MeshPayload& m, double minVolumeMm3, int& dropped, double& droppedVolumeMm3);  // drops edge-connected bodies smaller than the volume
std::string bodyVolumes(const MeshPayload& m);
MasterSeedSnapshot withMesh(const MasterSeedSnapshot& seed, const MeshPayload& out);
MeshPayload payloadOf(const MasterSeedSnapshot& seed);

}  // namespace craft::planner
