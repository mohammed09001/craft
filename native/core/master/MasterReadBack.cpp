#include "master/MasterReadBack.h"

#include <algorithm>
#include <atomic>
#include <cmath>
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
std::vector<double> readBackOverlapVolumes(IMeshGeometryEngine& engine, const std::vector<ReadBackOverlap>& pairs, double toleranceMm, const MasterMoldEngineHooks& hooks, std::vector<std::exception_ptr>& errors) {
  const std::size_t count = pairs.size();
  std::vector<double> volumes(count, 0.0);
  errors.assign(count, nullptr);
  std::atomic<std::size_t> next{0}, endsAt{count};  // endsAt: the first pair that refuses or fails; none after it is started
  const auto work = [&](IMeshGeometryEngine& eng) {
    for (std::size_t k = next.fetch_add(1); k < count && k <= endsAt.load(); k = next.fetch_add(1)) {
      try {
        throwIfCancelled(hooks);
        unsigned long fault = 0;  // a hardware fault in the kernel on this thread is an error of this pair, not the end of the process
        const bool ok = runGuarded([&] {
          const SolidPtr a = eng.solidFromMesh(*pairs[k].a, toleranceMm, pairs[k].aLabel);
          const SolidPtr b = eng.solidFromMesh(*pairs[k].b, toleranceMm, pairs[k].bLabel);
          const SolidPtr both = eng.intersect(a, b);
          volumes[k] = both->isEmpty() ? 0.0 : both->volume();  // the kernel evaluates lazily: the work is done here, on this thread
        }, &fault);
        if (!ok) throw CodedError("kernel_fault", "the geometry kernel faulted while reading the exported meshes back");
        if (volumes[k] < pairs[k].refusesAtMm3) continue;
      } catch (...) {
        errors[k] = std::current_exception();
      }
      std::size_t seen = endsAt.load();
      while (k < seen && !endsAt.compare_exchange_weak(seen, k)) {}
    }
  };
  std::size_t threads = std::min<std::size_t>(count, std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 3));
  if (hooks.maxThreads > 0) threads = std::min<std::size_t>(threads, static_cast<std::size_t>(hooks.maxThreads));
  if (hooks.memoryLimitBytes != 0) {  // a pair holds a few solids and a Boolean of them: a rough allowance, not a measurement
    constexpr std::uint64_t kBytesPerReadBackThread = 150ull << 20;
    const std::uint64_t held = processPrivateBytes();
    const std::uint64_t room = hooks.memoryLimitBytes > held ? hooks.memoryLimitBytes - held : 0;
    threads = std::min<std::size_t>(threads, static_cast<std::size_t>(std::max<std::uint64_t>(1, room / kBytesPerReadBackThread)));
  }
  std::vector<std::unique_ptr<IMeshGeometryEngine>> own;
  for (std::size_t t = 1; t < threads; ++t) {
    std::unique_ptr<IMeshGeometryEngine> copy = engine.makeThreadCopy();
    if (!copy) break;
    own.push_back(std::move(copy));
  }
  {
    std::vector<std::jthread> helpers;
    for (std::unique_ptr<IMeshGeometryEngine>& copy : own) helpers.emplace_back(work, std::ref(*copy));
    work(engine);  // the caller's thread takes pairs too, on the caller's engine
  }
  return volumes;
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
