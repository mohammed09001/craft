#include "master/MasterTwoPart.h"
#include "master/MasterSideCore.h"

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
#include "master/MasterAxisSearch.h"
#include "master/MasterConstruction.h"
#include "master/MasterPreparation.h"
#include "master/MasterSeamField.h"
#include "master/MasterContext.h"
#include "master/MasterPourOrientation.h"
#include "master/MasterPrintability.h"
#include "master/PlannerCommon.h"

namespace craft {

using namespace planner;

static MasterMoldOutcome planWithinBudget(IMeshGeometryEngine& engine, const MasterSeedSnapshot& inputSeed, const MasterProcessProfile& profile, const MasterMoldEngineHooks& hooks) {
  const auto started = std::chrono::steady_clock::now();
  const auto elapsed = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); };
  // CRAFT_MASTER_TRACE: stage by stage with the elapsed time, to see where a plan spends its time. "1" writes to stderr, anything else is a file to append to
  // (the application plans in a worker process whose stderr is not the caller's).
  const char* traceEnv = std::getenv("CRAFT_MASTER_TRACE");
  FILE* traceOut = !traceEnv ? nullptr : std::string(traceEnv) == "1" ? stderr : std::fopen(traceEnv, "a");
  const bool traceStages = traceOut != nullptr;
  struct TraceClose {
    FILE* f;
    ~TraceClose() {
      if (f && f != stderr) std::fclose(f);
    }
  } traceClose{traceOut};
  const auto emit = [&](const char* stage, const std::string& detail) {
    if (traceStages) {
      std::fprintf(traceOut, "[%8.0f ms] %s %s\n", elapsed(), stage, detail.c_str());
      std::fflush(traceOut);
    }
    if (!hooks.onStage) return;
    int index = 0;
    for (std::size_t i = 0; i < kMasterProgressStages.size(); ++i)
      if (std::string(kMasterProgressStages[i]) == stage) index = static_cast<int>(i);
    hooks.onStage({stage, index, 7, detail, elapsed()});
  };

  throwIfCancelled(hooks);
  emit("analyzing_geometry", "checking the source mesh");
  std::string repairNote, repairRefusal;  // what was repaired (carried into the plan as a warning) and why a repair was refused
  std::vector<std::string> searchLog;  // what the search explored, kept on the plan or on the failure
  struct LogDump {  // with CRAFT_MASTER_TRACE the whole search log is written to the trace however the plan ends
    const std::vector<std::string>& lines;
    FILE* out;
    ~LogDump() {
      if (!out) return;
      for (const std::string& l : lines) std::fprintf(out, "  log: %s\n", l.c_str());
      std::fflush(out);
    }
  } logDump{searchLog, traceOut};
  // The job's own deadline, when it has one: time left, and whether a new phase may start. A phase that builds and verifies needs time to finish, so none starts in the last
  // `validationReserveMs` of the budget (and none after `refinementStartLimitMs`, a limit of this planner, plus `extraAfterLimitMs` where that phase is cheap).
  const auto remainingMs = [&]() -> double {
    if (!hooks.deadline) return std::numeric_limits<double>::infinity();
    return std::chrono::duration<double, std::milli>(*hooks.deadline - std::chrono::steady_clock::now()).count();
  };
  // Whether a phase may start. A phase held back because the job's own budget has less than the reserve left is remembered: if the search then ends with nothing built, the failure is the budget's
  // (`resource_limit/deadline`, as when the deadline passes), not a search that ran out (`no_feasible_plan`).
  bool heldBackByBudget = false;
  const auto canStart = [&](double extraAfterLimitMs = 0) {
    if (remainingMs() < profile.validationReserveMs) {
      heldBackByBudget = true;
      return false;
    }
    return elapsed() < profile.refinementStartLimitMs + extraAfterLimitMs;
  };
  // What the search did, phase by phase, counted as it goes and written to the log with the outcome. Counts only: the log is compared run to run and between processes, and times are in the trace.
  int scheduleFlatBuilt = 0, scheduleFlatSkipped = 0, scheduleFlatRefusedEarly = 0;
  int curvedConstructed = 0, curvedAxes = 0, curvedRefinements = 0;
  const auto scheduleLine = [&] {
    std::string line = "schedule: flat construction " + std::to_string(scheduleFlatBuilt) + " built (at most " + std::to_string(profile.maxConstructedCandidates) + ")";
    if (scheduleFlatRefusedEarly > 0) line += ", " + std::to_string(scheduleFlatRefusedEarly) + " refused before anything was cut (not counted against the cap)";
    if (scheduleFlatSkipped > 0) line += ", " + std::to_string(scheduleFlatSkipped) + " skipped as equivalent to a refused one";
    line += "; curved search " + std::to_string(curvedAxes) + " axes tried, " + std::to_string(curvedRefinements) + " refined, " + std::to_string(curvedConstructed) + " built";
    if (hooks.deadline) line += "; the last " + fmt(profile.validationReserveMs / 1000) + " s of the job's budget are kept from any new phase for building and verifying";
    return line;
  };
  std::shared_ptr<const PlanningContext> plannedContext;  // set once the planned mesh is known
  const auto noted = [&](MasterMoldOutcome o) {
    searchLog.push_back(scheduleLine());
    // How each master could be poured, on its own (step 054): the orientations in which the working half has no undercut, and how tall the master would stand. Analysis for the log; the masters
    // are poured along each half's own release direction, which the sweeps of the build verified.
    // And what the finished masters are as things to print (step 066): the documented criteria measured on the meshes themselves. A criterion that is not met is a warning on the plan.
    if (o.plan) {
      for (const MasterTool& tool : o.plan->masters) {
        const PrintabilityReport report = checkPrintability(tool, inputSeed.printerBuildVolume);
        searchLog.push_back("printability, " + tool.name + ": " + report.summary());
        for (const PrintCriterion& c : report.criteria)
          if (!c.met) o.plan->warnings.push_back(tool.name + ": the printability criterion '" + c.name + "' is not met on the finished mesh (" + std::to_string(c.measured) + " against " + std::to_string(c.limit) + (c.note.empty() ? "" : "; " + c.note) + ").");
      }
    }
    if (o.plan) {
      try {
        for (const VirtualWorkingHalf& half : o.plan->halves)
          if (half.mesh.triangleCount() <= 150000) searchLog.push_back(describePourOptions(half.name, analyzePourOptions(half.mesh, half.releaseDirection, 120, profile.thinColumnToleranceMm, hooks)));
      } catch (const CodedError& error) {
        if (isJobStop(error)) throw;
      }
    }
    if (o.plan) o.plan->searchLog = searchLog;
    if (o.plan) {
      // The thin features of the mesh as it was given: where it was planned as it was given they are the context's, already found (or found once here for good), and no second copy of the mesh is made for them.
      const ThinFeatures thin = plannedContext && !plannedContext->repaired() ? plannedContext->thinFeatures() : findThinFeatures(payloadOf(inputSeed), kThinFeatureLimitMm);
      if (thin.walls > 0)
        o.plan->warnings.push_back("The product has walls thinner than " + fmt(kThinFeatureLimitMm) + " mm (as thin as " + fmt(thin.thinnestWallMm) + " mm where sampled): the matching features of the printed masters will be fragile.");
      if (thin.gaps > 0)
        o.plan->warnings.push_back("The product has gaps narrower than " + fmt(kThinFeatureLimitMm) + " mm (as narrow as " + fmt(thin.narrowestGapMm) + " mm where sampled): the mold material will have thin fins there that can break.");
    }
    if (!repairNote.empty() && o.plan) o.plan->warnings.insert(o.plan->warnings.begin(), repairNote);
    return o;
  };
  // The mesh the job plans: the one it was given until a repair makes another, which `repairedSeed` then holds. No copy of the mesh is made when no repair is needed (step 018).
  std::optional<MasterSeedSnapshot> repairedSeed;
  const MasterSeedSnapshot* cur = &inputSeed;
  MeshPreflightResult preflight = runMeshPreflight(cur->sourceMesh.positions, cur->sourceMesh.indices);
  // Defects whose repair changes no point of the shape (a face listed twice, a few faces turned inward) are repaired on this private copy first.
  if (std::any_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.code == "duplicate_face" || i.code == "inconsistent_winding"; })) {
    if (const auto fix = repairUnambiguousDefects(cur->sourceMesh.positions, cur->sourceMesh.indices)) {
      MasterSeedSnapshot repaired = *cur;
      repaired.sourceMesh.indices = fix->indices;
      const MeshPreflightResult again = runMeshPreflight(repaired.sourceMesh.positions, repaired.sourceMesh.indices);
      const bool clean = std::none_of(again.issues.begin(), again.issues.end(), [](const MeshPreflightIssue& i) {
        return i.code == "duplicate_face" || i.code == "inconsistent_winding" || (i.severity == "error" && i.code != "self_intersection");
      });
      if (clean) {
        repairNote = "The source mesh was repaired without moving any point: " + std::to_string(fix->duplicatesRemoved) + " duplicate face(s) removed, " + std::to_string(fix->facesReversed) +
                     " face(s) turned inward (" + fmt(fix->reversedAreaMm2) + " mm^2) reversed.";
        repairedSeed = std::move(repaired);
        cur = &*repairedSeed;
        preflight = again;
      }
    }
  }
  if (preflight.status == "invalid-for-master-mold") {
    // Overlapping bodies (and the non-manifold edges where they touch) are the only errors that can be repaired here; every other error (open surface, flipped faces, ...) stays a failure.
    const bool onlySelfIntersection = std::all_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.severity != "error" || i.code == "self_intersection" || i.code == "non_manifold_edge"; });
    if (onlySelfIntersection) {
      // The rebuild's lattice comes from the error budget and the thinnest feature (chooseRepairLattice), and its cells are counted before any work. A second, finer lattice is tried
      // only if the first misses the budget by less than twice (a BUDGET HEURISTIC, measured on one body: a surface that crosses itself so that every pitch misses by more than that took
      // 25 to 45 s an attempt to be refused); a third only if the two deviations, taken as a straight line in the cell edge, reach the budget at the finest edge the cell cap allows (an
      // ESTIMATE from two samples of a sampled deviation, not a bound).
      const Bounds3 sourceBounds = boundsOfPositions(cur->sourceMesh.positions, cur->sourceMesh.positions.size() / 3);
      const double budget = std::max(profile.repairBudgetFloorMm, profile.repairBudgetShareOfLongestSide * std::max({sourceBounds.max.x - sourceBounds.min.x, sourceBounds.max.y - sourceBounds.min.y, sourceBounds.max.z - sourceBounds.min.z}));
      const double finestEdge = chooseRepairLattice(sourceBounds, 0, 0).edgeMm;  // the finest the cell cap allows
      double edge1 = 0, deviation1 = 0, edge2 = 0, deviation2 = 0;
      int lattices = 0;
      for (int attempt = 0; attempt < 4 && preflight.status == "invalid-for-master-mold"; ++attempt) {
        throwIfCancelled(hooks);
        double edge = 0;
        std::string latticeNote;
        if (attempt > 0) {
          if (lattices == 0) {
            const RepairLattice first = chooseRepairLattice(sourceBounds, budget, findThinFeatures(payloadOf(*cur), kThinFeatureLimitMm).thinnestWallMm);
            edge = first.edgeMm;
            latticeNote = first.note;
            if (!first.meetsBudget) repairRefusal = "the lattice that the error budget and the thinnest feature ask for needs more cells than the cap allows, so the rebuild is made at the finest the cap allows";
          } else {
            edge = lattices == 1 ? std::max(finestEdge, 0.7 * edge1) : finestEdge;
            if (!(edge < 0.99 * (lattices == 1 ? edge1 : edge2))) {
              repairRefusal += (repairRefusal.empty() ? "" : "; ") + std::string("no finer lattice is affordable (") + fmt(latticeCells(sourceBounds, finestEdge)) + " cells at " + fmt(finestEdge) + " mm is the cap)";
              break;
            }
            latticeNote = "cell edge " + fmt(edge) + " mm, " + fmt(latticeCells(sourceBounds, edge)) + " cells";
          }
          searchLog.push_back("surface rebuild lattice: " + latticeNote);
        }
        emit("analyzing_geometry", attempt == 0 ? "merging overlapping bodies of the source mesh" : "rebuilding the self-intersecting surface of the source mesh");
        std::optional<MasterSeedSnapshot> repaired = attempt == 0 ? mergeOverlappingBodies(engine, *cur) : remeshSkin(engine, *cur, hooks, edge);
        if (!repaired) continue;
        const MeshPreflightResult again = runMeshPreflight(repaired->sourceMesh.positions, repaired->sourceMesh.indices);
        if (again.status == "invalid-for-master-mold") continue;
        if (attempt == 0) {
          repairNote += (repairNote.empty() ? "" : " ") + std::string("The source mesh was several closed bodies overlapping; they were merged by a Boolean union (exact, nothing was rebuilt).");
        } else {
          // A rebuilt surface is accepted only if it stays within a fidelity budget of the original in BOTH directions: 0.5 % of the longest side, never less than
          // 0.2 mm. Otherwise the repair would be changing the model, and the source is refused instead, with the reason. The deviation is SAMPLED (not a bound).
          // Original points far from the rebuilt skin are not all buried overlap: on the measured boat three quarters lay on its true outer surface (gaps
          // narrower than the lattice filled in), so they count.
          const double deviation = sampledSurfaceDeviationMm(payloadOf(*cur), payloadOf(*repaired));
          searchLog.push_back("surface rebuild " + std::to_string(attempt) + " on cells " + fmt(edge) + " mm across deviates " + fmt(deviation) + " mm (budget " + fmt(budget) + " mm), after " + fmt(elapsed() / 1000) + " s");
          ++lattices;
          (lattices == 1 ? edge1 : edge2) = edge;
          (lattices == 1 ? deviation1 : deviation2) = deviation;
          if (deviation > budget) {
            repairRefusal = "the surface of the source crosses itself and a rebuilt surface deviates from it by " + fmt(deviation) + " mm (sampled, budget " + fmt(budget) + " mm), so it was not used";
            // What a lattice does on its own: it rounds a sharp convex edge by up to about one cell (measured 0.78 to 0.93 of the cell on a box at 20, 60 and 180 mm), whatever the crossing is. A
            // deviation of that size against a budget below it says that the lattice, not the model, missed the budget.
            if (deviation <= 1.3 * edge && budget < edge)
              repairRefusal += "; a lattice of cells " + fmt(edge) + " mm across rounds a sharp edge by about one cell on its own (the cell cap is " + fmt(kRepairLatticeMaxCells) + " cells), so the budget is below what a rebuild of a model with sharp edges can reach at this size";
            if (lattices == 1 && deviation > 2 * budget) {
              repairRefusal += "; at more than twice the budget on the first lattice it is taken to be the surface's own crossing and no finer lattice was tried (a budget heuristic: on the one body measured, cells of 0.7, 0.7 and 1.0 times these gave 2.08, 1.83 and 1.70 mm against a 0.85 mm budget, and each attempt took 25 to 45 s)";
              break;
            }
            if (lattices == 2) {
              // A straight line through the two samples, to the finest edge the cap allows: the deviation it predicts there (an estimate, from two samples of a sampled figure).
              const double slope = (deviation1 - deviation2) / (edge1 - edge2);
              const double predicted = deviation2 - slope * (edge2 - finestEdge);
              if (!(slope > 0) || !(predicted <= budget)) {
                repairRefusal += "; the two lattices, taken as a straight line, " + std::string(slope > 0 ? "predict " + fmt(predicted) + " mm at the finest lattice the cell cap allows (" + fmt(finestEdge) + " mm), over the budget" : "show no gain from a finer lattice") + " (an estimate from two samples), so no finer lattice was tried";
                break;
              }
            }
            continue;
          }
          repairNote = "The source mesh crossed itself and its surface was rebuilt on a lattice; the rebuilt surface is within " + fmt(deviation) + " mm of the original in both directions (sampled, budget " + fmt(budget) + " mm). Details thinner than the lattice were rounded.";
          const SurfaceTopology before = surfaceTopology(payloadOf(*cur)), after = surfaceTopology(payloadOf(*repaired));
          if (before.bodies != after.bodies || before.holes != after.holes)
            repairNote += " The rebuild CHANGED the shape's make-up: " + std::to_string(before.bodies) + " bodies and " + std::to_string(before.holes) + " through hole(s) became " +
                          std::to_string(after.bodies) + " and " + std::to_string(after.holes) + ". Check the masters before printing.";
        }
        repairedSeed = std::move(*repaired);
        cur = &*repairedSeed;
        preflight = again;
      }
    }
  }
  if (preflight.status == "invalid-for-master-mold") {
    std::string message;
    for (const auto& issue : preflight.issues) message += (message.empty() ? "" : " ") + issue.message;
    if (!repairRefusal.empty()) message += " (" + repairRefusal + ")";
    // Why it is not usable, in a fixed vocabulary: "unrepairable" (open boundary, flipped faces, non-manifold edges that are not crossings, no volume),
    // "repair_refused" (the surface crosses itself and the rebuild was tried but deviates beyond the fidelity budget), "ambiguous" (the surface crosses itself and
    // no rebuild could be made: which solid was meant is not clear), with the box around the crossing triangles.
    // An unfinished check with nothing wrong found is a limit of this application, not a defect of the model.
    if (std::all_of(preflight.issues.begin(), preflight.issues.end(), [](const MeshPreflightIssue& i) { return i.severity != "error" || i.code == "self_intersection_check_limited"; }))
      return makeMasterFailure(failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None, "the source mesh could not be checked: " + message, {}, "preflight_incomplete"), elapsed());
    bool onlyCrossing = true;
    std::optional<Bounds3> region;
    for (const MeshPreflightIssue& issue : preflight.issues) {
      if (issue.severity != "error") continue;
      if (issue.code == "self_intersection") region = issue.region;
      else if (issue.code != "non_manifold_edge") onlyCrossing = false;
    }
    MasterFailure failure = failureOf(MasterOutcomeCode::InvalidInput, MasterReleaseStage::None, "the source mesh is not usable as a manufacturing solid: " + message, {},
                                      !onlyCrossing ? "unrepairable" : !repairRefusal.empty() ? "repair_refused" : "ambiguous");
    failure.region = region;
    return makeMasterFailure(std::move(failure), elapsed());
  }

  // The geometry of this job, once: the mesh as received (counts and fingerprint) apart from the mesh as prepared (after any repair), and what is derived from the prepared mesh.
  const MasterSeedSnapshot& seed = *cur;
  const std::shared_ptr<const PlanningContext> context = PlanningContext::create(inputSeed, seed);
  plannedContext = context;
  const GeometryTolerancePolicy policy = buildGeometryTolerancePolicy(seed.sourceBounds, 0);
  const TriSet& tris = context->triangles();
  // The input's rounding is that of the coordinates it came in with: a model planned in a frame at its centre has small coordinates now but was rounded at its true distance.
  const double planeTol = std::max(inputResolution(tris), 2e-7 * seed.coordinateScaleMm);

  // A refusal that depends on the profile alone is the same for every axis and every offset, so no search can change it: the registration keys against their own draft angle.
  if (!(profile.keyRadiusMm - (profile.keyHeightMm + profile.keyClearanceMm) * std::tan(std::clamp(profile.keyDraftDeg, 0.0, 15.0) * kPi / 180.0) > 0.5))
    return makeMasterFailure(failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the registration keys are too tall for their draft angle and radius (a property of the process settings, the same for every axis and seam, so nothing was searched).", {}, "registration_keys"), elapsed());

  throwIfCancelled(hooks);
  emit("searching_release_axes", "judging every candidate release axis on every triangle");
  std::vector<AxisCandidate> candidates;
  {
    const std::vector<V3> axes = candidateAxes(tris, seed.sourceMesh.positions);
    candidates.resize(axes.size());
    // Each axis is judged on its own from the same read-only triangles and written to its own slot, so the answer does not depend on the threads.
    // The axes are taken in blocks of eight: the triangles are read once per block and not once per axis (scanAxisBlock), and a block is still one thread's work on its own slots.
    constexpr std::size_t kBlock = 8;
    std::atomic<std::size_t> next{0};
    const auto judge = [&] {
      for (std::size_t first = kBlock * next.fetch_add(1); first < axes.size() && !jobStopCode(hooks); first = kBlock * next.fetch_add(1)) {
        const std::size_t count = std::min(kBlock, axes.size() - first);
        AxisScan scans[kBlock];
        scanAxisBlock(tris, &axes[first], count, profile.slidingSine, planeTol, scans);
        for (std::size_t k = 0; k < count; ++k) candidates[first + k] = {axes[first + k], evaluateFromScan(scans[k], axes[first + k], planeTol), static_cast<int>(first + k)};
      }
    };
    std::size_t threads = tris.count() < 20000 ? 1 : std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 4);
    if (hooks.maxThreads > 0) threads = std::min<std::size_t>(threads, static_cast<std::size_t>(hooks.maxThreads));
    {
      std::vector<std::jthread> helpers;
      for (std::size_t t = 1; t < threads; ++t) helpers.emplace_back(judge);
      judge();
    }
    throwIfCancelled(hooks);
  }
  const auto rank = [](const AxisCandidate& a, const AxisCandidate& b) {
    const double ea = std::max(1e-12, a.e.maxProjectionMm - a.e.minProjectionMm), eb = std::max(1e-12, b.e.maxProjectionMm - b.e.minProjectionMm);
    const double na = std::round(a.e.widthMm / ea * 1e6) / 1e6, nb = std::round(b.e.widthMm / eb * 1e6) / 1e6;
    if (na != nb) return na > nb;
    return a.order < b.order;
  };
  std::stable_sort(candidates.begin(), candidates.end(), rank);
  const std::size_t axesEvaluated = candidates.size();
  for (std::size_t i = 0; i < std::min<std::size_t>(4, candidates.size()); ++i) {
    throwIfCancelled(hooks);
    candidates[i] = refineAxis(tris, candidates[i], profile.slidingSine, planeTol);
  }
  std::stable_sort(candidates.begin(), candidates.end(), rank);

  std::vector<AxisCandidate> feasible;
  for (const AxisCandidate& c : candidates)
    if (c.e.feasible) feasible.push_back(c);
  std::vector<std::string> flatDiagnostics;
  for (std::size_t i = 0; i < std::min<std::size_t>(3, candidates.size()); ++i) {
    const AxisCandidate& c = candidates[i];
    if (!c.e.feasible)
      flatDiagnostics.push_back("axis " + axisText(c.u) + ": a face opposing half A's pull reaches " + fmt(c.e.lowerMm) + " mm while a face opposing half B's pull starts at " + fmt(c.e.upperMm) +
                                " mm (gap " + fmt(c.e.widthMm) + " mm); no flat seam separates them.");
  }

  // Centroid projection is one of the offsets tried (the one that balances the halves by mass); the rest are spread across the feasible interval.
  const V3 centroid{context->centroid()[0], context->centroid()[1], context->centroid()[2]};

  throwIfCancelled(hooks);
  emit("choosing_seam", "scoring seam offsets along each feasible axis");
  const std::vector<SeamAxis> seamAxes = rankFlatSeams(tris, feasible, centroid, 12, hooks);
  searchLog.push_back("orientations: " + std::to_string(axesEvaluated) + " candidate release axes judged on every triangle (world axes, principal axes, dominant face normals, a hemisphere sample, local refinement of the best four); " + std::to_string(feasible.size()) +
                      " have a feasible flat seam interval, " + std::to_string(seamAxes.size()) + " kept for offset search.");
  for (const SeamAxis& a : seamAxes) {
    std::string line = "axis " + axisText(a.axis) + ": seam interval " + fmt(a.lo) + ".." + fmt(a.hi) + " mm of " + fmt(a.mn) + ".." + fmt(a.mx) + "; offsets (score = 0.45 clearance + 0.35 seam + 0.20 balance):";
    for (std::size_t k = 0; k < a.offsets.size() && k < 4; ++k)
      line += " " + fmt(a.offsets[k].offset) + " (" + fmt(a.offsets[k].score) + ": clearance " + fmt(a.offsets[k].clearance) + ", parting line " + fmt(a.offsets[k].seamLength) + " mm, balance " + fmt(a.offsets[k].balance) + ")";
    searchLog.push_back(std::move(line));
  }
  // Build order: the best offset of the best axis first; an axis's second-best offset ranks like the axis two places further down, so a construction that
  // fails at one offset (a key with no room, an inlet with no disc, a half in two bodies) is retried elsewhere on the axis as well as on other axes.
  struct Pick { const SeamAxis* axis; std::size_t axisIndex, rank; };
  std::vector<Pick> order;
  for (std::size_t ai = 0; ai < seamAxes.size(); ++ai)
    for (std::size_t r = 0; r < seamAxes[ai].offsets.size() && r < 3; ++r) order.push_back({&seamAxes[ai], ai, r});
  std::stable_sort(order.begin(), order.end(), [](const Pick& x, const Pick& y) {
    const std::size_t kx = x.axisIndex + 2 * x.rank, ky = y.axisIndex + 2 * y.rank;
    return kx != ky ? kx < ky : x.axisIndex < y.axisIndex;
  });

  emit("choosing_seam", "choosing the seam");
  std::optional<MasterFailure> lastFailure;
  std::optional<Candidate> unconfirmed;  // the first attempt whose release ended in an overlap too small to call a block: retried straightened if nothing else works
  const auto build = [&](const Candidate& c) {
    BuildResult r = buildCandidate(engine, seed, profile, c, policy.booleanToleranceMm, planeTol, hooks, emit);
    if (!unconfirmed && r.failure && r.failure->subcode == "sweep_interval") unconfirmed = c;
    return r;
  };
  int constructed = 0;  // candidates that were cut: the cap on these bounds the expensive work
  int attempts = 0;     // every candidate tried, refused before the cut or not (at most 3 offsets of each of the 12 axes kept)
  std::vector<V3> withoutInlet;  // oriented axes refused for want of an inlet: that refusal does not depend on the offset, so no other offset on the same oriented axis is built
  for (const Pick& pick : order) {
    if (constructed >= profile.maxConstructedCandidates) break;
    const SeamAxis& cand = *pick.axis;
    V3 axis = cand.axis;
    double lo = cand.lo, hi = cand.hi, mn = cand.mn, mx = cand.mx;
    double seam = cand.offsets[pick.rank].offset;
    if (mx - seam < seam - mn) {  // put the taller half on the inlet side
      axis = scaled(axis, -1);
      seam = -seam;
      const double nlo = -hi, nhi = -lo, nmn = -mx, nmx = -mn;
      lo = nlo; hi = nhi; mn = nmn; mx = nmx;
    }
    if (std::any_of(withoutInlet.begin(), withoutInlet.end(), [&](const V3& r) { return dot(r, axis) > 0.9999999; })) {
      ++scheduleFlatSkipped;
      searchLog.push_back("skipped candidate: axis " + axisText(axis) + ", offset " + fmt(seam) + " mm: the same axis, the same way up, was refused for want of an inlet, which does not depend on the offset");
      continue;
    }
    ++constructed;
    ++attempts;
    BuildResult built = build({axis, seam, std::max(0.0, hi - lo)});
    if (built.failure && built.failure->subcode == "no_inlet") withoutInlet.push_back(axis);
    // A candidate refused before anything was cut (no inlet, keys, printer volume) cost almost nothing, so it does not use up the cap that bounds the expensive builds: otherwise a body whose
    // best-scored axes have no inlet (the sides of a flange, say) never reaches the axis whose seam works.
    if (built.failure && (built.failure->subcode == "no_inlet" || built.failure->subcode == "printer_volume" || built.failure->subcode == "registration_keys")) {
      --constructed;
      ++scheduleFlatRefusedEarly;
    } else {
      ++scheduleFlatBuilt;
    }
    searchLog.push_back("built candidate " + std::to_string(attempts) + ": axis " + axisText(axis) + ", offset " + fmt(seam) + " mm, score " + fmt(cand.offsets[pick.rank].score) + " -> " +
                        (built.plan ? std::string("success") : built.failure ? std::string(masterOutcomeCodeName(built.failure->code)) + (built.failure->subcode.empty() ? "" : "/" + built.failure->subcode) + ": " + built.failure->message.substr(0, 110) : std::string("no result")));
    if (built.plan) {
      emit("finalizing", "publishing both masters");
      return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
    }
    if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());  // its thread still runs: build nothing beside it
    // A witnessed block is more informative than "no plan", an unverified interval more than a kernel error.
    const auto weight = [](const MasterFailure& f) {
      switch (f.code) {
        case MasterOutcomeCode::BlockedRelease: return 3;
        case MasterOutcomeCode::UnresolvedVerification: return 2;
        case MasterOutcomeCode::NoFeasiblePlan: return 1;
        default: return 0;
      }
    };
    if (built.failure && (!lastFailure || weight(*built.failure) >= weight(*lastFailure))) lastFailure = built.failure;
  }

  // No flat seam worked. A curved seam z = h(x, y) lets both halves still slide along +-u whenever no column of the product holds mold that is trapped
  // between two of its intervals; try the axes that came closest.
  std::vector<std::string> curvedDiagnostics;
  constexpr int kMaxCurvedRefinements = 4, kCurvedRefineEvaluations = 80;
  // The axes to try: first those where a coarse voxel census says the least mold is trapped between the product and itself (best evidence a seam exists),
  // then the ones whose flat seam came closest.
  CoverageAnalysis coverage;
  std::vector<V3> axesToTry;
  std::vector<double> exactFractionOf;  // parallel to axesToTry: the exact trapped-mold fraction of the axis when it was measured (1e9 when not)
  {
    emit("choosing_seam", "counting the mold each release axis would trap");
    double margin = 0;
    {
      const PullTriangles all = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis({0, 0, 1}));
      margin = workingWallFor(profile, all.bounds);
    }
    coverage = analyzeTwoDirectionCoverage(seed.sourceMesh.positions, seed.sourceMesh.indices, margin, profile.coverageResolution, profile.coverageDirections, hooks);
    const auto add = [&](const V3& u, double exact = 1e9) {
      for (const V3& a : axesToTry) if (std::fabs(dot(a, u)) > 0.99966) return;
      axesToTry.push_back(u);
      exactFractionOf.push_back(exact);
    };
    for (const DirectionPairCoverage& p : coverage.opposing) {
      if (static_cast<int>(axesToTry.size()) >= profile.maxCurvedAxes) break;
      add(unit({p.first.x, p.first.y, p.first.z}));
    }
    for (std::size_t i = 0; i < candidates.size() && static_cast<int>(axesToTry.size()) < profile.maxCurvedAxes + 2; ++i) add(candidates[i].u);
    // Last, so a body the sampled axes solve is unaffected: the shape's own directions.
    for (const V3& u : structuralAxes(tris, seed.sourceMesh.positions, profile.structuralFaceShare)) add(u);
    if (profile.axisEvidence > 0 && axesToTry.size() > 1) {
      // The exact test on the axes about to be tried (a few milliseconds for a handful of axes), used only to put first the ones along which no mold is trapped on the real surface;
      // no axis is dropped and the others keep the order they have. (Handing the measured fraction on, so that refinement treated such an axis as provably free and skipped its stall
      // check, was measured in step 041 and removed: it faulted the kernel on a thin-rim lens.)
      try {
        std::vector<Point3> probes;
        for (const V3& a : axesToTry) probes.push_back({a[0], a[1], a[2]});
        const std::vector<AxisTrap> traps = rankAxesByTrappedMold(seed.sourceMesh.positions, seed.sourceMesh.indices, probes, profile.exactAxisColumns, hooks);
        std::vector<double> fraction(axesToTry.size(), 1e9);
        for (const AxisTrap& t : traps)
          for (std::size_t i = 0; i < axesToTry.size(); ++i)
            if (std::fabs(t.axis.x * axesToTry[i][0] + t.axis.y * axesToTry[i][1] + t.axis.z * axesToTry[i][2]) > 0.999999) fraction[i] = t.trappedFraction;
        std::vector<std::size_t> order(axesToTry.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return (fraction[a] <= profile.provablyFreeFraction ? 0 : 1) < (fraction[b] <= profile.provablyFreeFraction ? 0 : 1); });
        std::vector<V3> reordered;
        std::vector<double> reorderedExact;
        std::size_t freeCount = 0;
        for (const std::size_t i : order) {
          reordered.push_back(axesToTry[i]);
          reorderedExact.push_back(exactFractionOf[i]);
          if (fraction[i] <= profile.provablyFreeFraction) ++freeCount;
        }
        axesToTry = std::move(reordered);
        exactFractionOf = std::move(reorderedExact);
        searchLog.push_back("axis evidence: " + std::to_string(freeCount) + " of " + std::to_string(axesToTry.size()) + " candidate axes have no mold trapped on the real surface and are tried first");
      } catch (const CodedError& error) {
        if (std::string(error.code()) == "cancelled" || std::string(error.code()) == "deadline" || std::string(error.code()) == "memory") throw;
      }
    }
  }
  // Pass 0 tries each census axis with the uniform seam grid. Only if none of them yields a plan does pass 1 return to the axes whose column gaps came closest,
  // refine the axis and, where columns are thinner than the grid resolves, the grid itself: that work is costly and changes nothing for a body pass 0 solves.
  // (A pass that tried the axes ranked best by the exact trapped-mold test, between these two, was tried and removed: it never produced a plan, and its time pushed
  // plans past the limit after which no refinement starts, so a thin-column holdout fixture that had succeeded failed. The exact ranking is used as evidence below.)
  std::vector<std::tuple<double, V3, double>> deferred;  // (priority, axis, exact trapped fraction)
  for (int pass = 0; pass < 2; ++pass) {
  std::vector<V3> passAxes = axesToTry;
  std::vector<double> passExact = exactFractionOf;
  if (pass == 1) {
    // Axes the exact test found free of trapped mold come first (a seam exists along them by construction: only the grid stands in the way), then by the gap.
    std::stable_sort(deferred.begin(), deferred.end(), [](const auto& a, const auto& b) { return std::get<0>(a) < std::get<0>(b); });
    passAxes.clear();
    passExact.clear();
    for (const auto& d : deferred)
      if (static_cast<int>(passAxes.size()) < kMaxCurvedRefinements) {
        passAxes.push_back(std::get<1>(d));
        passExact.push_back(std::get<2>(d));
      }
  }
  for (std::size_t ci = 0; ci < passAxes.size(); ++ci) {
    throwIfCancelled(hooks);
    if (pass == 1 && !canStart()) {  // refining an axis and building on it can take over a minute: do not start one that would run past the limit
      searchLog.push_back("curved seam, axis refinement stopped before " + axisText(passAxes[ci]) + ": " + fmt(elapsed() / 1000) + " s spent, no new refinement starts after " + fmt(profile.refinementStartLimitMs / 1000) + " s" +
                          (hooks.deadline && remainingMs() < profile.validationReserveMs ? " or in the last " + fmt(profile.validationReserveMs / 1000) + " s of the budget (" + fmt(remainingMs() / 1000) + " s left), which a refinement needs to build and verify what it finds" : std::string()));
      break;
    }
    V3 axis = passAxes[ci];
    {
      const AxisScan scan = scanAxis(tris, axis, profile.slidingSine);
      const double c = dot(centroid, axis);
      if (c - scan.minProj < scan.maxProj - c) axis = scaled(axis, -1);  // the taller half on the inlet side
    }
    emit("choosing_seam", (pass == 0 ? "searching a curved seam along " : "refining the curved seam search along ") + axisText(axis));
    if (pass == 0) ++curvedAxes;
    const PullTriangles tris = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(axis));
    const double wall = workingWallFor(profile, tris.bounds);
    const double margin = wall + 2.0;  // the field covers the working-mold envelope with a millimetre to spare
    const Bounds3 domain = boundsFromCorners(tris.bounds.min.x - margin, tris.bounds.min.y - margin, 0, tris.bounds.max.x + margin, tris.bounds.max.y + margin, 0);
    HeightFieldAttempt attempt;
    for (const int cells : profile.curvedSeamResolutions) {
      attempt = solveHeightField(tris, domain, cells, profile.slidingSine, planeTol, hooks);
      if (attempt.field) break;
    }
    if (pass == 0)
      searchLog.push_back("curved seam along " + axisText(axis) + ": " + (attempt.field ? "a height-field seam exists (" + std::to_string(attempt.field->nx) + " x " + std::to_string(attempt.field->ny) + " cells)"
                                                                                       : "no seam at the uniform grids: " + std::to_string(attempt.badVertices) + " vertices, worst gap " + fmt(attempt.worstGapMm) + " mm"));
    if (pass == 0 && !attempt.field && attempt.worstGapMm > 0 && profile.curvedSeamRefinementLevels > 0) {
      deferred.emplace_back(passExact[ci] < 1e8 ? passExact[ci] : 1.0 + attempt.worstGapMm, axis, passExact[ci]);
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + attempt.why);
      continue;
    }
    if (pass == 1 && !attempt.field && attempt.worstGapMm > 0 && curvedRefinements < kMaxCurvedRefinements) {
      // The axes come from a coarse census, so the true release axis of a body whose seam must stay inside thin columns can lie a few degrees from them.
      // Pattern search around the axis for one where the worst unsatisfiable column gap shrinks (evaluated at the coarsest resolution; cheap), then give the
      // best axis the full resolution ladder. Bounded per axis and per plan.
      ++curvedRefinements;
      const auto fieldAt = [&](const V3& u, int cells) {
        const PullTriangles pt = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(u));
        const double m2 = workingWallFor(profile, pt.bounds) + 2.0;
        const Bounds3 dom = boundsFromCorners(pt.bounds.min.x - m2, pt.bounds.min.y - m2, 0, pt.bounds.max.x + m2, pt.bounds.max.y + m2, 0);
        return solveHeightField(pt, dom, cells, profile.slidingSine, planeTol, hooks);
      };
      const bool provablyFree = passExact[ci] <= profile.provablyFreeFraction;  // (only known for axes of a ranking; the axes tried here have none)  // no mold is trapped along this axis on the real surface: a seam exists, only the grid is in the way
      const double coarseCell = std::max(domain.max.x - domain.min.x, domain.max.y - domain.min.y) / profile.curvedSeamResolutions.front();  // the thin-column gap scales with this
      V3 best = axis;
      double bestGap = attempt.worstGapMm;
      double step = 4.0 * kPi / 180.0;
      int evals = 0;
      std::string trajectory = fmt(bestGap);  // the best gap after every 8 evaluations, for the log
      std::vector<double> checkpoints{bestGap};
      bool abandoned = false;
      while (!provablyFree && step > 0.2 * kPi / 180.0 && evals < kCurvedRefineEvaluations && bestGap > 0) {
        throwIfCancelled(hooks);
        const Frame f = frameForAxis(best);
        bool improved = false;
        for (int k = 0; k < 4 && evals < kCurvedRefineEvaluations; ++k) {
          const double dx = (k == 0 ? step : k == 1 ? -step : 0), dy = (k == 2 ? step : k == 3 ? -step : 0);
          const V3 cand = unit({best[0] + f.row[0][0] * std::tan(dx) + f.row[1][0] * std::tan(dy), best[1] + f.row[0][1] * std::tan(dx) + f.row[1][1] * std::tan(dy),
                                best[2] + f.row[0][2] * std::tan(dx) + f.row[1][2] * std::tan(dy)});
          ++evals;
          const HeightFieldAttempt trial = fieldAt(cand, profile.curvedSeamResolutions.front());
          const double gap = trial.field ? 0.0 : trial.worstGapMm;
          if (gap < bestGap - 1e-9) { best = cand; bestGap = gap; improved = true; }
          if (evals % 8 == 0) {
            trajectory += " " + fmt(bestGap);
            checkpoints.push_back(bestGap);
            // Hopeless: still more than `thinColumnMaxGapCells` cells from satisfiable (a thin column leaves at most about three) and no longer closing in: under 2 %
            // over the last 8 trials and under 25 % over all of them. Such a gap is an undercut; the rest of the search would only confirm it.
            if (evals >= 16 && bestGap > profile.thinColumnMaxGapCells * coarseCell && bestGap > 0.98 * checkpoints[checkpoints.size() - 2] && bestGap > 0.75 * checkpoints.front()) abandoned = true;
            // Far beyond the limit (twice it) the first 8 trials are enough: under 10 % closed.
            if (evals == 8 && bestGap > 2 * profile.thinColumnMaxGapCells * coarseCell && bestGap > 0.9 * checkpoints.front()) abandoned = true;
          }
          if (improved || abandoned) break;
        }
        if (abandoned) break;
        if (!improved) step *= 0.5;
      }
      const bool farFromThin = !provablyFree && bestGap > profile.thinColumnMaxGapCells * coarseCell;
      std::string ladder;
      HeightFieldAttempt refined;
      if (farFromThin) {  // no finer grid and no adaptive refinement
        ladder = std::string(" skipped, ") + fmt(bestGap / coarseCell) + " cells from satisfiable (more than " + fmt(profile.thinColumnMaxGapCells) + ")" + (abandoned ? ", search abandoned: no longer closing in" : "");
        refined.worstGapMm = bestGap;
      } else {
        for (const int cells : profile.curvedSeamResolutions) {
          refined = fieldAt(best, cells);
          ladder += " " + std::to_string(cells) + ":" + (refined.field ? std::string("ok") : fmt(refined.worstGapMm));
          if (refined.field) break;
        }
      }
      if (!farFromThin && !refined.field && refined.worstGapMm > 0 && profile.curvedSeamRefinementLevels > 0) {  // columns thinner than the uniform grid resolves: refine only where they are
        const PullTriangles pt = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(best));
        const double m2 = workingWallFor(profile, pt.bounds) + 2.0;
        const Bounds3 dom = boundsFromCorners(pt.bounds.min.x - m2, pt.bounds.min.y - m2, 0, pt.bounds.max.x + m2, pt.bounds.max.y + m2, 0);
        const HeightFieldAttempt adaptiveTry = solveAdaptiveHeightField(pt, dom, profile.curvedSeamResolutions.front(), profile.curvedSeamRefinementLevels, profile.slidingSine, profile.thinColumnToleranceMm, hooks, !provablyFree);
        ladder += adaptiveTry.field ? " adaptive:ok (" + std::to_string(adaptiveTry.field->leafCount) + " leaves, finest cell " + fmt(adaptiveTry.field->finestCellMm) + " mm, residual gap " + fmt(adaptiveTry.field->residualGapMm) + " mm)"
                                    : " adaptive:" + adaptiveTry.why;
        if (adaptiveTry.field) refined = adaptiveTry;
      }
      searchLog.push_back("curved seam, axis refinement from " + axisText(axis) + ": " + std::to_string(evals) + " trial axes, worst unsatisfiable column gap " + fmt(attempt.worstGapMm) +
                          " -> " + fmt(bestGap) + " mm at the coarse grid, cell " + fmt(coarseCell) + " mm (best gap every 8 trials: " + trajectory + "); along " + axisText(best) + " per grid (cells:gap mm)" + ladder);
      if (refined.field) { axis = best; attempt = std::move(refined); }
    }
    if (!attempt.field) {
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + attempt.why);
      continue;
    }
    ++curvedConstructed;
    emit("choosing_seam", "building the halves around a curved seam");
    BuildResult built = build({axis, 0, 0, attempt.field});
    if (built.plan) {
      emit("finalizing", "publishing both masters");
      return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
    }
    if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());
    if (built.failure) {
      curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + built.failure->message);
      searchLog.push_back("curved seam along " + axisText(axis) + ": construction ended in " + std::string(masterOutcomeCodeName(built.failure->code)) + (built.failure->subcode.empty() ? "" : "/" + built.failure->subcode) + " (" +
                          built.failure->message.substr(0, 260) + ")");
      if (!lastFailure || (built.failure->code == MasterOutcomeCode::BlockedRelease) || (built.failure->code == MasterOutcomeCode::UnresolvedVerification && lastFailure->code != MasterOutcomeCode::BlockedRelease)) lastFailure = built.failure;
    }
  }
  }

  // A body nearly symmetric about one axis with no mold trapped square to it, and still no plan: on a faceted surface of that kind a height-field seam can exist
  // only very close to particular directions square to the axis (elsewhere the silhouette climbs too steeply along the pull for it, at any grid), which neither
  // the sampled axes nor a pattern search from them reach. Sweep that ring at the coarse grid, then close in on the best two places.
  if (curvedConstructed == 0 && canStart()) {
    const auto ring = symmetryRing(seed.sourceMesh.positions, profile.symmetricVarianceTolerance);
    const auto onRing = [&](double deg) {
      const double c = std::cos(deg * kPi / 180.0), s = std::sin(deg * kPi / 180.0);
      return unit({c * ring->first[0] + s * ring->second[0], c * ring->first[1] + s * ring->second[1], c * ring->first[2] + s * ring->second[2]});
    };
    // Only where the real surface says a seam exists all round: along each of six directions of the ring no region of trapped mold is thicker than the thin-column tolerance (step 049: judged
    // by the thickness of each region where it is, not by the share of the product's volume, which calls a film over a whole face trapped and a hair-thin tunnel free). The census can understate it.
    bool ringIsFree = false;
    if (ring) {
      ringIsFree = true;
      for (int k = 0; k < 6 && ringIsFree; ++k) {
        const V3 u = onRing(30.0 * k);
        ringIsFree = classifyTrappedMold(seed.sourceMesh.positions, seed.sourceMesh.indices, {u[0], u[1], u[2]}, profile.exactAxisColumns, profile.thinColumnToleranceMm, hooks).freeWithinTolerance();
      }
    }
    if (ringIsFree) {
      emit("choosing_seam", "sweeping the directions square to the body's axis of symmetry");
      const auto axisAt = [&](double deg) {
        V3 u = onRing(deg);
        const AxisScan scan = scanAxis(tris, u, profile.slidingSine);
        if (dot(centroid, u) - scan.minProj < scan.maxProj - dot(centroid, u)) u = scaled(u, -1);  // the taller half on the inlet side
        return u;
      };
      const auto fieldAt = [&](const V3& u, int cells) {
        const PullTriangles pt = pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis(u));
        const double margin = workingWallFor(profile, pt.bounds) + 2.0;
        const Bounds3 domain = boundsFromCorners(pt.bounds.min.x - margin, pt.bounds.min.y - margin, 0, pt.bounds.max.x + margin, pt.bounds.max.y + margin, 0);
        return solveHeightField(pt, domain, cells, profile.slidingSine, planeTol, hooks);
      };
      const int coarse = profile.curvedSeamResolutions.front();
      const auto gapAt = [&](double deg) {
        throwIfCancelled(hooks);
        const HeightFieldAttempt a = fieldAt(axisAt(deg), coarse);
        return a.field ? 0.0 : a.worstGapMm;
      };
      std::vector<std::pair<double, double>> swept;  // (gap, degrees)
      for (double deg = 0; deg < 180.0 - 1e-9; deg += profile.symmetryRingStepDeg) swept.emplace_back(gapAt(deg), deg);
      std::stable_sort(swept.begin(), swept.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      std::vector<double> starts;
      for (const auto& [gap, deg] : swept) {
        if (starts.size() >= 2) break;
        if (std::all_of(starts.begin(), starts.end(), [&](double s) { return std::fabs(std::remainder(deg - s, 180.0)) > 15.0; })) starts.push_back(deg);
      }
      for (double deg : starts) {
        double gap = gapAt(deg);
        for (double step = profile.symmetryRingStepDeg / 2; gap > 0 && step > profile.symmetryRingFinestDeg; step /= 2)
          for (const double next : {deg - step, deg + step}) {
            const double g = gapAt(next);
            if (g < gap) {
              gap = g;
              deg = next;
              break;
            }
          }
        const V3 axis = axisAt(deg);
        const HeightFieldAttempt attempt = fieldAt(axis, coarse);
        searchLog.push_back("curved seam, symmetry sweep: along " + axisText(axis) + (attempt.field ? " a height-field seam exists" : " no seam, worst gap " + fmt(attempt.worstGapMm) + " mm"));
        if (!attempt.field) continue;
        ++curvedConstructed;
        emit("choosing_seam", "building the halves around a curved seam");
        BuildResult built = build({axis, 0, 0, attempt.field});
        if (built.plan) {
          emit("finalizing", "publishing both masters");
          return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
        }
        if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());
        if (built.failure) {
          curvedDiagnostics.push_back("axis " + axisText(axis) + ": " + built.failure->message);
          lastFailure = built.failure;
        }
      }
    }
  }

  // Last resort, so that nothing which succeeds without it is touched: one attempt failed only on an overlap film, and on a model far from the origin rounding
  // alone can tilt a short face that should be parallel to the pull into leaving one. Build that attempt again with such edges put exactly parallel (no vertex
  // moves by more than the input's resolution); it is verified like any other.
  if (unconfirmed && canStart()) {
    Candidate again = *unconfirmed;
    again.straighten = true;
    emit("choosing_seam", "rebuilding with faces parallel to the pull put exactly parallel");
    BuildResult built = build(again);
    searchLog.push_back("rebuilt along " + axisText(again.axis) + " with short edges along the pull straightened -> " +
                        (built.plan ? std::string("success") : built.failure ? std::string(masterOutcomeCodeName(built.failure->code)) + "/" + built.failure->subcode : std::string("no result")));
    if (built.plan) {
      emit("finalizing", "publishing both masters");
      return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
    }
    if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());
  }

  // The exact evidence, once nothing else worked: the mold trapped along each of many axes measured on the real surface (a few seconds; skipped late in the budget).
  // It does not change the outcome code. The voxel census below leaks diagonally through thin walls (on the duck it said 5 mm^3 where this finds 216 mm^3 at best), so
  // this figure is the one to believe about whether any axis could work at all.
  if (!lastFailure && canStart(40000)) {
    try {
      const std::vector<AxisTrap> exact = rankAxesByTrappedMold(seed.sourceMesh.positions, seed.sourceMesh.indices, sampleHemisphere(profile.exactAxisSamples), profile.exactAxisColumns, hooks);
      if (!exact.empty()) {
        // The least-trapped axis, judged by the thickness of each region of trapped mold (a region thicker than the thin-column tolerance is a real obstruction; thinner is contact).
        const TrapClassification least = classifyTrappedMold(seed.sourceMesh.positions, seed.sourceMesh.indices, exact.front().axis, profile.exactAxisColumns, profile.thinColumnToleranceMm, hooks);
        const std::string text = "Measured on the real surface along " + std::to_string(exact.size()) + " sampled axes, the least mold trapped between two parts of the product is " + fmt(exact.front().trappedMm3) +
                                 " mm^3 (" + fmt(100 * exact.front().trappedFraction) + " % of its volume) along " + axisText(unit({exact.front().axis.x, exact.front().axis.y, exact.front().axis.z})) +
                                 (!least.freeWithinTolerance() ? "; it lies in " + std::to_string(least.realRegions) + " region(s) thicker than " + fmt(profile.thinColumnToleranceMm) + " mm (the thickest " + fmt(least.thickestGapMm) +
                                                                     " mm), and any such trapped mold rules out a parting surface along that axis, so no single release axis works for this product whole."
                                                               : "; every region of it is thinner than " + fmt(profile.thinColumnToleranceMm) + " mm (contact, not an obstruction), so a seam may exist along it that the grid could not represent.");
        searchLog.push_back(text);
        curvedDiagnostics.insert(curvedDiagnostics.begin(), text);
      }
    } catch (const CodedError& error) {
      if (std::string(error.code()) == "cancelled") throw;
    }
  }
  if (coverage.ran && !coverage.note.empty()) searchLog.push_back(coverage.note);
  // What the census says about the part as a whole, whatever the seam search found: it separates a witnessed obstruction from a search that was too narrow.
  if (coverage.ran) {
    char buf[1100];
    std::snprintf(buf, sizeof buf,
                  "census (%d directions, %.2f mm voxels, mold %.0f mm^3, leaning toward 'free'): the best pair of OPPOSITE directions (%.2f, %.2f, %.2f) still traps %.1f mm^3 (%.4f %% of the mold); the best "
                  "pair of ANY two directions (%.2f, %.2f, %.2f then %.2f, %.2f, %.2f) traps %.1f mm^3 in %d pocket(s)%s.",
                  coverage.directions, coverage.voxelMm, coverage.moldVolumeMm3, coverage.bestOpposing.first.x, coverage.bestOpposing.first.y, coverage.bestOpposing.first.z,
                  coverage.bestOpposing.trappedMm3, 100 * coverage.bestOpposing.trappedFraction, coverage.best.first.x, coverage.best.first.y, coverage.best.first.z, coverage.best.second.x,
                  coverage.best.second.y, coverage.best.second.z, coverage.best.trappedMm3, coverage.trappedComponents,
                  coverage.best.trappedMm3 <= 0.0001 * coverage.moldVolumeMm3
                      ? ": the census found nothing trapped for two halves released in those two directions. That is not evidence that a split exists: along directions that are not an axis or a cube diagonal it calls free "
                        "some mold that a ray shows trapped (up to four fifths of it in the measurements), and it does not see a wall thinner than a voxel at all; the other way, it called clear mold trapped for at most 0.04 % of the voxels it called trapped"
                      : ": mold is trapped for every pair of directions sampled, which is evidence that no two-part split by translation exists");
    curvedDiagnostics.insert(curvedDiagnostics.begin(), buf);  // first: it is what the panel shows
    if (coverage.best.trappedMm3 <= 0.0001 * coverage.moldVolumeMm3) curvedDiagnostics.insert(curvedDiagnostics.begin() + 1, "This planner releases both halves along one axis (opposite directions); halves that leave in two different directions, the first and then the second, are not built (the independent-direction requirement is UNMET: the census finds a pair of directions that covers the mold, and a partition of a voxel model for such a pair can be made, but no construction of two connected halves from it has been verified, and a mold with a third piece is the only route this planner has). The failure is therefore a limit of the search, not a witnessed obstruction of this part.");
  }

  if (!lastFailure) {  // nothing was ever constructed: no flat seam and no curved seam in the resolutions tried
    std::vector<std::string> diagnostics = curvedDiagnostics;
    diagnostics.insert(diagnostics.end(), flatDiagnostics.begin(), flatDiagnostics.end());
    // The census decides what the failure means: mold trapped for every pair of directions sampled is a witnessed obstruction under translation release
    // (evidence at the census resolution, which leans toward "free"); anything else is a search that ran out.
    const bool witnessed = coverage.ran && coverage.best.trappedMm3 > 0.0001 * coverage.moldVolumeMm3;
    if (heldBackByBudget && !witnessed) {
      MasterFailure budget = failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None,
                                       "the job's time budget ended the search before a plan was found: no new phase starts in the last " + fmt(profile.validationReserveMs / 1000) + " s of the budget, kept for building and verifying, and " +
                                           fmt(remainingMs() / 1000) + " s of it were left when the search had to stop. The search was not finished: this says nothing about whether the product can be molded.",
                                       diagnostics, "deadline");
      searchLog.push_back(scheduleLine());
      for (const std::string& line : searchLog) budget.diagnostics.push_back("search: " + line);
      return makeMasterFailure(std::move(budget), elapsed());
    }
    MasterFailure none = failureOf(witnessed ? MasterOutcomeCode::WitnessedObstruction : MasterOutcomeCode::NoFeasiblePlan, MasterReleaseStage::None,
                                       "neither a flat parting plane along any of " + std::to_string(axesEvaluated) + " candidate release axes nor a curved parting surface along the " + std::to_string(curvedAxes) +
                                           " most promising lets both halves be pulled apart along one axis. This is a limit of the bounded search (opposing translation, a seam that is a height field), not proof that no rigid two-part solution exists.",
                                       diagnostics, witnessed ? "census_trapped" : "search_exhausted");
    // Nothing is trapped for the best pair of directions yet no two halves worked: the pair may need a third piece, a side core. Try that split for the pair, in
    // either order, on products small enough to shadow cheaply; say whether it holds (nothing is built from it).
    if (coverage.ran && coverage.best.trappedMm3 <= 0.02 * coverage.moldVolumeMm3 && seed.sourceMesh.indices.size() / 3 <= 4000 && canStart() &&
        std::fabs(coverage.best.first.x * coverage.best.second.x + coverage.best.first.y * coverage.best.second.y + coverage.best.first.z * coverage.best.second.z) < 0.99) {
      emit("choosing_seam", "testing a three-piece split with a side core");
      const double moldMargin = workingWallFor(profile, pullTriangles(seed.sourceMesh.positions, seed.sourceMesh.indices, frameForAxis({0, 0, 1})).bounds);
      // The shadow split needs faces that should coincide to do so exactly, which the reference's single-precision kernel cannot give for a rotated part: the
      // analysis and the build run on a double-precision twin of the engine (every other plan stays on the engine given).
      const std::unique_ptr<IMeshGeometryEngine> twin = engine.makePreciseTwin();
      IMeshGeometryEngine& exact = twin ? *twin : engine;
      // The pieces were built and checked in double precision; what is delivered is read by consumers in single precision. The delivered pieces are read back in the engine the process was given and must still
      // leave the product alone and one another: returns what is wrong with them, or nothing.
      const auto readBackProblem = [&](const MasterMoldPlan& planToCheck) -> std::string {
        std::string unreadable;
          try {
            MeshPayload productMesh;
            productMesh.positions.assign(seed.sourceMesh.positions.begin(), seed.sourceMesh.positions.end());
            productMesh.indices.assign(seed.sourceMesh.indices.begin(), seed.sourceMesh.indices.end());
            const SolidPtr product = engine.solidFromMesh(productMesh, policy.booleanToleranceMm, "Product read back");
            std::vector<SolidPtr> readBack;
            for (const VirtualWorkingHalf& h : planToCheck.halves) readBack.push_back(engine.solidFromMesh(h.mesh, policy.booleanToleranceMm, "Working piece read back"));
            // Two pieces that meet along a face tilted to the axes, written in single precision in the model's frame, overlap by a sheet over the whole face (the faces are the same plane in double precision and are
            // rounded vertex by vertex); a sheet no thicker than this (a fifth of a print layer) is the two pieces in contact, not interference. The check against the product below stays by volume.
            constexpr double kPieceFilmMm = 0.02;
            Bounds3 overlapBounds{};
            double overlapThicknessMm = 0;
            const auto overlapOf = [&](const SolidPtr& a, const SolidPtr& b) {
              const SolidPtr both = engine.intersect(a, b);
              if (!both->isEmpty()) {
                overlapBounds = both->bounds();
                const MeshPayload om = exportMesh(engine, both, "Read-back overlap");
                double area = 0;
                for (std::size_t t = 0; t < om.triangleCount(); ++t) {
                  V3 q[3];
                  for (std::size_t k = 0; k < 3; ++k) q[k] = {om.positions[3 * om.indices[3 * t + k]], om.positions[3 * om.indices[3 * t + k] + 1], om.positions[3 * om.indices[3 * t + k] + 2]};
                  area += 0.5 * norm(cross(sub(q[1], q[0]), sub(q[2], q[0])));
                }
                overlapThicknessMm = area > 0 ? 2 * both->volume() / area : 0;
              }
              return both->isEmpty() ? 0.0 : both->volume();
            };
            for (std::size_t i = 0; i < readBack.size() && unreadable.empty(); ++i) {
              if (const double v = overlapOf(readBack[i], product); v >= 5e-2) {
                MeshPayload rounded = planToCheck.halves[i].mesh;  // the piece as a single-precision consumer holds it
                for (double& c : rounded.positions) c = static_cast<double>(static_cast<float>(c));
                const MasterBodyFacts single = analyzeSolidBody(rounded);
                unreadable = "working piece " + std::to_string(i) + " overlaps the product by " + std::to_string(v) + " mm^3 (the piece has " + std::to_string(planToCheck.halves[i].facts.volumeMm3) + " mm^3 as built and " +
                             std::to_string(readBack[i]->volume()) + " mm^3 read back; with its coordinates rounded to single precision it is " + (single.watertight && single.manifold ? "still a closed manifold" : "no longer a closed manifold") + ")";
              }
              for (std::size_t j = i + 1; j < readBack.size() && unreadable.empty(); ++j)
                if (const double v = overlapOf(readBack[i], readBack[j]); v >= 5e-2 && overlapThicknessMm > kPieceFilmMm) unreadable = "working pieces " + std::to_string(i) + " and " + std::to_string(j) + " overlap by " + std::to_string(v) + " mm^3 (in x " + std::to_string(overlapBounds.min.x) + " to " + std::to_string(overlapBounds.max.x) + ", y " + std::to_string(overlapBounds.min.y) + " to " + std::to_string(overlapBounds.max.y) + ", z " + std::to_string(overlapBounds.min.z) + " to " + std::to_string(overlapBounds.max.z) + ", mean thickness " + std::to_string(overlapThicknessMm) + " mm)";
            }
          } catch (const CodedError& error) {
            if (isJobStop(error)) throw;
            unreadable = std::string("the pieces could not be read back: ") + error.what();
          }
        return unreadable;
      };
      SideCoreSplit split;
      std::string tried;
      // The directions to pair: the census pair, then the product's own flat-face directions and principal axes (holes are mostly drilled square to a flat face
      // and a plug leaves only along its exact axis, which a sampled census direction rarely is). Each u (A) with each v (the core), either sense of v.
      std::vector<Point3> candidates;
      for (const V3& d : structuralAxes(tris, seed.sourceMesh.positions, profile.structuralFaceShare)) candidates.push_back({d[0], d[1], d[2]});
      const std::size_t structuralCandidates = candidates.size();
      candidates.push_back(coverage.best.first);
      candidates.push_back(coverage.best.second);
      const auto parallel = [](const Point3& x, const Point3& y) { return std::fabs(x.x * y.x + x.y * y.y + x.z * y.z) > 0.99; };
      std::vector<Point3> distinct;
      std::size_t structuralDistinct = 0;  // how many of `distinct` are the product's own flat-face and principal directions (they come first)
      for (std::size_t k = 0; k < candidates.size(); ++k) {
        const Point3& c = candidates[k];
        const double len = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
        const Point3 unitC{c.x / len, c.y / len, c.z / len};
        if (std::none_of(distinct.begin(), distinct.end(), [&](const Point3& d) { return parallel(d, unitC); }) && distinct.size() < 6) distinct.push_back(unitC);
        if (k + 1 == structuralCandidates) structuralDistinct = distinct.size();
      }
      // Step 053: two halves that leave in two different directions, A first and then B, made exactly from the product's surface: tried for the pairs of these directions before a side core is, since
      // two pieces are fewer than three. Each pair is built in full and held to the same release checks; nothing is delivered that does not pass them and the read-back.
      // A mold the census finds trapped for every pair of directions (more than 0.05% of it in no pair's reach) cannot be freed by two halves either: halves that leave in two directions are a pair of directions.
      const bool censusAllowsAPair = !(coverage.ran && coverage.best.trappedMm3 > 0.0005 * coverage.moldVolumeMm3);  // measured: products two halves free show 0 for their best pair; blocks that need three directions 0.1 to 0.3 %
      if (coverage.ran) searchLog.push_back("census pair for two halves in two directions: " + std::to_string(coverage.best.trappedMm3) + " mm^3 of " + std::to_string(coverage.moldVolumeMm3) + " mm^3 of mold trapped (" + std::to_string(100 * coverage.best.trappedMm3 / std::max(1.0, coverage.moldVolumeMm3)) + " %)");
      if (profile.allowOrderedHalves && censusAllowsAPair) {
        emit("choosing_seam", "building two halves that leave in two different directions");
        int orderedAttempts = 0;
        const double orderedStart = elapsed();
        std::string orderedTried;
        // The pairs, in the order tried: the product's own directions with one another first (a mold turned any way has its faces and holes square to its own axes, so the pair is among these), each direction in
        // either sense for A and for B, then the pairs that involve the census's sampled directions.
        {
          std::string list;
          for (std::size_t k = 0; k < distinct.size(); ++k) list += (list.empty() ? "" : "; ") + std::string(k < structuralDistinct ? "own " : "census ") + axisText(toV3(distinct[k]));
          searchLog.push_back("directions paired for two halves in two directions: " + list);
        }
        struct OrderedPair { Point3 first, second; };
        std::vector<OrderedPair> orderedPairs;
        // In the order tried: by the larger place of the two directions in the list (the list is the product's own flat-face directions first, then its principal axes, then the census's), so the first
        // three directions (a turned block's three face normals) are paired with one another in every sense before any later direction is used; the pair a mold needs is almost always among those.
        for (std::size_t reach = 1; reach < distinct.size(); ++reach)
          for (std::size_t i = 0; i < distinct.size(); ++i)
            for (std::size_t j = 0; j < distinct.size(); ++j) {
              if (i == j || std::max(i, j) != reach || parallel(distinct[i], distinct[j])) continue;
              for (const double senseA : {1.0, -1.0})
                for (const double senseB : {1.0, -1.0})
                  orderedPairs.push_back({{senseA * distinct[i].x, senseA * distinct[i].y, senseA * distinct[i].z}, {senseB * distinct[j].x, senseB * distinct[j].y, senseB * distinct[j].z}});
            }
        for (const OrderedPair& pair : orderedPairs) {
          if (orderedAttempts >= 32 || elapsed() - orderedStart > 40000 || !canStart()) break;
          ++orderedAttempts;
          const Point3 second = pair.second;
          const double attemptStart = elapsed();
          BuildResult ordered = buildOrdered(exact, seed, profile, toV3(pair.first), toV3(second), policy.booleanToleranceMm, planeTol, hooks, emit);
          const std::string what = "halves along " + axisText(toV3(pair.first)) + " then " + axisText(toV3(second));
          searchLog.push_back("ordered " + what + " [" + std::to_string(static_cast<long long>(elapsed() - attemptStart)) + " ms] -> " + (ordered.plan ? std::string("success") : ordered.failure ? std::string(masterOutcomeCodeName(ordered.failure->code)) + "/" + ordered.failure->subcode + ": " + ordered.failure->message.substr(0, 700) : std::string("no result")));
          if (ordered.plan) {
            const std::string unreadable = readBackProblem(*ordered.plan);
            if (unreadable.empty()) {
              emit("finalizing", "publishing the masters");
              return noted(makeMasterOutcome(std::move(*ordered.plan), elapsed()));
            }
            searchLog.push_back("ordered " + what + " was built and verified in double precision but fails read back in single precision: " + unreadable);
          }
          if (ordered.failure && ordered.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*ordered.failure), elapsed());
          if (orderedTried.size() < 500) orderedTried += (orderedTried.empty() ? "" : " | ") + what + ": " + (ordered.failure ? ordered.failure->subcode : std::string("not delivered"));
        }
        if (orderedAttempts > 0) searchLog.push_back(std::to_string(orderedAttempts) + " pair(s) of directions tried for two halves that leave in two directions: " + orderedTried);
      }
      int attempts = 0;
      const double sideCoreStart = elapsed();
      bool halfAFails = false;  // A does not depend on the core's direction: once it fails along a u, no v helps
      std::vector<char> halfAFailsAlong(distinct.size(), 0);
      for (std::size_t i = 0; i < distinct.size() && !split.valid; ++i) {
        halfAFails = false;
        for (std::size_t j = 0; j < distinct.size() && !split.valid && !halfAFails; ++j) {
          if (i == j || parallel(distinct[i], distinct[j])) continue;
          for (const double sense : {1.0, -1.0}) {
            if (split.valid || halfAFails || attempts >= 24 || elapsed() - sideCoreStart > 60000) break;
            ++attempts;
            split = analyzeSideCore(exact, seed.sourceMesh.positions, seed.sourceMesh.indices, moldMargin, policy.booleanToleranceMm, distinct[i], {sense * distinct[j].x, sense * distinct[j].y, sense * distinct[j].z}, hooks, planeTol);
            if (!split.valid && tried.size() < 700) tried += (tried.empty() ? "" : " | ") + split.note;
            halfAFails = !split.valid && split.note.rfind("half A does not leave", 0) == 0;
            if (halfAFails) halfAFailsAlong[i] = 1;
          }
        }
      }
      // More than one direction for the cores: when no single direction frees them all, each core may leave along its own (the product's other directions, either way), in an order in which none is in
      // another's way. Half A and half B are what they were; only the cores' directions are chosen among.
      if (!split.valid && profile.allowSideCores && profile.allowMultiDirectionCores) {
        int multiAttempts = 0;
        const double multiStageStart = elapsed();
        for (std::size_t i = 0; i < distinct.size() && !split.valid; ++i) {
          if (halfAFailsAlong[i]) continue;
          std::vector<Point3> vs;
          for (std::size_t j = 0; j < distinct.size(); ++j) {
            if (i == j || parallel(distinct[i], distinct[j])) continue;
            for (const double sense : {1.0, -1.0}) vs.push_back({sense * distinct[j].x, sense * distinct[j].y, sense * distinct[j].z});
          }
          if (vs.size() < 4) continue;  // a single direction (two senses) was tried above
          if (multiAttempts >= 6 || elapsed() - sideCoreStart > 60000 || elapsed() - multiStageStart > 30000 || !canStart()) break;
          ++multiAttempts;
          const double multiStart = elapsed();
          split = analyzeSideCores(exact, seed.sourceMesh.positions, seed.sourceMesh.indices, moldMargin, policy.booleanToleranceMm, distinct[i], vs, hooks, planeTol);
          if (!split.valid && tried.size() < 900) tried += (tried.empty() ? "" : " | ") + std::string("cores in several directions along ") + std::to_string(vs.size()) + " candidates [" + std::to_string(static_cast<long long>(elapsed() - multiStart)) + " ms]: " + split.note;
        }
        if (multiAttempts > 0) searchLog.push_back(std::to_string(multiAttempts) + " half A direction(s) tried with the cores free to leave along different directions" + (split.valid ? ": " + split.note : std::string()));
      }
      if (!split.valid) tried = std::to_string(attempts) + " direction pair(s) tried: " + tried;
      if (split.valid && profile.allowSideCores) {
        emit("choosing_seam", "building the three-piece mold");
        std::vector<V3> coreWays;  // the distinct directions the cores leave along, in the order they come out
        for (const Point3& d : split.coreDirections) {
          const V3 dv = toV3(d);
          if (std::none_of(coreWays.begin(), coreWays.end(), [&](const V3& w) { return w[0] * dv[0] + w[1] * dv[1] + w[2] * dv[2] > 1 - 1e-9; })) coreWays.push_back(dv);
        }
        BuildResult built = coreWays.size() > 1 ? buildThreePiece(exact, seed, profile, toV3(split.a), coreWays, policy.booleanToleranceMm, planeTol, hooks, emit)
                                                : buildThreePiece(exact, seed, profile, toV3(split.a), toV3(split.core), policy.booleanToleranceMm, planeTol, hooks, emit);
        searchLog.push_back("three-piece mold: " + split.note + " -> " + (built.plan ? std::string("success") : built.failure ? std::string(masterOutcomeCodeName(built.failure->code)) + "/" + built.failure->subcode + ": " + built.failure->message.substr(0, 200) : std::string("no result")));
        if (built.plan) {
          // The pieces were built and checked in double precision; what is delivered is read by consumers (the viewer, the slicer, the file export, the reference's kernel)
          // in single precision, where a layer of picometres or a triangle of 1e-17 mm^2 is not what it was. The delivered pieces are read back in the engine the
          // process was given and must still leave the product alone and one another: a plan that does not is not delivered.
          const std::string unreadable = readBackProblem(*built.plan);
          if (unreadable.empty()) {
            emit("finalizing", "publishing the masters");
            return noted(makeMasterOutcome(std::move(*built.plan), elapsed()));
          }
          built.plan.reset();
          built.failure = failureOf(MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the three-piece mold was built and verified in double precision, but read back in single precision it fails: " + unreadable + ". Not delivered.", {}, "readback_overlap");
        }
        if (built.failure && built.failure->subcode == "kernel_stalled") return makeMasterFailure(std::move(*built.failure), elapsed());
        none.subcode = "needs_side_core";
        none.message = "this product cannot be released by two cast halves; a three-piece mold with a side core passed the first check (" + split.note + ") but could not be built: " + (built.failure ? built.failure->message : std::string("no result")) + " " + none.message;
      } else if (split.valid) {
        none.subcode = "needs_side_core";
        none.message = "this product cannot be released by two cast halves, but a three-piece mold can: " + split.note + " Side cores are switched off in the process settings, so nothing was built. " + none.message;
        searchLog.push_back("side core: " + split.note);
      } else {
        none.diagnostics.push_back("side core: a three-piece split along the census directions did not hold: " + tried);
        searchLog.push_back("side core: not valid: " + tried);
      }
    }
    if (witnessed) {
      none.message = "mold is trapped for every pair of release directions sampled by the census: a witnessed obstruction under translation release (evidence at the census resolution, which leans toward 'free'; not a proof for every motion). " + none.message;
      if (std::isfinite(coverage.trappedBounds.min.x)) none.region = coverage.trappedBounds;
    }
    searchLog.push_back(scheduleLine());
    for (const std::string& line : searchLog) none.diagnostics.push_back("search: " + line);
    return makeMasterFailure(std::move(none), elapsed());
  }
  MasterFailure f = *lastFailure;
  f.diagnostics.insert(f.diagnostics.end(), curvedDiagnostics.begin(), curvedDiagnostics.end());
  searchLog.push_back(scheduleLine());
  for (const std::string& line : searchLog) f.diagnostics.push_back("search: " + line);
  f.diagnostics.push_back("constructed " + std::to_string(constructed) + " flat and " + std::to_string(curvedConstructed) + " curved candidate(s).");
  return makeMasterFailure(std::move(f), elapsed());
}

namespace {


/// Far-off models are planned in a frame at their own centre (kLocalFrameBeyondMm); the shift is by whole millimetres, so subtracting it is exact.
std::array<double, 3> localFrameOrigin(const MasterSeedSnapshot& seed) {
  const std::size_t vc = seed.sourceMesh.positions.size() / 3;
  if (vc == 0) return {0, 0, 0};
  const Bounds3 b = boundsOfPositions(seed.sourceMesh.positions, vc);
  std::array<double, 3> c{std::round(0.5 * (b.min.x + b.max.x)), std::round(0.5 * (b.min.y + b.max.y)), std::round(0.5 * (b.min.z + b.max.z))};
  if (!(std::max({std::fabs(c[0]), std::fabs(c[1]), std::fabs(c[2])}) > kLocalFrameBeyondMm) || !std::isfinite(c[0] + c[1] + c[2])) return {0, 0, 0};
  return c;
}

void shiftBounds(Bounds3& b, const std::array<double, 3>& by) {
  b.min = {b.min.x + by[0], b.min.y + by[1], b.min.z + by[2]};
  b.max = {b.max.x + by[0], b.max.y + by[1], b.max.z + by[2]};
}

/// Puts everything that is expressed in the model's frame back where the model is. The masters themselves are in their print frames and do not move.
void returnToModelFrame(MasterMoldOutcome& outcome, const std::array<double, 3>& c) {
  if (outcome.failure && outcome.failure->region) shiftBounds(*outcome.failure->region, c);
  if (!outcome.plan) return;
  for (VirtualWorkingHalf& half : outcome.plan->halves) {
    for (std::size_t i = 0; i < half.mesh.positions.size(); ++i) half.mesh.positions[i] += c[i % 3];
    shiftBounds(half.facts.bounds, c);
  }
  for (MasterTool& tool : outcome.plan->masters)  // column-major 4x4: print = A (model - c) + t, so the translation becomes t - A c
    for (std::size_t r = 0; r < 3; ++r) tool.printFromModel[12 + r] -= tool.printFromModel[r] * c[0] + tool.printFromModel[4 + r] * c[1] + tool.printFromModel[8 + r] * c[2];
  MasterSeam& seam = outcome.plan->seam;
  if (seam.kind != "height-field") seam.planeOffsetMm += seam.pullAxis.x * c[0] + seam.pullAxis.y * c[1] + seam.pullAxis.z * c[2];
  const std::string shift = "(" + fmt(c[0]) + ", " + fmt(c[1]) + ", " + fmt(c[2]) + ")";
  outcome.plan->searchLog.insert(outcome.plan->searchLog.begin(), "planned in a frame at the model's centre; coordinates in this log and in the notes are the model's minus " + shift + " mm");
}

}  // namespace

MasterMoldOutcome planTwoPartMasters(IMeshGeometryEngine& engine, const MasterSeedSnapshot& input, const MasterProcessProfile& profile, const MasterMoldEngineHooks& hooks) {
  const auto started = std::chrono::steady_clock::now();
  const std::array<double, 3> origin = localFrameOrigin(input);
  const bool shifted = origin != std::array<double, 3>{0, 0, 0};
  MasterSeedSnapshot local;
  if (shifted) {
    local = input;
    for (const float c : input.sourceMesh.positions) local.coordinateScaleMm = std::max(local.coordinateScaleMm, std::fabs(static_cast<double>(c)));
    for (std::size_t i = 0; i < local.sourceMesh.positions.size(); ++i) local.sourceMesh.positions[i] = static_cast<float>(static_cast<double>(local.sourceMesh.positions[i]) - origin[i % 3]);
    shiftBounds(local.sourceBounds, {-origin[0], -origin[1], -origin[2]});
    shiftBounds(local.sourceMesh.bounds, {-origin[0], -origin[1], -origin[2]});
  }
  const MasterSeedSnapshot& seed = shifted ? local : input;
  std::string stage = "analyzing_geometry";
  MasterMoldEngineHooks tracked = hooks;
  tracked.onStage = [&](const MasterMoldProgressStage& s) {
    stage = s.detail ? s.stage + " (" + *s.detail + ")" : s.stage;
    if (hooks.onStage) hooks.onStage(s);
  };
  const auto limited = [&](const std::string& what, const char* subcode) {
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return makeMasterFailure(failureOf(MasterOutcomeCode::ResourceLimit, MasterReleaseStage::None,
                                       what + " after " + fmt(ms / 1000) + " s while " + stage +
                                           ". The search was not finished: this says nothing about whether the product can be molded.",
                                       {}, subcode),
                             ms);
  };
  try {
    MasterMoldOutcome outcome = planWithinBudget(engine, seed, profile, tracked);
    if (shifted) returnToModelFrame(outcome, origin);
    return outcome;
  } catch (const CodedError& error) {
    if (error.code() == "deadline") return limited("the time budget ran out", "deadline");
    if (error.code() == "memory") return limited("the memory budget ran out", "memory");
    throw;
  } catch (const std::bad_alloc&) {
    return limited("memory ran out", "memory");
  }
}
}  // namespace craft
