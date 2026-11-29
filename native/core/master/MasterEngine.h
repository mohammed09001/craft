#pragma once

// Master Mold engine entry point: the original model in, exactly two printable masters (with their two virtual working halves) or a structured
// failure out. There is one pipeline (master/MasterTwoPart); this header holds what its callers share: the progress stages, the cancellation
// hooks and the single function to call.

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <string>

#include "IMeshGeometryEngine.h"
#include "contracts/Operation.h"
#include "master/MasterContract.h"
#include "master/MasterPlanning.h"

namespace craft {

inline constexpr std::array<const char*, 7> kMasterProgressStages = {
    "analyzing_geometry", "searching_release_axes", "choosing_seam", "building_working_halves", "inverting_masters", "verifying_release", "finalizing"};

struct MasterMoldProgressStage {
  std::string stage;
  int stageIndex = 0;
  int stageCount = 7;
  std::optional<std::string> detail;
  double elapsedMs = 0;
};

struct MasterMoldEngineHooks {
  std::function<void(const MasterMoldProgressStage&)> onStage;
  CancellationToken cancel;
  /// When the job's time budget ends. The planner stops with `resource_limit/deadline` at its next check; a kernel call in progress runs to its end first.
  std::optional<std::chrono::steady_clock::time_point> deadline;
};

/// The one stop check of a job: throws CodedError("cancelled") on a cancel, CodedError("deadline") once the budget is spent.
inline void throwIfCancelled(const MasterMoldEngineHooks& hooks) {
  if (hooks.cancel.isCancelled()) throw CodedError("cancelled", "Master Mold generation was cancelled.");
  if (hooks.deadline && std::chrono::steady_clock::now() >= *hooks.deadline) throw CodedError("deadline", "the time budget of the Master Mold generation is spent.");
}

/// True for the errors of throwIfCancelled: they end the job and must pass through every handler that turns errors into failed candidates.
inline bool isJobStop(const CodedError& error) { return error.code() == "cancelled" || error.code() == "deadline"; }

/// `seed` must already carry WORLD-space positions (worldMeshFromSnapshot). Throws CodedError("cancelled", ...) when `hooks.cancel` is set.
MasterMoldOutcome runMasterMoldEngine(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks = {});

}  // namespace craft
