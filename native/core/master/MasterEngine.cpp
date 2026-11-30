#include "master/MasterEngine.h"

#include "master/MasterTwoPart.h"

#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#endif

namespace craft {

std::uint64_t processPrivateBytes() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX counters{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters)) return counters.PrivateUsage;
#endif
  return 0;
}

const char* jobStopCode(const MasterMoldEngineHooks& hooks, std::uint64_t extraBytes) {
  if (hooks.cancel.isCancelled()) return "cancelled";
  if (hooks.deadline && std::chrono::steady_clock::now() >= *hooks.deadline) return "deadline";
  if (hooks.memoryLimitBytes != 0) {
    const std::uint64_t held = processPrivateBytes();
    if (held >= hooks.memoryLimitBytes || extraBytes > hooks.memoryLimitBytes - held) return "memory";
  }
  return nullptr;
}

void throwIfCancelled(const MasterMoldEngineHooks& hooks, std::uint64_t extraBytes) {
  const char* code = jobStopCode(hooks, extraBytes);
  if (!code) return;
  const std::string why = std::string(code) == "cancelled" ? "Master Mold generation was cancelled."
                          : std::string(code) == "deadline" ? "the time budget of the Master Mold generation is spent."
                                                            : "the memory budget of the Master Mold generation is spent.";
  throw CodedError(code, why);
}

MasterMoldOutcome runMasterMoldEngine(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks) {
  return planTwoPartMasters(engine, seed, seed.processProfile, hooks);
}

}  // namespace craft
