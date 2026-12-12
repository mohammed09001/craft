#pragma once

// The partition a Master Mold plan makes (step 046), stated as a contract on its own, apart from how any planner finds it.
//
// A plan is TWO COMPLEMENTARY DOMAINS and TWO ORDERED RELEASE PATHS. The domains are the working halves: together with the product they fill the mold envelope, with nothing of one in the
// other or in the product. Each half leaves the product along its own release path, one after the other: the first clears the product and the second, then the second clears the product.
// The motion class of the planner today is translation, A along +u and B along -u (opposing), for which the order does not matter (`orderIndependent`); the contract does not assume it,
// so a pair of directions that are not opposite is representable and then the order is part of the plan.
//
// Four layers are kept apart, because each has its own frame and its own change:
//   source      the product as received (identified by its geometry version; never altered by a plan);
//   seam        how the envelope is divided: kind, pull axis and offset, in the model frame;
//   halves      the two domains, in the model frame, with the direction each leaves along;
//   pour frames each master's own manufacturing frame (the model-to-print transform and the pour direction), independent of the other master's and of the product's release axis.
//
// `checkPartition` is structural (no geometry operation) and is part of what makes a plan valid. `checkPartitionGeometry` uses the Boolean kernel and says whether the halves and the product
// are what the contract says: pairwise disjoint (up to the film a kernel leaves on a shared face) and one connected body together. It is a test and diagnostic, not a planner step.

#include <array>
#include <string>
#include <vector>

#include "IMeshGeometryEngine.h"
#include "master/MasterContract.h"

namespace craft {

struct PartitionDomain {
  MasterToolId id = MasterToolId::A;
  double volumeMm3 = 0;
  Bounds3 bounds;
};

struct PartitionRelease {
  MasterToolId half = MasterToolId::A;
  Point3 direction;     // unit, model frame
  int rank = 0;         // 0 leaves first. A two-part plan lists A then B.
};

struct PartitionPourFrame {
  MasterToolId id = MasterToolId::A;
  std::array<double, 16> printFromModel{};  // column-major, model frame to this master's manufacturing frame
  Point3 pourDirection;                     // manufacturing frame
  /// The half's release direction as it is in the manufacturing frame (the rotation part of `printFromModel` applied to it): the way the cast half lifts out of its master.
  Point3 releaseInPrintFrame;
};

struct MasterPartition {
  // source
  std::string sourceGeometryVersion;
  // seam
  std::string seamKind;
  Point3 pullAxis;
  double planeOffsetMm = 0;
  // halves
  std::vector<PartitionDomain> domains;
  std::vector<PartitionRelease> releases;  // in release order
  /// True when the two release directions are opposite: the halves then leave in opposite senses along one line and neither has to wait for the other.
  bool orderIndependent = false;
  // pour frames
  std::vector<PartitionPourFrame> frames;
  bool twoPart() const { return domains.size() == 2; }
};

/// The partition of a plan, read from the plan alone.
MasterPartition partitionOf(const MasterMoldPlan& plan);

/// Violations of the contract that can be seen without a geometry operation; empty when there are none. Exactly two domains, releases and frames for a two-part plan (a three-piece plan has
/// its cores besides, each with its own); the releases ranked and unit; for opposing translation A along +pullAxis and B along -pullAxis; every pour frame a rigid transform that carries the
/// half's release direction to the way the cast half lifts out of its master.
std::vector<std::string> checkPartition(const MasterMoldPlan& plan);

/// With the kernel: the halves are disjoint from one another and from the product, and the three together are one connected body. Empty when they are.
std::vector<std::string> checkPartitionGeometry(IMeshGeometryEngine& engine, const MasterMoldPlan& plan, const MeshPayload& product);

}  // namespace craft
