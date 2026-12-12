#include "master/MasterSweep.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <mutex>
#include <numeric>
#include <unordered_map>
#include <optional>
#include <thread>
#include <tuple>
#include "geometry/TriangleTree.h"
#include "geometry/GeometryTolerance.h"
#include "geometry/MeshAnalysis.h"
#include "geometry/SignedDistance.h"
#include "master/MasterCoverage.h"
#include "master/MasterGuard.h"
#include "master/MasterPlanning.h"
#include "master/MasterSplit.h"
#include "master/MeshRepair.h"

namespace craft::planner {

// --- sweep verification ---------------------------------------------------------------------------------------------------------------------

/// Continuous collision test of `moving` translating along dz * (0,0,1) (dz = +1 or -1) until it is clear of everything, against fixed obstacle
/// meshes. A body S sliding by d can only run into an obstacle through an obstacle face whose outward normal opposes d: the point of S that meets
/// it travels along d through the open side of that face. So the swept volume reaching that face is S intersected with the face extruded back
/// along -d. Faces that do not oppose the motion cannot be run into, and faces parallel to it only slide (zero-draft contact, reported).
SweepOutcome verifySweepCore(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm) {
  SweepOutcome out;
  const auto collectStarted = std::chrono::steady_clock::now();
  const Bounds3 mb = moving->bounds();
  const double sMin = dz > 0 ? mb.min.z : -mb.max.z;
  const double sMax = dz > 0 ? mb.max.z : -mb.min.z;
  struct Face { V3 a, b, c; double tMax; double nd; };
  std::vector<Face> faces;

  // Column map of the moving body: for each footprint cell, the lowest (trailing) point of its material along the motion. An obstacle face can only be
  // reached if some column under its footprint holds material behind it; this discards the many faces that merely sit inside the body's bounding box.
  constexpr int kCells = 256;
  const double cellW = std::max(1e-9, (mb.max.x - mb.min.x) / kCells), cellH = std::max(1e-9, (mb.max.y - mb.min.y) / kCells);
  std::vector<double> colMin(static_cast<std::size_t>(kCells) * kCells, kInf);
  const auto cellRange = [&](double lo0, double hi0, double lo1, double hi1, int& i0, int& i1, int& j0, int& j1) {
    i0 = std::clamp(static_cast<int>(std::floor((lo0 - mb.min.x) / cellW)), 0, kCells - 1);
    i1 = std::clamp(static_cast<int>(std::floor((hi0 - mb.min.x) / cellW)), 0, kCells - 1);
    j0 = std::clamp(static_cast<int>(std::floor((lo1 - mb.min.y) / cellH)), 0, kCells - 1);
    j1 = std::clamp(static_cast<int>(std::floor((hi1 - mb.min.y) / cellH)), 0, kCells - 1);
  };
  for (std::size_t i = 0; i < movingMesh.triangleCount(); ++i) {
    double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf}, tLow = kInf;
    for (int k = 0; k < 3; ++k) {
      const std::size_t vi = movingMesh.indices[3 * i + static_cast<std::size_t>(k)];
      tLow = std::min(tLow, dz * movingMesh.positions[3 * vi + 2]);
      for (int a = 0; a < 2; ++a) {
        lo[a] = std::min(lo[a], movingMesh.positions[3 * vi + static_cast<std::size_t>(a)]);
        hi[a] = std::max(hi[a], movingMesh.positions[3 * vi + static_cast<std::size_t>(a)]);
      }
    }
    int i0, i1, j0, j1;
    cellRange(lo[0], hi[0], lo[1], hi[1], i0, i1, j0, j1);
    for (int a = i0; a <= i1; ++a)
      for (int b = j0; b <= j1; ++b) colMin[static_cast<std::size_t>(a * kCells + b)] = std::min(colMin[static_cast<std::size_t>(a * kCells + b)], tLow);
  }
  for (const MeshPayload* mesh : obstacles) {
    const std::size_t tc = mesh->triangleCount();
    for (std::size_t i = 0; i < tc; ++i) {
      V3 p[3];
      double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf};
      double tMax = -kInf, tMin = kInf;
      for (int k = 0; k < 3; ++k) {
        const std::size_t vi = mesh->indices[3 * i + static_cast<std::size_t>(k)];
        p[k] = {mesh->positions[3 * vi], mesh->positions[3 * vi + 1], mesh->positions[3 * vi + 2]};
        tMax = std::max(tMax, dz * p[k][2]);
        tMin = std::min(tMin, dz * p[k][2]);
        for (int a = 0; a < 2; ++a) {
          lo[a] = std::min(lo[a], p[k][static_cast<std::size_t>(a)]);
          hi[a] = std::max(hi[a], p[k][static_cast<std::size_t>(a)]);
        }
      }
      const V3 cr = cross(sub(p[1], p[0]), sub(p[2], p[0]));
      const double len = norm(cr);
      if (!(len > 0) || !std::isfinite(len)) continue;
      if (tMax <= sMin + reachMm) continue;                    // lies entirely behind the moving body's trailing end: can never be reached
      if (lo[0] > mb.max.x || hi[0] < mb.min.x || lo[1] > mb.max.y || hi[1] < mb.min.y) continue;  // outside its footprint
      const double nd = dz * cr[2] / len;
      // A wall that is parallel to the motion to the resolution of the input (it leans by less than reachMm over its own height) slides: the rounding of a model that was turned or
      // lies far from the origin tips a wall 0.8 mm high by 1e-4 of an angle, and as an "opposing face" it extrudes into a prism that the moving body overlaps by a film.
      const bool parallelToResolution = std::fabs(nd) < 0.1 && (tMax - tMin) * std::fabs(nd) <= reachMm;
      if (nd < -profile.slidingSine && !parallelToResolution) {
        int i0, i1, j0, j1;
        cellRange(lo[0], hi[0], lo[1], hi[1], i0, i1, j0, j1);
        bool reachable = false;
        for (int a = i0; a <= i1 && !reachable; ++a)
          for (int b = j0; b <= j1; ++b)
            if (colMin[static_cast<std::size_t>(a * kCells + b)] < tMax - reachMm) { reachable = true; break; }
        if (!reachable) continue;
        faces.push_back({p[0], p[1], p[2], tMax, nd});
      } else if ((std::fabs(nd) <= profile.slidingSine || parallelToResolution) && tMin < sMax) {
        out.slidingAreaMm2 += 0.5 * len;
      }
    }
  }
  // Faces the kernel cannot hold as a prism are left out of the sweep, counted, and bounded. It reads float32 coordinates and merges vertices closer than the
  // tolerance, so a face whose longest edge is within twice the tolerance collapses to a point, and a long sliver (width, twice the area over the longest edge,
  // within eight float32 spacings at its position) collapses to a line when its coordinates are rounded; a boolean on such a degenerate prism crashed the process
  // (an access violation) on a seam whose smallest triangles were 1e-9 mm^2. Sweeping a sliver as a wider strip was tried and removed: the strip covers the
  // triangle but is far wider than it, and its surplus alone came to 7e-5 mm^3 of "overlap" on an ordinary plan, enough to fail its first sweep. What is left out
  // can hide at most its area times the prism length (kept on the outcome and written on the release check); the overlap such a needle can make is no thicker
  // than the face is wide.
  {
    const double minEdge = 2 * toleranceMm;
    std::vector<Face> kept;
    kept.reserve(faces.size());
    for (const Face& f : faces) {
      const double longest = std::max({norm(sub(f.b, f.a)), norm(sub(f.c, f.b)), norm(sub(f.a, f.c))});
      double reach = 0;
      for (const V3* v : {&f.a, &f.b, &f.c})
        for (int k = 0; k < 3; ++k) reach = std::max(reach, std::fabs((*v)[static_cast<std::size_t>(k)]));
      const double area = 0.5 * norm(cross(sub(f.b, f.a), sub(f.c, f.a)));
      if (longest > minEdge && 2 * area / longest > 8 * 1.2e-7 * reach) {
        kept.push_back(f);
        continue;
      }
      ++out.skippedFaces;
      out.skippedAreaMm2 += area;
      out.skippedBoundMm3 += area * ((f.tMax - sMin) + 1.0);
    }
    faces = std::move(kept);
  }
  out.opposingFaces = static_cast<int>(faces.size());
  // Step 073, the direct query: the prism of an opposing face is its footprint extruded back along the motion, so it can meet the moving body only where some triangle of the moving body lies under that
  // footprint. A face whose footprint (grown by the input's own resolution) is overlapped by no footprint of the moving body is resolved clear without building its prism or asking the kernel
  // anything; every other face goes to the kernel as before, which is the exact resolution. The test is conservative (a separation must exceed the margin to count; a degenerate triangle is a segment or
  // a point and is still compared), so a face that could touch material is never dropped.
  if (!faces.empty() && profile.directReachQuery) {
    const std::size_t mt = movingMesh.triangleCount();
    struct Foot { double x[3], y[3], lox, hix, loy, hiy; };
    std::vector<Foot> feet(mt);
    for (std::size_t i = 0; i < mt; ++i) {
      Foot& f = feet[i];
      f.lox = f.loy = kInf;
      f.hix = f.hiy = -kInf;
      for (int k = 0; k < 3; ++k) {
        const std::size_t vi = movingMesh.indices[3 * i + static_cast<std::size_t>(k)];
        f.x[k] = movingMesh.positions[3 * vi];
        f.y[k] = movingMesh.positions[3 * vi + 1];
        f.lox = std::min(f.lox, f.x[k]);
        f.hix = std::max(f.hix, f.x[k]);
        f.loy = std::min(f.loy, f.y[k]);
        f.hiy = std::max(f.hiy, f.y[k]);
      }
    }
    const int grid = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(std::max<std::size_t>(mt, 1))) / 2), 8, 512);
    const double gw = std::max(1e-9, (mb.max.x - mb.min.x) / grid), gh = std::max(1e-9, (mb.max.y - mb.min.y) / grid);
    const auto gx = [&](double x) { return std::clamp(static_cast<int>(std::floor((x - mb.min.x) / gw)), 0, grid - 1); };
    const auto gy = [&](double y) { return std::clamp(static_cast<int>(std::floor((y - mb.min.y) / gh)), 0, grid - 1); };
    std::vector<std::uint32_t> cellStart(static_cast<std::size_t>(grid) * grid + 1, 0), cellItems;
    for (const Foot& f : feet)
      for (int a = gx(f.lox); a <= gx(f.hix); ++a)
        for (int b = gy(f.loy); b <= gy(f.hiy); ++b) ++cellStart[static_cast<std::size_t>(a * grid + b) + 1];
    for (std::size_t k = 0; k + 1 < cellStart.size(); ++k) cellStart[k + 1] += cellStart[k];
    cellItems.resize(cellStart.back());
    {
      std::vector<std::uint32_t> next(cellStart.begin(), cellStart.end() - 1);
      for (std::size_t i = 0; i < mt; ++i)
        for (int a = gx(feet[i].lox); a <= gx(feet[i].hix); ++a)
          for (int b = gy(feet[i].loy); b <= gy(feet[i].hiy); ++b) cellItems[next[static_cast<std::size_t>(a * grid + b)]++] = static_cast<std::uint32_t>(i);
    }
    const double margin = std::max(reachMm, 2 * toleranceMm);
    const auto overlap2D = [&](const double ax[3], const double ay[3], const double bx[3], const double by[3]) {
      for (int pass = 0; pass < 2; ++pass) {
        const double* px = pass == 0 ? ax : bx;
        const double* py = pass == 0 ? ay : by;
        for (int e = 0; e < 3; ++e) {
          const int e2 = (e + 1) % 3;
          double nx = py[e2] - py[e], ny = px[e] - px[e2];  // the normal of this edge
          const double len = std::sqrt(nx * nx + ny * ny);
          if (!(len > 1e-300)) continue;
          nx /= len;
          ny /= len;
          double lowA = kInf, highA = -kInf, lowB = kInf, highB = -kInf;
          for (int k = 0; k < 3; ++k) {
            const double da = nx * ax[k] + ny * ay[k], db = nx * bx[k] + ny * by[k];
            lowA = std::min(lowA, da);
            highA = std::max(highA, da);
            lowB = std::min(lowB, db);
            highB = std::max(highB, db);
          }
          if (highA < lowB - margin || highB < lowA - margin) return false;
        }
      }
      return true;
    };
    std::vector<std::uint32_t> stamp(mt, 0);
    std::uint32_t round = 0;
    std::vector<Face> kept;
    kept.reserve(faces.size());
    for (const Face& f : faces) {
      const double fx[3] = {f.a[0], f.b[0], f.c[0]}, fy[3] = {f.a[1], f.b[1], f.c[1]};
      const double lox = std::min({fx[0], fx[1], fx[2]}) - margin, hix = std::max({fx[0], fx[1], fx[2]}) + margin, loy = std::min({fy[0], fy[1], fy[2]}) - margin, hiy = std::max({fy[0], fy[1], fy[2]}) + margin;
      ++round;
      bool reaches = false;
      for (int a = gx(lox); a <= gx(hix) && !reaches; ++a)
        for (int b = gy(loy); b <= gy(hiy) && !reaches; ++b) {
          const std::size_t cell = static_cast<std::size_t>(a * grid + b);
          for (std::uint32_t it = cellStart[cell]; it < cellStart[cell + 1]; ++it) {
            const std::uint32_t id = cellItems[it];
            if (stamp[id] == round) continue;
            stamp[id] = round;
            const Foot& m = feet[id];
            if (m.hix < lox || m.lox > hix || m.hiy < loy || m.loy > hiy) continue;
            if (overlap2D(fx, fy, m.x, m.y)) {
              reaches = true;
              break;
            }
          }
        }
      if (reaches) kept.push_back(f);
    }
    out.resolvedByQuery = static_cast<int>(faces.size() - kept.size());
    faces = std::move(kept);
  }
  out.collectMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - collectStarted).count();
  if (faces.empty()) return out;
  if (static_cast<int>(faces.size()) > profile.maxSweepPrisms) {
    out.verification = MasterVerification::Unverified;
    double lowReach = kInf, highReach = -kInf;
    for (const Face& f : faces) {
      lowReach = std::min(lowReach, f.tMax - sMin);
      highReach = std::max(highReach, f.tMax - sMin);
    }
    out.note = std::to_string(faces.size()) + " opposing faces exceed the sweep budget of " + std::to_string(profile.maxSweepPrisms) +
               " (they reach " + fmt(lowReach) + " to " + fmt(highReach) + " mm past the moving body's trailing end); the release is not certified.";
    return out;
  }
  try {
    // The faces go in chunks of 256 prisms (64 would avoid the slow chunk of the lens stall, but costs +70 % on other curved plans: see the report on the lens stall); each chunk is unioned and cut against the moving body on its own (moving ∩ (∪ chunks) = ∪ (moving ∩ chunk)), so the
    // chunks are independent and run on worker threads: the kernel is single-threaded and this is where nearly all of a release check's time goes. The moving body
    // is evaluated once first, so the workers only read it.
    constexpr std::size_t kChunk = 256;
    (void)moving->volume();
    // The threads are joined before this function returns, with one exception: a kernel call cannot be interrupted, and one that loops on degenerate geometry has
    // been seen (a thin-column fixture: a thread at full CPU for hours). After the time limit such a thread is given up, the outcome says `kernelStalled`, and the
    // plan ends there; only ending the process (the geometry worker's job) frees it. So everything the threads touch is owned jointly with them.
    struct ChunkJob {
      std::vector<Face> faces;
      SolidPtr moving;
      MeshPayload movingMesh;
      std::unique_ptr<IMeshGeometryEngine> ownEngine;  // the threads' own engine (when the kernel adapter can make one): a thread that is given up on outlives the caller's
      IMeshGeometryEngine* engine = nullptr;           // ownEngine, or the caller's when there is no copy (the application then ends the process after a stall)
      double dz = 1, sMin = 0, toleranceMm = 0;
      std::size_t chunkCount = 0;
      std::vector<SolidPtr> pieces;
      std::vector<double> chunkMs;                     // the time of each chunk, written by the thread that did it
      std::atomic<std::uint64_t> peakPrivate{0};       // the most private bytes seen when a chunk finished
      std::vector<std::exception_ptr> errors;
      std::atomic<std::size_t> nextChunk{0}, done{0};
      std::vector<char> claimed;                  // per chunk: whose result stands (guarded by mutex): the first of the worker that did it and the redo after the time limit to say so
      std::unique_ptr<std::atomic<int>[]> state;  // per chunk: 0 not started, 1 running, 2 finished (read when the sweep gives up, for the dump below)
      std::atomic<bool> stop{false};  // cancelled or given up: no further chunk is started
      std::size_t exited = 0;         // threads that have returned (guarded by mutex)
      std::mutex mutex, sharedSolid;  // sharedSolid: the kernel is not trusted with two threads evaluating against one solid
      std::condition_variable finished;
    };
    const auto job = std::make_shared<ChunkJob>();
    job->faces = faces;
    job->moving = moving;
    job->movingMesh = movingMesh;
    job->ownEngine = engine.makeThreadCopy();
    job->engine = job->ownEngine ? job->ownEngine.get() : &engine;
    job->dz = dz;
    job->sMin = sMin;
    job->toleranceMm = toleranceMm;
    job->chunkCount = (faces.size() + kChunk - 1) / kChunk;
    job->pieces.resize(job->chunkCount);
    job->chunkMs.assign(job->chunkCount, 0.0);
    job->errors.resize(job->chunkCount);
    job->claimed.assign(job->chunkCount, 0);
    job->state.reset(new std::atomic<int>[job->chunkCount]);
    for (std::size_t k = 0; k < job->chunkCount; ++k) job->state[k] = 0;
    // The cut of a range of faces: a prism for each, their union, cut against this thread's private copy of the moving body. `ownMoving` is that copy, made on first use.
    const auto cutRange = [](const std::shared_ptr<ChunkJob>& jobRef, SolidPtr& ownMoving, std::size_t begin, std::size_t end, bool mayShareTheSolid) -> SolidPtr {
      IMeshGeometryEngine& eng = *jobRef->engine;
      std::vector<SolidPtr> prisms;
      for (std::size_t i = begin; i < end; ++i) {
        const Face& f = jobRef->faces[i];
        const double length = (f.tMax - jobRef->sMin) + 1.0;
        prisms.push_back(eng.solidFromMesh(prismMesh(f.a, f.b, f.c, {0, 0, -jobRef->dz * length}), jobRef->toleranceMm, "Sweep prism"));
      }
      const SolidPtr swept = prisms.size() == 1 ? prisms[0] : eng.unionOf(prisms);
      if (!ownMoving) {  // one private copy of the moving body per worker, so no two threads evaluate against the same solid
        try {
          ownMoving = eng.solidFromMesh(jobRef->movingMesh, jobRef->toleranceMm, "Sweep moving copy");
          (void)ownMoving->volume();
        } catch (const CodedError&) {
          if (!mayShareTheSolid) throw;
          ownMoving = jobRef->moving;  // the exported mesh is not accepted as a solid again (it was rounded to float32): use the solid itself
        }
      }
      std::unique_lock<std::mutex> shared(jobRef->sharedSolid, std::defer_lock);
      if (ownMoving == jobRef->moving) shared.lock();  // one thread at a time on the one solid they would otherwise share
      SolidPtr cut = eng.intersect(ownMoving, swept);
      (void)cut->volume();  // the kernel evaluates lazily: force the work here, on this thread, not later on the caller's
      return cut;
    };
    const auto worker = [job, cutRange] {
      SolidPtr ownMoving;
      while (!job->stop.load()) {
        const std::size_t c = job->nextChunk.fetch_add(1);
        if (c >= job->chunkCount) break;
        job->state[c] = 1;
        const auto chunkStarted = std::chrono::steady_clock::now();
        SolidPtr result;
        std::exception_ptr error;
        try {
          unsigned long fault = 0;  // a hardware fault in the kernel on this thread becomes an error of this chunk, not the end of the process
          const bool ok = runGuarded([&] { result = cutRange(job, ownMoving, c * kChunk, std::min(job->faces.size(), (c + 1) * kChunk), true); }, &fault);
          if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while sweeping a chunk of faces");
        } catch (...) {
          error = std::current_exception();
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - chunkStarted).count();
        {
          // A chunk the sweep has already redone after its time limit is not written again: this thread is a latecomer whose result nobody reads.
          std::lock_guard<std::mutex> lock(job->mutex);
          if (!job->claimed[c]) {
            job->claimed[c] = 1;
            job->pieces[c] = result;
            job->errors[c] = error;
            job->chunkMs[c] = ms;
          }
        }
        {
          const std::uint64_t held = processPrivateBytes();
          std::uint64_t seen = job->peakPrivate.load();
          while (held > seen && !job->peakPrivate.compare_exchange_weak(seen, held)) {}
        }
        job->state[c] = 2;
        job->done.fetch_add(1);
      }
      {
        std::lock_guard<std::mutex> lock(job->mutex);
        ++job->exited;
      }
      job->finished.notify_all();
    };
    std::size_t workers = std::min<std::size_t>(job->chunkCount, std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 8));
    if (hooks.maxThreads > 0) workers = std::min<std::size_t>(workers, static_cast<std::size_t>(hooks.maxThreads));
    if (hooks.memoryLimitBytes != 0) {  // fewer threads when memory is short; the figure per thread is a rough allowance, not a measurement
      constexpr std::uint64_t kBytesPerSweepThread = 150ull << 20;
      const std::uint64_t held = processPrivateBytes();
      const std::uint64_t room = hooks.memoryLimitBytes > held ? hooks.memoryLimitBytes - held : 0;
      workers = std::min<std::size_t>(workers, static_cast<std::size_t>(std::max<std::uint64_t>(1, room / kBytesPerSweepThread)));
    }
    // Joins every thread on the way out, however that happens (also if starting one throws).
    struct Threads {
      std::shared_ptr<ChunkJob> job;
      std::vector<std::thread> running;
      ~Threads() {
        if (!running.empty()) job->stop = true;
        for (std::thread& t : running) t.join();
      }
    } threads{job, {}};
    threads.running.reserve(workers);
    // The limit of one sweep (and of its redo). CRAFT_SWEEP_TIMEOUT_MS overrides it for a measurement: with it below the time of a slow chunk, the redo of that chunk can be watched on a real plan.
    double sweepLimitMs = profile.sweepTimeoutMs;
    if (const char* limitText = std::getenv("CRAFT_SWEEP_TIMEOUT_MS"))
      if (const double v = std::atof(limitText); v > 0) sweepLimitMs = v;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(static_cast<long long>(sweepLimitMs * 1000));
    for (std::size_t w = 0; w < workers; ++w) threads.running.emplace_back(worker);
    {
      std::unique_lock<std::mutex> lock(job->mutex);
      while (!job->finished.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(50)), [&] { return job->exited >= workers; })) {
        if (jobStopCode(hooks)) job->stop = true;  // the chunks in flight finish (or run into the time limit), no new one starts
        if (std::chrono::steady_clock::now() < deadline) continue;
        job->stop = true;
        // For diagnosis: with CRAFT_SWEEP_STALL_DUMP=<folder>, each chunk that was running when the sweep gave up is written there (the moving body and the faces of the chunk), so the kernel call
        // that did not return can be run again on its own (tst_master_stall_replay reads the file). Nothing is written unless the variable is set.
        if (const char* dumpDir = std::getenv("CRAFT_SWEEP_STALL_DUMP")) {
          static std::atomic<int> dumpCounter{0};
          for (std::size_t c = 0; c < job->chunkCount; ++c) {
            if (job->state[c].load() != 1) continue;
            const std::string path = std::string(dumpDir) + "/stalled-" + std::to_string(dumpCounter.fetch_add(1)) + "-chunk" + std::to_string(c) + ".swpd";
            if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
              const std::size_t begin = c * kChunk, end = std::min(job->faces.size(), (c + 1) * kChunk);
              const std::uint64_t header[4] = {0x44505753ull, job->movingMesh.positions.size(), job->movingMesh.indices.size(), end - begin};
              const double numbers[3] = {job->dz, job->sMin, job->toleranceMm};
              std::fwrite(header, sizeof header, 1, f);
              std::fwrite(numbers, sizeof numbers, 1, f);
              std::fwrite(job->movingMesh.positions.data(), sizeof(double), job->movingMesh.positions.size(), f);
              std::fwrite(job->movingMesh.indices.data(), sizeof(std::uint32_t), job->movingMesh.indices.size(), f);
              for (std::size_t i = begin; i < end; ++i) {
                const Face& face = job->faces[i];
                const double row[10] = {face.a[0], face.a[1], face.a[2], face.b[0], face.b[1], face.b[2], face.c[0], face.c[1], face.c[2], face.tMax};
                std::fwrite(row, sizeof row, 1, f);
              }
              std::fclose(f);
            }
          }
        }
        for (std::thread& t : threads.running) t.detach();
        threads.running.clear();
        // A chunk that has run past the limit is usually not looping but slow: the union of its prisms has grown out of proportion (one chunk of the knife-edge lens took 53 s where its faces in groups of 32 take
        // 1.3 s, with the same volume). The chunks still running, and any not started, are cut again in small groups on fresh threads, within a limit of their own; only when that does not finish either is
        // the kernel taken to be looping. The thread that is given up keeps running; its result is never read (the claim above).
        const std::size_t group = static_cast<std::size_t>(std::max(1, profile.sweepRetryGroup));
        std::vector<std::size_t> pending;
        for (std::size_t c = 0; c < job->chunkCount; ++c)
          if (job->state[c].load() != 2) pending.push_back(c);
        bool redone = false;
        if (profile.sweepRetryGroup > 0 && !pending.empty() && !jobStopCode(hooks)) {
          lock.unlock();
          struct Task { std::size_t chunk, begin, end; };
          struct Redo {
            std::vector<Task> tasks;
            std::vector<SolidPtr> results;
            std::vector<std::exception_ptr> errors;
            std::atomic<std::size_t> next{0};
            std::atomic<bool> stop{false};
            std::size_t exited = 0;
            std::mutex mutex;
            std::condition_variable finished;
          };
          const auto redo = std::make_shared<Redo>();
          for (const std::size_t c : pending)
            for (std::size_t b = c * kChunk; b < std::min(job->faces.size(), (c + 1) * kChunk); b += group) redo->tasks.push_back({c, b, std::min({job->faces.size(), (c + 1) * kChunk, b + group})});
          redo->results.resize(redo->tasks.size());
          redo->errors.resize(redo->tasks.size());
          const std::size_t redoWorkers = std::min<std::size_t>(redo->tasks.size(), std::max<std::size_t>(1, workers));
          const auto redoWorker = [redo, job, cutRange] {
            SolidPtr ownMoving;
            while (!redo->stop.load()) {
              const std::size_t k = redo->next.fetch_add(1);
              if (k >= redo->tasks.size()) break;
              try {
                unsigned long fault = 0;
                const bool ok = runGuarded([&] { redo->results[k] = cutRange(job, ownMoving, redo->tasks[k].begin, redo->tasks[k].end, false); }, &fault);
                if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while sweeping a group of faces");
              } catch (...) {
                redo->errors[k] = std::current_exception();
              }
            }
            {
              std::lock_guard<std::mutex> lk(redo->mutex);
              ++redo->exited;
            }
            redo->finished.notify_all();
          };
          std::vector<std::thread> redoThreads;
          const auto redoStarted = std::chrono::steady_clock::now();
          for (std::size_t w = 0; w < redoWorkers; ++w) redoThreads.emplace_back(redoWorker);
          const auto redoDeadline = redoStarted + std::chrono::microseconds(static_cast<long long>(sweepLimitMs * 1000));
          bool finishedInTime = true;
          {
            std::unique_lock<std::mutex> lk(redo->mutex);
            while (!redo->finished.wait_until(lk, std::min(redoDeadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(50)), [&] { return redo->exited >= redoWorkers; })) {
              if (jobStopCode(hooks)) redo->stop = true;
              if (std::chrono::steady_clock::now() >= redoDeadline) {
                redo->stop = true;
                finishedInTime = false;
                break;
              }
            }
          }
          if (!finishedInTime) {
            for (std::thread& t : redoThreads) t.detach();
          } else {
            for (std::thread& t : redoThreads) t.join();
            throwIfCancelled(hooks);
            bool failed = false;
            for (const std::exception_ptr& e : redo->errors) failed = failed || static_cast<bool>(e);
            if (!failed) {
              const double redoMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - redoStarted).count();
              for (const std::size_t c : pending) {
                std::vector<SolidPtr> parts;
                for (std::size_t k = 0; k < redo->tasks.size(); ++k)
                  if (redo->tasks[k].chunk == c && redo->results[k] && !redo->results[k]->isEmpty()) parts.push_back(redo->results[k]);
                const SolidPtr combined = parts.empty() ? SolidPtr{} : (parts.size() == 1 ? parts[0] : engine.unionOf(parts));
                std::lock_guard<std::mutex> lk(job->mutex);
                if (!job->claimed[c]) {  // not finished by the first thread in the meantime
                  job->claimed[c] = 1;
                  job->pieces[c] = combined;
                  job->chunkMs[c] = redoMs;
                }
              }
              out.redoneChunks = static_cast<int>(pending.size());
              redone = true;
            }
          }
        }
        if (!redone) {
          out.kernelStalled = true;
          out.verification = MasterVerification::Unverified;
          out.note = "the geometry kernel did not finish this sweep within " + fmt(sweepLimitMs / 1000) + " s (" + std::to_string(job->done.load()) + " of " + std::to_string(job->chunkCount) +
                     " chunks of faces done)" + (profile.sweepRetryGroup > 0 ? ", nor the unfinished ones again in groups of " + std::to_string(group) + " faces" : std::string()) + "; it may be looping on degenerate geometry, so the release is not certified.";
          return out;
        }
        break;  // the pieces are all in: on to the account and the judgment
      }
    }
    throwIfCancelled(hooks);  // a stopped sweep is incomplete and must not be judged
    {  // the account of the work, from what the chunks recorded
      out.prisms = static_cast<int>(faces.size());
      out.chunks = static_cast<int>(job->chunkCount);
      out.workers = static_cast<int>(workers);
      out.intersections = out.chunks;
      for (std::size_t k = 0; k < job->chunkCount; ++k) {
        const std::size_t inChunk = std::min<std::size_t>(faces.size(), (k + 1) * kChunk) - k * kChunk;
        if (inChunk > 1) ++out.unions;
        out.imports += static_cast<int>(inChunk);
      }
      out.imports += out.workers;  // each thread's private copy of the moving body
      std::vector<double> ms = job->chunkMs;
      std::sort(ms.begin(), ms.end());
      if (!ms.empty()) {
        out.chunkMsMin = ms.front();
        out.chunkMsMedian = ms[ms.size() / 2];
        out.chunkMsMax = ms.back();
      }
      out.peakPrivateMiB = static_cast<double>(job->peakPrivate.load()) / 1048576.0;
    }
    std::vector<SolidPtr>& pieces = job->pieces;
    for (const std::exception_ptr& e : job->errors)
      if (e) std::rethrow_exception(e);
    std::vector<SolidPtr> nonEmpty;
    for (const SolidPtr& piece : pieces)
      if (piece && !piece->isEmpty()) nonEmpty.push_back(piece);
    if (nonEmpty.empty()) return out;
    if (nonEmpty.size() > 1) ++out.unions;
    const SolidPtr overlap = nonEmpty.size() == 1 ? nonEmpty[0] : engine.unionOf(nonEmpty);
    out.overlapMm3 = overlap->isEmpty() ? 0.0 : overlap->volume();
    if (out.overlapMm3 <= profile.clearVolumeMm3) return out;
    // An overlap that is only a film no thicker than the kernel's own resolution laid over a face (a peg standing in a pit of the same radius, a wall sliding
    // along a wall) is contact, not interference. A real hook or lip is a lump, and is judged by its own thickness however small its volume (isContactFilm).
    out.filmLimitMm = std::max(2 * toleranceMm, thinFilmMm);  // thinFilmMm: the declared thin-column tolerance of an adaptive seam
    if (isContactFilm(exportMesh(engine, overlap, "Sweep overlap"), out.overlapMm3, out.filmLimitMm)) {
      out.filmContactMm3 = out.overlapMm3;
      out.overlapMm3 = 0;
      return out;
    }
    const Bounds3 ob = overlap->bounds();
    // The opposing face closest to the motion direction is the likeliest culprit of a sliver-sized overlap: say where it is and how steep.
    const Face* flattest = &faces.front();
    for (const Face& f : faces) if (f.nd > flattest->nd) flattest = &f;
    char buf[420];
    std::snprintf(buf, sizeof buf, "swept overlap %.6g mm^3 near (%.3f, %.3f, %.3f) from %d opposing face(s); the most nearly parallel one has sin(angle) %.3g at (%.3f, %.3f, %.3f).", out.overlapMm3, 0.5 * (ob.min.x + ob.max.x),
                  0.5 * (ob.min.y + ob.max.y), 0.5 * (ob.min.z + ob.max.z), out.opposingFaces, flattest->nd, (flattest->a[0] + flattest->b[0] + flattest->c[0]) / 3, (flattest->a[1] + flattest->b[1] + flattest->c[1]) / 3, (flattest->a[2] + flattest->b[2] + flattest->c[2]) / 3);
    out.note = buf;
    out.verification = out.overlapMm3 >= profile.blockedVolumeMm3 ? MasterVerification::Blocked : MasterVerification::Unverified;
  } catch (const CodedError& error) {
    if (isJobStop(error)) throw;
    out.verification = MasterVerification::Unverified;
    out.note = std::string("the sweep could not be evaluated by the kernel: ") + error.what();
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& error) {
    out.verification = MasterVerification::Unverified;
    out.note = std::string("the sweep could not be evaluated by the kernel: ") + error.what();
  }
  return out;
}

/// verifySweepCore plus the account of what it left out. A face whose every edge is within twice the kernel tolerance cannot be held as a prism; the overlap it
/// could produce is a needle no thicker than twice the tolerance, which the contact rule already treats as contact, so leaving it out does not change what a sweep
/// certifies and it is only reported. (A first version downgraded any sweep that left out more than the clear volume to "not certified": that made ordinary curved
/// seams fail their first sweep and fall through to the expensive refinement pass, a 5 to 10 times slowdown on fixtures that had nothing to do with slivers.)
SweepOutcome verifySweep(IMeshGeometryEngine& engine, const SolidPtr& moving, const MeshPayload& movingMesh, double dz, const std::vector<const MeshPayload*>& obstacles,
                         const MasterProcessProfile& profile, double toleranceMm, double reachMm, const MasterMoldEngineHooks& hooks, double thinFilmMm) {
  const auto sweepStarted = std::chrono::steady_clock::now();
  SweepOutcome out = verifySweepCore(engine, moving, movingMesh, dz, obstacles, profile, toleranceMm, reachMm, hooks, thinFilmMm);
  out.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sweepStarted).count();
  if (out.skippedFaces == 0) return out;
  const std::string left = std::to_string(out.skippedFaces) + " opposing face(s) below the kernel's resolution left out (" + fmt(out.skippedAreaMm2) + " mm^2 in all; at most " + fmt(out.skippedBoundMm3) + " mm^3 of swept volume if every prism were filled)";
  out.note = out.note.empty() ? left : out.note + "; " + left;
  return out;
}

}  // namespace craft::planner

namespace craft {

using namespace planner;

bool isContactFilm(const MeshPayload& overlap, double volumeMm3, double maxThicknessMm) {
  const double area = meshArea(overlap);
  if (!(area > 0)) return true;  // no surface, no body
  if (!(2 * volumeMm3 / area <= maxThicknessMm)) return false;
  // ... and every body of the overlap on its own: a lump elsewhere must not be averaged away by a large film.
  const BodySplit bodies = splitBodies(overlap);
  std::vector<double> bodyArea(bodies.volume.size(), 0.0);
  for (std::size_t t = 0; t < overlap.triangleCount(); ++t) {
    V3 p[3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t vi = overlap.indices[3 * t + k];
      p[k] = {overlap.positions[3 * vi], overlap.positions[3 * vi + 1], overlap.positions[3 * vi + 2]};
    }
    bodyArea[bodies.bodyOfTriangle[t]] += 0.5 * norm(cross(sub(p[1], p[0]), sub(p[2], p[0])));
  }
  const double local = std::max(maxThicknessMm, kContactLumpFloorMm);
  for (std::size_t b = 0; b < bodyArea.size(); ++b)
    if (bodyArea[b] > 0 && 2 * std::fabs(bodies.volume[b]) / bodyArea[b] > local) return false;
  // The mean of a body can still hide a lump FUSED to a film (a hook standing on the sheet that the same body is mostly made of): the thickness is measured where it is, on the surface (step 075).
  const LumpMeasure lump = localLumpMeasure(overlap, local);
  // Thickness below the noise of the coordinates is not a thickness: two surfaces that coincide to a few micrometres (the rounding of a model far from the origin, or of a rotated one) make a sheet whose
  // inward rays leave it through its cracks and strike the far side of the part. Those lumps claim more volume than the whole overlap holds; a lump that is really there claims about three times its own.
  // A measurement that claims more than four times the body's volume is not believed, and the body is judged by its mean as before (it is then numeric epsilon, not a hook).
  const bool believed = lump.impliedVolumeMm3 <= 4 * std::fabs(volumeMm3);
  return !(believed && lump.areaMm2 > local * local);
}

LumpMeasure localLumpMeasure(const MeshPayload& mesh, double limitMm) {
  const std::size_t tc = mesh.triangleCount();
  if (tc == 0) return {};
  const TriangleTree<double> tree(mesh.positions.data(), mesh.indices.data(), tc);
  // Every triangle up to 40,000 of them (an overlap of a film is a few thousand); beyond that an even stride, each counted for the triangles it stands for.
  const std::size_t stride = std::max<std::size_t>(1, tc / 40000);
  Bounds3 box;
  box.min = {1e300, 1e300, 1e300};
  box.max = {-1e300, -1e300, -1e300};
  for (std::size_t v = 0; v < mesh.vertexCount(); ++v) {
    box.min = {std::min(box.min.x, mesh.positions[3 * v]), std::min(box.min.y, mesh.positions[3 * v + 1]), std::min(box.min.z, mesh.positions[3 * v + 2])};
    box.max = {std::max(box.max.x, mesh.positions[3 * v]), std::max(box.max.y, mesh.positions[3 * v + 1]), std::max(box.max.z, mesh.positions[3 * v + 2])};
  }
  const double extent = std::max({box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z, 1e-9});
  const double tMin = 1e-12 * extent;  // the triangle itself is skipped by its index; this only keeps a ray from counting the plane it starts on
  LumpMeasure measure;
  for (std::size_t t = 0; t < tc; t += stride) {
    V3 p[3];
    for (std::size_t k = 0; k < 3; ++k) {
      const std::size_t v = mesh.indices[3 * t + k];
      p[k] = {mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]};
    }
    const V3 c = cross(sub(p[1], p[0]), sub(p[2], p[0]));
    const double len = norm(c);
    if (!(len > 0)) continue;
    const V3 n = {c[0] / len, c[1] / len, c[2] / len};
    const std::array<double, 3> origin{(p[0][0] + p[1][0] + p[2][0]) / 3, (p[0][1] + p[1][1] + p[2][1]) / 3, (p[0][2] + p[1][2] + p[2][2]) / 3};
    // The thickness here is the shortest way through the body from this point, not the way along the normal: on the rim of a film the normal runs along the sheet for its whole length, and the sheet
    // is thin. So the normal and a cone of six rays leaning 40 degrees from it are cast, and the shortest hit is the thickness (a film's rim reads the film's thickness; a hook reads its own).
    V3 u = std::fabs(n[0]) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
    u = sub(u, {n[0] * dot(u, n), n[1] * dot(u, n), n[2] * dot(u, n)});
    const double un = norm(u);
    u = {u[0] / un, u[1] / un, u[2] / un};
    const V3 w = cross(n, u);
    double nearest = kInf;
    const auto cast = [&](const V3& d) {
      tree.rayCast(origin, {d[0], d[1], d[2]}, tMin, [&](std::uint32_t hitTriangle, double hit) {
        if (hitTriangle != static_cast<std::uint32_t>(t)) nearest = std::min(nearest, hit);
        return true;
      });
    };
    cast({-n[0], -n[1], -n[2]});
    if (std::fabs(n[2]) > 0.2) cast({0, 0, n[2] > 0 ? -1.0 : 1.0});  // and along the motion, into the body: a release is along z, and a sheet of coincident surfaces is thin there whatever its tilt
    constexpr double kLean = 0.6981317007977318;  // 40 degrees
    for (int k = 0; k < 6; ++k) {
      const double az = 1.0471975511965976 * k, ca = std::cos(az), sa = std::sin(az);
      const V3 side{ca * u[0] + sa * w[0], ca * u[1] + sa * w[1], ca * u[2] + sa * w[2]};
      cast({-std::cos(kLean) * n[0] + std::sin(kLean) * side[0], -std::cos(kLean) * n[1] + std::sin(kLean) * side[1], -std::cos(kLean) * n[2] + std::sin(kLean) * side[2]});
    }
    if (nearest < kInf && nearest > limitMm) {
      measure.areaMm2 += 0.5 * len * static_cast<double>(stride);
      measure.impliedVolumeMm3 += 0.25 * len * nearest * static_cast<double>(stride);  // a face of area a on a body of thickness t stands for a * t / 2 of its volume
    }
  }
  return measure;
}

}  // namespace craft
