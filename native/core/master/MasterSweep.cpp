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
    // The faces go in chunks of 256 prisms; each chunk is unioned and cut against the moving body on its own (moving ∩ (∪ chunks) = ∪ (moving ∩ chunk)), so the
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
    const auto worker = [job] {
      IMeshGeometryEngine& eng = *job->engine;
      SolidPtr ownMoving;
      while (!job->stop.load()) {
        const std::size_t c = job->nextChunk.fetch_add(1);
        if (c >= job->chunkCount) break;
        const auto chunkStarted = std::chrono::steady_clock::now();
        try {
          unsigned long fault = 0;  // a hardware fault in the kernel on this thread becomes an error of this chunk, not the end of the process
          const bool ok = runGuarded([&] {
            std::vector<SolidPtr> prisms;
            const std::size_t end = std::min(job->faces.size(), (c + 1) * kChunk);
            for (std::size_t i = c * kChunk; i < end; ++i) {
              const Face& f = job->faces[i];
              const double length = (f.tMax - job->sMin) + 1.0;
              prisms.push_back(eng.solidFromMesh(prismMesh(f.a, f.b, f.c, {0, 0, -job->dz * length}), job->toleranceMm, "Sweep prism"));
            }
            const SolidPtr swept = prisms.size() == 1 ? prisms[0] : eng.unionOf(prisms);
            if (!ownMoving) {  // one private copy of the moving body per worker, so no two threads evaluate against the same solid
              try {
                ownMoving = eng.solidFromMesh(job->movingMesh, job->toleranceMm, "Sweep moving copy");
                (void)ownMoving->volume();
              } catch (const CodedError&) {
                ownMoving = job->moving;  // the exported mesh is not accepted as a solid again (it was rounded to float32): use the solid itself
              }
            }
            std::unique_lock<std::mutex> shared(job->sharedSolid, std::defer_lock);
            if (ownMoving == job->moving) shared.lock();  // one thread at a time on the one solid they would otherwise share
            job->pieces[c] = eng.intersect(ownMoving, swept);
            (void)job->pieces[c]->volume();  // the kernel evaluates lazily: force the work here, on this thread, not later on the caller's
          }, &fault);
          if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while sweeping a chunk of faces");
        } catch (...) {
          job->errors[c] = std::current_exception();
        }
        job->chunkMs[c] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - chunkStarted).count();
        {
          const std::uint64_t held = processPrivateBytes();
          std::uint64_t seen = job->peakPrivate.load();
          while (held > seen && !job->peakPrivate.compare_exchange_weak(seen, held)) {}
        }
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
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(static_cast<long long>(profile.sweepTimeoutMs * 1000));
    for (std::size_t w = 0; w < workers; ++w) threads.running.emplace_back(worker);
    {
      std::unique_lock<std::mutex> lock(job->mutex);
      while (!job->finished.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(50)), [&] { return job->exited >= workers; })) {
        if (jobStopCode(hooks)) job->stop = true;  // the chunks in flight finish (or run into the time limit), no new one starts
        if (std::chrono::steady_clock::now() < deadline) continue;
        job->stop = true;
        for (std::thread& t : threads.running) t.detach();
        threads.running.clear();
        out.kernelStalled = true;
        out.verification = MasterVerification::Unverified;
        out.note = "the geometry kernel did not finish this sweep within " + fmt(profile.sweepTimeoutMs / 1000) + " s (" + std::to_string(job->done.load()) + " of " + std::to_string(job->chunkCount) +
                   " chunks of faces done); it may be looping on degenerate geometry, so the release is not certified.";
        return out;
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
  return true;
}

}  // namespace craft
