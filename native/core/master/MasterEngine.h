#pragma once

// Master Mold engine entry point: the original model in, exactly two printable masters (with their two virtual working halves) or a structured
// failure out. There is one pipeline (master/MasterTwoPart); this header holds what its callers share: the progress stages, the cancellation
// hooks and the single function to call.

#include <array>
#include <chrono>
#include <cstdint>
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
  /// Most private memory the job's process may hold, 0 for no limit (meaningful where the job has its process to itself, as the geometry worker does).
  /// Checked where cancel is checked and before large grids; the planner then stops with `resource_limit/memory`. One kernel call can overshoot it.
  std::uint64_t memoryLimitBytes = 0;
  /// Most threads a release sweep may use, 0 for the planner's default.
  int maxThreads = 0;
};

/// Private bytes of this process now; 0 where it cannot be read.
std::uint64_t processPrivateBytes();

/// Why the job must stop now ("cancelled", "deadline", "memory"), or nullptr. `extraBytes` is memory about to be allocated.
const char* jobStopCode(const MasterMoldEngineHooks& hooks, std::uint64_t extraBytes = 0);

/// The one stop check of a job: throws CodedError with the code of jobStopCode. Call with the size of a large allocation before making it.
void throwIfCancelled(const MasterMoldEngineHooks& hooks, std::uint64_t extraBytes = 0);

/// True for the errors of throwIfCancelled: they end the job and must pass through every handler that turns errors into failed candidates. So must
/// std::bad_alloc: running out of memory says nothing about the geometry.
inline bool isJobStop(const CodedError& error) { return error.code() == "cancelled" || error.code() == "deadline" || error.code() == "memory"; }

/// `seed` must already carry WORLD-space positions (worldMeshFromSnapshot). Throws CodedError("cancelled", ...) when `hooks.cancel` is set.
MasterMoldOutcome runMasterMoldEngine(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks = {});

}  // namespace craft
