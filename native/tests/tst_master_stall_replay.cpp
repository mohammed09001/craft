// Diagnosis tool for the intermittent kernel stall of the release sweep (not a regression test: it does nothing unless CRAFT_STALL_REPLAY names a file written by CRAFT_SWEEP_STALL_DUMP).
// It reads a chunk the sweep gave up on (the moving body and up to 256 faces), runs the same union of prisms and intersection with the moving body on a worker thread with a time limit, and when the
// chunk does not finish reduces it (halving, then removing one prism at a time) to the smallest set of prisms that still does not finish.

#include <QtTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <thread>

#include "ManifoldMeshEngine.h"
#include "master/PlannerCommon.h"

using namespace craft;
using namespace craft::planner;

namespace {
struct Dump {
  double dz = 1, sMin = 0, tol = 0;
  MeshPayload moving;
  std::vector<std::array<double, 10>> faces;
};

bool load(const std::string& path, Dump& d) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::uint64_t header[4] = {};
  double numbers[3] = {};
  bool ok = std::fread(header, sizeof header, 1, f) == 1 && header[0] == 0x44505753ull && std::fread(numbers, sizeof numbers, 1, f) == 1;
  if (ok) {
    d.dz = numbers[0];
    d.sMin = numbers[1];
    d.tol = numbers[2];
    d.moving.positions.resize(header[1]);
    d.moving.indices.resize(header[2]);
    d.faces.resize(header[3]);
    ok = std::fread(d.moving.positions.data(), sizeof(double), header[1], f) == header[1] && std::fread(d.moving.indices.data(), sizeof(std::uint32_t), header[2], f) == header[2];
    for (auto& row : d.faces) ok = ok && std::fread(row.data(), sizeof(double), 10, f) == 10;
  }
  std::fclose(f);
  return ok;
}

/// true: finished inside the limit (volume in `volume`); false: did not (the thread is left running; the process ends after the test).
bool finishes(const Dump& d, const std::vector<std::size_t>& which, double limitSeconds, double& volume) {
  auto done = std::make_shared<std::promise<double>>();
  std::future<double> result = done->get_future();
  std::thread([d, which, done] {
    try {
      auto engine = createManifoldMeshEngine();
      std::vector<SolidPtr> prisms;
      for (std::size_t i : which) {
        const auto& r = d.faces[i];
        const double length = (r[9] - d.sMin) + 1.0;
        prisms.push_back(engine->solidFromMesh(prismMesh({r[0], r[1], r[2]}, {r[3], r[4], r[5]}, {r[6], r[7], r[8]}, {0, 0, -d.dz * length}), d.tol, "prism"));
      }
      const SolidPtr swept = prisms.size() == 1 ? prisms[0] : engine->unionOf(prisms);
      const SolidPtr moving = engine->solidFromMesh(d.moving, d.tol, "moving");
      const SolidPtr both = engine->intersect(moving, swept);
      done->set_value(both->isEmpty() ? 0.0 : both->volume());
    } catch (...) {
      done->set_value(-1.0);
    }
  }).detach();
  if (result.wait_for(std::chrono::duration<double>(limitSeconds)) != std::future_status::ready) return false;
  volume = result.get();
  return true;
}
}  // namespace

class TstMasterStallReplay : public QObject {
  Q_OBJECT
 private slots:
  void replay() {
    const QByteArray path = qgetenv("CRAFT_STALL_REPLAY");
    if (path.isEmpty()) QSKIP("CRAFT_STALL_REPLAY is not set");
    Dump d;
    QVERIFY2(load(path.toStdString(), d), "the dump could not be read");
    qInfo("moving body %zu triangles; chunk of %zu faces; dz %g, sMin %g, tolerance %g", d.moving.triangleCount(), d.faces.size(), d.dz, d.sMin, d.tol);
    std::vector<std::size_t> all(d.faces.size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    const double limit = qEnvironmentVariableIntValue("CRAFT_STALL_LIMIT_S") > 0 ? qEnvironmentVariableIntValue("CRAFT_STALL_LIMIT_S") : 30;
    double volume = 0;
    const auto t0 = std::chrono::steady_clock::now();
    const bool whole = finishes(d, all, limit, volume);
    qInfo("the whole chunk: %s (%.1f s, volume %.6f)", whole ? "finishes" : "DOES NOT FINISH", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), volume);
    if (whole) {
      // not a stall alone: where does the time go? (phases, then each prism cut against the moving body by itself)
      auto engine = createManifoldMeshEngine();
      const auto since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); };
      auto t = std::chrono::steady_clock::now();
      std::vector<SolidPtr> prisms;
      for (const auto& r : d.faces) prisms.push_back(engine->solidFromMesh(prismMesh({r[0], r[1], r[2]}, {r[3], r[4], r[5]}, {r[6], r[7], r[8]}, {0, 0, -d.dz * ((r[9] - d.sMin) + 1.0)}), d.tol, "prism"));
      qInfo("phase: %zu prisms built %.2f s", prisms.size(), since(t));
      t = std::chrono::steady_clock::now();
      const SolidPtr swept = engine->unionOf(prisms);
      (void)swept->volume();
      qInfo("phase: union %.2f s, %zu triangles in the union", since(t), engine->meshFromSolid(swept, {}, "u").triangleCount());
      t = std::chrono::steady_clock::now();
      const SolidPtr moving = engine->solidFromMesh(d.moving, d.tol, "moving");
      (void)moving->volume();
      qInfo("phase: moving body built %.2f s", since(t));
      t = std::chrono::steady_clock::now();
      const SolidPtr cut = engine->intersect(moving, swept);
      qInfo("phase: intersection %.2f s, volume %.6f", (void(cut->volume()), since(t)), cut->volume());
      std::vector<std::pair<double, std::size_t>> each;
      for (std::size_t i = 0; i < prisms.size(); ++i) {
        t = std::chrono::steady_clock::now();
        const SolidPtr one = engine->intersect(moving, prisms[i]);
        (void)one->volume();
        each.push_back({since(t), i});
      }
      // other ways to make the same cut: groups of fewer prisms, and cutting each prism first and uniting the pieces
      for (const std::size_t group : {8, 16, 32, 64, 128}) {
        t = std::chrono::steady_clock::now();
        double volumeSum = 0;
        for (std::size_t b = 0; b < prisms.size(); b += group) {
          const std::vector<SolidPtr> part(prisms.begin() + static_cast<long>(b), prisms.begin() + static_cast<long>(std::min(prisms.size(), b + group)));
          const SolidPtr cutGroup = engine->intersect(moving, part.size() == 1 ? part[0] : engine->unionOf(part));
          volumeSum += cutGroup->isEmpty() ? 0.0 : cutGroup->volume();
        }
        qInfo("groups of %zu prisms: %.2f s in all (sum of the groups' volumes %.6f)", group, since(t), volumeSum);
      }
      {
        t = std::chrono::steady_clock::now();
        std::vector<SolidPtr> pieces;
        for (const SolidPtr& prism : prisms) {
          const SolidPtr one = engine->intersect(moving, prism);
          if (!one->isEmpty() && one->volume() > 0) pieces.push_back(one);
        }
        const double cutSeconds = since(t);
        const SolidPtr united = pieces.empty() ? SolidPtr{} : (pieces.size() == 1 ? pieces[0] : engine->unionOf(pieces));
        qInfo("each prism cut first, then the %zu non-empty pieces united: %.2f s (cuts %.2f s), volume %.6f", pieces.size(), since(t), cutSeconds, united ? united->volume() : 0.0);
      }
      std::sort(each.rbegin(), each.rend());
      double sum = 0;
      for (const auto& e : each) sum += e.first;
      qInfo("each prism cut alone: total %.2f s, slowest %.2f s (face %zu), median %.3f s", sum, each[0].first, each[0].second, each[each.size() / 2].first);
      for (std::size_t k = 0; k < 5 && k < each.size(); ++k) {
        const auto& r = d.faces[each[k].second];
        const double ex = std::fabs(r[0] - r[3]) + std::fabs(r[1] - r[4]) + std::fabs(r[2] - r[5]);
        qInfo("  slow #%zu: face %zu %.2f s, length of prism %.3f, an edge %.4g", k, each[k].second, each[k].first, (r[9] - d.sMin) + 1.0, ex);
      }
      return;
    }
    // reduce: keep a half while that half alone still stalls, then drop single prisms
    std::vector<std::size_t> keep = all;
    bool shrunk = true;
    while (shrunk && keep.size() > 1) {
      shrunk = false;
      const std::size_t mid = keep.size() / 2;
      const std::vector<std::size_t> first(keep.begin(), keep.begin() + static_cast<long>(mid)), second(keep.begin() + static_cast<long>(mid), keep.end());
      for (const auto* half : {&first, &second}) {
        double v = 0;
        if (!finishes(d, *half, limit, v)) {
          keep = *half;
          shrunk = true;
          break;
        }
      }
      qInfo("  reducing: %zu prisms still stall", keep.size());
    }
    for (std::size_t k = 0; k < keep.size() && keep.size() > 1;) {
      std::vector<std::size_t> without = keep;
      without.erase(without.begin() + static_cast<long>(k));
      double v = 0;
      if (!finishes(d, without, limit, v)) keep = without;
      else ++k;
    }
    qInfo("the smallest set found that does not finish: %zu prism(s)", keep.size());
    for (std::size_t i : keep) {
      const auto& r = d.faces[i];
      qInfo("  face %zu: (%.9g %.9g %.9g) (%.9g %.9g %.9g) (%.9g %.9g %.9g) tMax %.9g", i, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9]);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterStallReplay)
#include "tst_master_stall_replay.moc"
