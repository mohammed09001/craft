#include "master/MasterReadBack.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <cstdint>
#include <mutex>
#include <thread>

#include "master/MasterGuard.h"
#include "master/MasterTolerances.h"

namespace craft::planner {

std::vector<ReadBackOverlap> readBackOverlaps(const MeshPayload halves[2], const MeshPayload masters[2], const MeshPayload& product, const MeshPayload castInMasterFrame[2], const double allowedCastMm3[2]) {
  return {{&halves[0], &product, "Working half read back", "Product read back", kExportedHalfOverlapMm3},
          {&masters[0], &castInMasterFrame[0], "Master read back", "Cast half read back", allowedCastMm3[0]},
          {&halves[1], &product, "Working half read back", "Product read back", kExportedHalfOverlapMm3},
          {&masters[1], &castInMasterFrame[1], "Master read back", "Cast half read back", allowedCastMm3[1]},
          {&halves[0], &halves[1], "Working half read back", "Working half read back", kExportedHalfOverlapMm3}};
}

/// The volume of the overlap of each pair, in order, with the first thing that went wrong in each (an exception: a mesh that is not a solid, a cancel, a kernel fault).
///
/// The pairs are independent, and each costs the kernel a Boolean of surfaces that touch (0.1 to 0.65 s each on a plan of 15,000 triangles: the half of a plan that this stage was). Each is built from the
/// meshes alone, by whichever thread takes it, on that thread's own copy of the engine, so that no solid is shared between threads (the rule the sweeps follow); up to three at once (six sweeps at
/// once crashed the kernel, unexplained), fewer where the job caps its threads or memory is short, one on the caller's own engine where the adapter cannot make a copy. A pair that refuses the plan, or
/// fails, ends the pairs after it that have not started: the answer is read in order, so they could not change it. The volumes are the ones the pairs would have had one after the other.
std::vector<double> readBackOverlapVolumes(IMeshGeometryEngine& engine, const std::vector<ReadBackOverlap>& pairs, double toleranceMm, const MasterMoldEngineHooks& hooks, std::vector<std::exception_ptr>& errors,
                                           double stallTimeoutMs, bool* stalled) {
  const std::size_t count = pairs.size();
  if (stalled) *stalled = false;
  // Everything the threads touch is owned jointly with them, as in the sweeps (step 078): a kernel call cannot be interrupted, and one that loops on degenerate geometry has been seen. When a pair has
  // been in the kernel for `stallTimeoutMs` the threads are given up (detached) and the caller is told, and they must not read the caller's meshes or hooks after the caller has gone on: so the meshes
  // are copied into the job and the hooks reduced to what the threads read (the cancel token, the deadline and the memory limit; not the stage callback, which belongs to the caller).
  struct Job {
    struct Pair {
      std::size_t a = 0, b = 0;
      std::string aLabel, bLabel;
    };
    std::vector<MeshPayload> meshes;
    std::vector<Pair> pairs;
    double toleranceMm = 0;
    MasterMoldEngineHooks hooks;
    std::vector<double> volumes;
    std::vector<std::exception_ptr> errors;
    std::atomic<std::size_t> next{0}, endsAt{0};  // endsAt: the first pair that refuses or fails; none after it is started
    std::atomic<bool> stop{false};
    std::vector<std::atomic<long long>> startedAt;  // for each thread: when its pair began (steady clock, ns), 0 when it has none
    std::vector<double> refusesAt;
    std::vector<std::unique_ptr<IMeshGeometryEngine>> engines;
    std::size_t exited = 0;
    std::mutex mutex;
    std::condition_variable finished;
  };
  const auto job = std::make_shared<Job>();
  {
    std::vector<const MeshPayload*> distinct;
    const auto indexOf = [&](const MeshPayload* m) {
      for (std::size_t k = 0; k < distinct.size(); ++k)
        if (distinct[k] == m) return k;
      distinct.push_back(m);
      return distinct.size() - 1;
    };
    for (const ReadBackOverlap& p : pairs) job->pairs.push_back({indexOf(p.a), indexOf(p.b), p.aLabel, p.bLabel});
    for (const MeshPayload* m : distinct) job->meshes.push_back(*m);
    for (const ReadBackOverlap& p : pairs) job->refusesAt.push_back(p.refusesAtMm3);
  }
  job->toleranceMm = toleranceMm;
  job->hooks.cancel = hooks.cancel;
  job->hooks.deadline = hooks.deadline;
  job->hooks.memoryLimitBytes = hooks.memoryLimitBytes;
  job->hooks.maxThreads = hooks.maxThreads;
  job->volumes.assign(count, 0.0);
  job->errors.assign(count, nullptr);
  job->endsAt = count;

  std::size_t threads = std::min<std::size_t>(count, std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 3));
  if (hooks.maxThreads > 0) threads = std::min<std::size_t>(threads, static_cast<std::size_t>(hooks.maxThreads));
  if (hooks.memoryLimitBytes != 0) {  // a pair holds a few solids and a Boolean of them: a rough allowance, not a measurement
    constexpr std::uint64_t kBytesPerReadBackThread = 150ull << 20;
    const std::uint64_t held = processPrivateBytes();
    const std::uint64_t room = hooks.memoryLimitBytes > held ? hooks.memoryLimitBytes - held : 0;
    threads = std::min<std::size_t>(threads, static_cast<std::size_t>(std::max<std::uint64_t>(1, room / kBytesPerReadBackThread)));
  }
  threads = std::max<std::size_t>(threads, 1);
  // Each thread has an engine of its own; where the adapter cannot make a copy there is one thread, on the caller's engine (an engine that then stays with a thread given up on).
  std::vector<IMeshGeometryEngine*> engines;
  for (std::size_t t = 0; t < threads; ++t) {
    std::unique_ptr<IMeshGeometryEngine> copy = engine.makeThreadCopy();
    if (!copy) break;
    engines.push_back(copy.get());
    job->engines.push_back(std::move(copy));
  }
  if (engines.empty()) engines.push_back(&engine);
  threads = engines.size();
  job->startedAt = std::vector<std::atomic<long long>>(threads);
  for (std::atomic<long long>& a : job->startedAt) a = 0;

  const auto work = [job, count](IMeshGeometryEngine* eng, std::size_t slot) {
    for (std::size_t k = job->next.fetch_add(1); k < count && k <= job->endsAt.load() && !job->stop.load(); k = job->next.fetch_add(1)) {
      job->startedAt[slot] = std::chrono::steady_clock::now().time_since_epoch().count();
      try {
        throwIfCancelled(job->hooks);
        unsigned long fault = 0;  // a hardware fault in the kernel on this thread is an error of this pair, not the end of the process
        const bool ok = runGuarded([&] {
          const SolidPtr a = eng->solidFromMesh(job->meshes[job->pairs[k].a], job->toleranceMm, job->pairs[k].aLabel);
          const SolidPtr b = eng->solidFromMesh(job->meshes[job->pairs[k].b], job->toleranceMm, job->pairs[k].bLabel);
          const SolidPtr both = eng->intersect(a, b);
          job->volumes[k] = both->isEmpty() ? 0.0 : both->volume();  // the kernel evaluates lazily: the work is done here, on this thread
        }, &fault);
        if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while reading the exported meshes back");
        if (job->volumes[k] < job->refusesAt[k]) {
          job->startedAt[slot] = 0;
          continue;
        }
      } catch (...) {
        job->errors[k] = std::current_exception();
      }
      job->startedAt[slot] = 0;
      std::size_t seen = job->endsAt.load();
      while (k < seen && !job->endsAt.compare_exchange_weak(seen, k)) {}
    }
    job->startedAt[slot] = 0;
    {
      std::lock_guard<std::mutex> lock(job->mutex);
      ++job->exited;
    }
    job->finished.notify_all();
  };
  std::vector<std::thread> running;
  running.reserve(threads);
  for (std::size_t t = 0; t < threads; ++t) running.emplace_back(work, engines[t], t);
  bool gaveUp = false;
  {
    std::unique_lock<std::mutex> lock(job->mutex);
    while (!job->finished.wait_for(lock, std::chrono::milliseconds(25), [&] { return job->exited >= threads; })) {
      if (jobStopCode(hooks)) job->stop = true;  // the pairs in flight finish, no new one starts
      if (stallTimeoutMs > 0) {
        const long long now = std::chrono::steady_clock::now().time_since_epoch().count();
        for (const std::atomic<long long>& started : job->startedAt) {
          const long long at = started.load();
          if (at != 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::duration(now - at)).count() > stallTimeoutMs) gaveUp = true;
        }
        if (gaveUp) break;
      }
    }
  }
  if (gaveUp) {
    job->stop = true;
    for (std::thread& t : running) t.detach();
    if (stalled) *stalled = true;
  } else {
    for (std::thread& t : running) t.join();
  }
  std::lock_guard<std::mutex> lock(job->mutex);
  errors = job->errors;
  return job->volumes;
}

std::optional<ReadBackRefusal> judgeReadBack(const std::vector<ReadBackOverlap>& pairs, const std::vector<double>& volumes, const std::vector<std::exception_ptr>& errors, const std::string halfNames[2],
                                             const std::string masterNames[2]) {
  for (std::size_t k = 0; k < pairs.size(); ++k) {
    if (errors[k]) std::rethrow_exception(errors[k]);
    if (volumes[k] < pairs[k].refusesAtMm3) continue;
    const std::size_t i = k / 2;  // for k = 0..3: the half or master it is about
    if (k == 0 || k == 2) return ReadBackRefusal{MasterReleaseStage::WorkingMoldAssembly, halfNames[i] + " as exported overlaps the product by " + fmt(volumes[k]) + " mm^3."};
    if (k == 1 || k == 3)
      return ReadBackRefusal{MasterReleaseStage::MasterToWorkingMold, "the cast " + halfNames[i] + " overlaps " + masterNames[i] + " as exported by " + fmt(volumes[k]) + " mm^3 (at most " + fmt(pairs[k].refusesAtMm3) + ")."};
    return ReadBackRefusal{MasterReleaseStage::WorkingMoldAssembly, "the two working halves as exported overlap by " + fmt(volumes[k]) + " mm^3."};
  }
  return std::nullopt;
}

}  // namespace craft::planner
