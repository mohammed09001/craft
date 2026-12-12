#pragma once

// TEST CODE ONLY: a geometry engine that wraps another and can be made to hang. While `control->stall` is set, every `intersect` (the Boolean the release sweeps and the read-back are made of) blocks
// until `control->release` is set: a stand-in for the kernel call that loops on degenerate geometry (one was seen on a thin-column fixture), which cannot be interrupted and which the planner has
// to give up on. Engines made by `makeThreadCopy` share the control, so a thread of a sweep or of the read-back hangs the same way. `blocked` counts the calls that are waiting now and `entered`
// the calls that have ever waited; after `release` every waiting call goes on and finishes (`finished`), which is how a test shows that no thread is left behind.

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "IMeshGeometryEngine.h"

namespace craft {

struct StallControl {
  std::atomic<bool> stall{false}, release{false};
  std::atomic<int> blocked{0}, entered{0}, finished{0};
  std::atomic<std::size_t> hangUnionAbove{0};  // when set, a union of more solids than this hangs the way a stalled intersect does (a union that has grown out of proportion, not a loop)
};

class StallingMeshEngine final : public IMeshGeometryEngine {
 public:
  StallingMeshEngine(std::unique_ptr<IMeshGeometryEngine> inner, std::shared_ptr<StallControl> control) : inner_(std::move(inner)), control_(std::move(control)) {}
  const std::shared_ptr<StallControl>& control() const { return control_; }

  std::string implementation() const override { return inner_->implementation(); }
  std::unique_ptr<IMeshGeometryEngine> makePreciseTwin() const override {
    auto twin = inner_->makePreciseTwin();
    return twin ? std::make_unique<StallingMeshEngine>(std::move(twin), control_) : nullptr;
  }
  std::unique_ptr<IMeshGeometryEngine> makeThreadCopy() const override {
    auto copy = inner_->makeThreadCopy();
    return copy ? std::make_unique<StallingMeshEngine>(std::move(copy), control_) : nullptr;
  }
  SolidPtr solidFromMesh(const MeshPayload& mesh, double tolerance, const std::string& operation) override { return inner_->solidFromMesh(mesh, tolerance, operation); }
  SolidPtr box(const Bounds3& bounds) override { return inner_->box(bounds); }
  SolidPtr asOriginal(const SolidPtr& solid) override { return inner_->asOriginal(solid); }
  SolidPtr cylinder(double radius, double height, int segments, const Point3& axis, const Point3& origin) override { return inner_->cylinder(radius, height, segments, axis, origin); }
  SolidPtr unionOf(const std::vector<SolidPtr>& solids) override {
    if (const std::size_t limit = control_->hangUnionAbove.load(); limit > 0 && solids.size() > limit) {
      ++control_->entered;
      ++control_->blocked;
      while (!control_->release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      --control_->blocked;
      ++control_->finished;
    }
    return inner_->unionOf(solids);
  }
  std::pair<SolidPtr, SolidPtr> splitByPlane(const SolidPtr& solid, const Point3& normal, double originOffset) override { return inner_->splitByPlane(solid, normal, originOffset); }
  SolidPtr translate(const SolidPtr& solid, double dx, double dy, double dz) override { return inner_->translate(solid, dx, dy, dz); }
  SolidPtr rotate(const SolidPtr& solid, double rx, double ry, double rz) override { return inner_->rotate(solid, rx, ry, rz); }
  SolidPtr extrudePolygon(const std::vector<std::pair<double, double>>& polygon, double height, bool center) override { return inner_->extrudePolygon(polygon, height, center); }
  SolidPtr transform(const SolidPtr& solid, const std::array<double, 12>& m) override { return inner_->transform(solid, m); }
  SolidPtr sphere(double radius, int segments, const Point3& center) override { return inner_->sphere(radius, segments, center); }
  double sliceOverlapArea(const SolidPtr& a, double za, const SolidPtr& b, double zb) override { return inner_->sliceOverlapArea(a, za, b, zb); }
  SolidPtr subtract(const SolidPtr& from, const SolidPtr& tool) override { return inner_->subtract(from, tool); }
  SolidPtr intersect(const SolidPtr& a, const SolidPtr& b) override {
    if (control_->stall.load()) {
      ++control_->entered;
      ++control_->blocked;
      while (!control_->release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      --control_->blocked;
      ++control_->finished;
    }
    return inner_->intersect(a, b);
  }
  std::vector<SolidPtr> decompose(const SolidPtr& solid) override { return inner_->decompose(solid); }
  SolidPtr simplify(const SolidPtr& solid, double tolerance) override { return inner_->simplify(solid, tolerance); }
  SolidPtr minkowskiSphere(const SolidPtr& solid, double radius, int segments) override { return inner_->minkowskiSphere(solid, radius, segments); }
  SolidPtr levelSet(const std::function<double(const Point3&)>& sdf, const Bounds3& bounds, double edgeLength, double level, double tolerance) override { return inner_->levelSet(sdf, bounds, edgeLength, level, tolerance); }
  MeshPayload meshFromSolid(const SolidPtr& solid, const std::map<std::int64_t, FaceRole>& roles, const std::string& operation) override { return inner_->meshFromSolid(solid, roles, operation); }

 private:
  std::unique_ptr<IMeshGeometryEngine> inner_;
  std::shared_ptr<StallControl> control_;
};

}  // namespace craft
