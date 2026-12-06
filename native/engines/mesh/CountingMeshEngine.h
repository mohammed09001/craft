#pragma once

// A geometry engine that counts what is asked of the engine it wraps (step 058): every call by kind, in the stage the caller says it is in, with its wall time and the triangles it was given and
// returned. It changes nothing: each call is the wrapped engine's, with the same arguments and the same result (solids are the wrapped engine's own). Engines made by `makeThreadCopy` and
// `makePreciseTwin` count into the same table, so work done on other threads and on the precise twin is counted too.

#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "IMeshGeometryEngine.h"

namespace craft {

enum class EngineOp {
  SolidFromMesh, Box, Cylinder, Sphere, ExtrudePolygon, Union, Intersect, Subtract, Split, Translate, Rotate, Transform, Simplify, Minkowski, LevelSet, MeshFromSolid, Decompose, SliceOverlap, AsOriginal, kCount
};

inline const char* engineOpName(EngineOp op) {
  static const char* names[] = {"solidFromMesh", "box", "cylinder", "sphere", "extrudePolygon", "union", "intersect", "subtract", "split", "translate", "rotate", "transform", "simplify", "minkowski", "levelSet", "meshFromSolid", "decompose", "sliceOverlap", "asOriginal"};
  return names[static_cast<int>(op)];
}

struct EngineOpCount {
  std::uint64_t calls = 0, nanos = 0, trianglesIn = 0, trianglesOut = 0, large = 0;  // large: calls that took or returned at least the table's threshold of triangles
  double seconds() const { return static_cast<double>(nanos) * 1e-9; }
};

/// The counts, by stage and kind. Shared by an engine and everything made from it.
class EngineCountTable {
 public:
  void setStage(const std::string& stage) {
    const std::lock_guard<std::mutex> lock(mutex_);
    stage_ = stage;
  }
  void setLargeThreshold(std::uint64_t triangles) { large_.store(triangles); }
  /// Notes an import of a mesh with this fingerprint; true when the same mesh (same coordinates, same triangles) was imported before in this table (a repeat: the work a cache of source solids would spare).
  bool noteImport(std::uint64_t fingerprint, std::uint64_t nanos, std::uint64_t triangles) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const bool repeat = !imported_.insert(fingerprint).second;
    if (repeat) {
      ++repeatedImports_;
      if (large_.load() > 0 && triangles >= large_.load()) ++repeatStages_[stage_];
      repeatedImportNanos_ += nanos;
      repeatedImportTriangles_ += triangles;
      if (large_.load() > 0 && triangles >= large_.load()) {
        ++repeatedLargeImports_;
        repeatedLargeImportNanos_ += nanos;
      }
    }
    return repeat;
  }
  std::uint64_t repeatedImports() const { const std::lock_guard<std::mutex> lock(mutex_); return repeatedImports_; }
  double repeatedImportSeconds() const { const std::lock_guard<std::mutex> lock(mutex_); return static_cast<double>(repeatedImportNanos_) * 1e-9; }
  /// The stages in which imports of the product's size or more repeated an earlier one, with how many.
  std::map<std::string, std::uint64_t> repeatStages() const { const std::lock_guard<std::mutex> lock(mutex_); return repeatStages_; }
  std::uint64_t repeatedLargeImports() const { const std::lock_guard<std::mutex> lock(mutex_); return repeatedLargeImports_; }
  double repeatedLargeImportSeconds() const { const std::lock_guard<std::mutex> lock(mutex_); return static_cast<double>(repeatedLargeImportNanos_) * 1e-9; }
  std::uint64_t repeatedImportTriangles() const { const std::lock_guard<std::mutex> lock(mutex_); return repeatedImportTriangles_; }
  void add(EngineOp op, std::uint64_t nanos, std::uint64_t in, std::uint64_t out) {
    const std::lock_guard<std::mutex> lock(mutex_);
    EngineOpCount& c = rows_[stage_][static_cast<std::size_t>(op)];
    ++c.calls;
    c.nanos += nanos;
    c.trianglesIn += in;
    c.trianglesOut += out;
    const std::uint64_t threshold = large_.load();
    if (threshold > 0 && (in >= threshold || out >= threshold)) ++c.large;
  }
  std::map<std::string, std::array<EngineOpCount, static_cast<std::size_t>(EngineOp::kCount)>> snapshot() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return rows_;
  }
  void clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    rows_.clear();
    imported_.clear();
    repeatStages_.clear();
    repeatedImports_ = repeatedImportNanos_ = repeatedImportTriangles_ = repeatedLargeImports_ = repeatedLargeImportNanos_ = 0;
  }

 private:
  mutable std::mutex mutex_;
  std::string stage_ = "(none)";
  std::atomic<std::uint64_t> large_{0};
  std::set<std::uint64_t> imported_;
  std::map<std::string, std::uint64_t> repeatStages_;
  std::uint64_t repeatedImports_ = 0, repeatedImportNanos_ = 0, repeatedImportTriangles_ = 0, repeatedLargeImports_ = 0, repeatedLargeImportNanos_ = 0;
  std::map<std::string, std::array<EngineOpCount, static_cast<std::size_t>(EngineOp::kCount)>> rows_;
};

class CountingMeshEngine final : public IMeshGeometryEngine {
 public:
  explicit CountingMeshEngine(std::unique_ptr<IMeshGeometryEngine> inner, std::shared_ptr<EngineCountTable> table = std::make_shared<EngineCountTable>()) : inner_(std::move(inner)), table_(std::move(table)) {}
  const std::shared_ptr<EngineCountTable>& table() const { return table_; }

  std::string implementation() const override { return inner_->implementation(); }
  std::unique_ptr<IMeshGeometryEngine> makePreciseTwin() const override {
    auto twin = inner_->makePreciseTwin();
    return twin ? std::make_unique<CountingMeshEngine>(std::move(twin), table_) : nullptr;
  }
  std::unique_ptr<IMeshGeometryEngine> makeThreadCopy() const override {
    auto copy = inner_->makeThreadCopy();
    return copy ? std::make_unique<CountingMeshEngine>(std::move(copy), table_) : nullptr;
  }
  SolidPtr solidFromMesh(const MeshPayload& mesh, double tolerance, const std::string& operation) override {
    const auto t0 = std::chrono::steady_clock::now();
    SolidPtr result = timed(EngineOp::SolidFromMesh, mesh.triangleCount(), [&] { return inner_->solidFromMesh(mesh, tolerance, operation); });
    // a fingerprint of what was imported (coordinates, triangles, tolerance): FNV-1a over their bytes
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const void* data, std::size_t bytes) {
      const auto* p = static_cast<const unsigned char*>(data);
      for (std::size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
    };
    mix(&tolerance, sizeof tolerance);
    mix(mesh.positions.data(), mesh.positions.size() * sizeof(double));
    mix(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
    table_->noteImport(h, nanosSince(t0), mesh.triangleCount());
    return result;
  }
  SolidPtr box(const Bounds3& bounds) override { return timed(EngineOp::Box, 0, [&] { return inner_->box(bounds); }); }
  SolidPtr asOriginal(const SolidPtr& solid) override { return timed(EngineOp::AsOriginal, triangles(solid), [&] { return inner_->asOriginal(solid); }); }
  SolidPtr cylinder(double radius, double height, int segments, const Point3& axis, const Point3& origin) override { return timed(EngineOp::Cylinder, 0, [&] { return inner_->cylinder(radius, height, segments, axis, origin); }); }
  SolidPtr unionOf(const std::vector<SolidPtr>& solids) override {
    std::uint64_t in = 0;
    for (const SolidPtr& s : solids) in += triangles(s);
    return timed(EngineOp::Union, in, [&] { return inner_->unionOf(solids); });
  }
  std::pair<SolidPtr, SolidPtr> splitByPlane(const SolidPtr& solid, const Point3& normal, double originOffset) override {
    const auto t0 = std::chrono::steady_clock::now();
    auto result = inner_->splitByPlane(solid, normal, originOffset);
    table_->add(EngineOp::Split, nanosSince(t0), triangles(solid), triangles(result.first) + triangles(result.second));
    return result;
  }
  SolidPtr translate(const SolidPtr& solid, double dx, double dy, double dz) override { return timed(EngineOp::Translate, triangles(solid), [&] { return inner_->translate(solid, dx, dy, dz); }); }
  SolidPtr rotate(const SolidPtr& solid, double rx, double ry, double rz) override { return timed(EngineOp::Rotate, triangles(solid), [&] { return inner_->rotate(solid, rx, ry, rz); }); }
  SolidPtr extrudePolygon(const std::vector<std::pair<double, double>>& polygon, double height, bool center) override { return timed(EngineOp::ExtrudePolygon, 0, [&] { return inner_->extrudePolygon(polygon, height, center); }); }
  SolidPtr transform(const SolidPtr& solid, const std::array<double, 12>& m) override { return timed(EngineOp::Transform, triangles(solid), [&] { return inner_->transform(solid, m); }); }
  SolidPtr sphere(double radius, int segments, const Point3& center) override { return timed(EngineOp::Sphere, 0, [&] { return inner_->sphere(radius, segments, center); }); }
  double sliceOverlapArea(const SolidPtr& a, double za, const SolidPtr& b, double zb) override {
    const auto t0 = std::chrono::steady_clock::now();
    const double area = inner_->sliceOverlapArea(a, za, b, zb);
    table_->add(EngineOp::SliceOverlap, nanosSince(t0), triangles(a) + triangles(b), 0);
    return area;
  }
  SolidPtr subtract(const SolidPtr& from, const SolidPtr& tool) override { return timed(EngineOp::Subtract, triangles(from) + triangles(tool), [&] { return inner_->subtract(from, tool); }); }
  SolidPtr intersect(const SolidPtr& a, const SolidPtr& b) override { return timed(EngineOp::Intersect, triangles(a) + triangles(b), [&] { return inner_->intersect(a, b); }); }
  std::vector<SolidPtr> decompose(const SolidPtr& solid) override {
    const auto t0 = std::chrono::steady_clock::now();
    auto parts = inner_->decompose(solid);
    std::uint64_t out = 0;
    for (const SolidPtr& p : parts) out += triangles(p);
    table_->add(EngineOp::Decompose, nanosSince(t0), triangles(solid), out);
    return parts;
  }
  SolidPtr simplify(const SolidPtr& solid, double tolerance) override { return timed(EngineOp::Simplify, triangles(solid), [&] { return inner_->simplify(solid, tolerance); }); }
  SolidPtr minkowskiSphere(const SolidPtr& solid, double radius, int segments) override { return timed(EngineOp::Minkowski, triangles(solid), [&] { return inner_->minkowskiSphere(solid, radius, segments); }); }
  SolidPtr levelSet(const std::function<double(const Point3&)>& sdf, const Bounds3& bounds, double edgeLength, double level, double tolerance) override {
    return timed(EngineOp::LevelSet, 0, [&] { return inner_->levelSet(sdf, bounds, edgeLength, level, tolerance); });
  }
  MeshPayload meshFromSolid(const SolidPtr& solid, const std::map<std::int64_t, FaceRole>& roles, const std::string& operation) override {
    const auto t0 = std::chrono::steady_clock::now();
    MeshPayload mesh = inner_->meshFromSolid(solid, roles, operation);
    table_->add(EngineOp::MeshFromSolid, nanosSince(t0), triangles(solid), mesh.triangleCount());
    return mesh;
  }

 private:
  static std::uint64_t triangles(const SolidPtr& s) { return s ? static_cast<std::uint64_t>(s->triangleCount()) : 0; }
  static std::uint64_t nanosSince(std::chrono::steady_clock::time_point t0) { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()); }
  template <class F>
  SolidPtr timed(EngineOp op, std::uint64_t in, F&& call) {
    const auto t0 = std::chrono::steady_clock::now();
    SolidPtr result;
    try {
      result = call();
    } catch (...) {
      table_->add(op, nanosSince(t0), in, 0);
      throw;
    }
    table_->add(op, nanosSince(t0), in, triangles(result));
    return result;
  }

  std::unique_ptr<IMeshGeometryEngine> inner_;
  std::shared_ptr<EngineCountTable> table_;
};

}  // namespace craft
