#include "master/MasterPieces.h"

#include <chrono>

namespace craft {

bool MasterPiecesOutcome::success() const {
  if (whole.success()) return true;
  if (pieces.empty()) return false;
  for (const MasterPiecePlan& p : pieces)
    if (!p.outcome.success()) return false;
  return true;
}

MasterPiecesOutcome planWithPieces(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile, const MasterMoldEngineHooks& hooks,
                                   const SplitOptions& options, bool tryWholeFirst, int onlyPiece) {
  const auto started = std::chrono::steady_clock::now();
  const auto since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
  MasterPiecesOutcome out;
  if (tryWholeFirst) out.whole = planTwoPartMasters(engine, seed, profile, hooks);
  else out.whole = makeMasterFailure(MasterFailure{MasterOutcomeCode::NoFeasiblePlan, MasterReleaseStage::None, "the whole-product attempt was skipped.", {}, "search_exhausted", std::nullopt}, 0);
  if (out.whole.success()) {
    out.totalMs = since(started);
    out.note = "the product plans whole; no cut";
    return out;
  }
  // Only the failures a cut can cure are cut: not a refused source, not a printer-volume limit, not an internal error.
  const MasterOutcomeCode code = out.whole.code;
  if (code != MasterOutcomeCode::NoFeasiblePlan && code != MasterOutcomeCode::WitnessedObstruction && code != MasterOutcomeCode::BlockedRelease &&
      code != MasterOutcomeCode::UnresolvedVerification) {
    out.totalMs = since(started);
    out.note = std::string("not cut: the whole product ended in ") + masterOutcomeCodeName(code) + ", which cutting cannot cure";
    return out;
  }
  out.proposal = proposeSplit(seed.sourceMesh.positions, seed.sourceMesh.indices, hooks, options);
  if (!out.proposal.ran || out.proposal.cuts == 0) {
    out.totalMs = since(started);
    out.note = "no cut was found that reduces the trapped mold (" + out.proposal.note + ")";
    return out;
  }
  out.cutNeeded = true;

  MeshPayload whole;
  whole.positions.assign(seed.sourceMesh.positions.begin(), seed.sourceMesh.positions.end());
  whole.indices = seed.sourceMesh.indices;
  const SolidPtr solid = engine.solidFromMesh(whole, 1e-4, "Product to cut");
  for (const SplitRegion& region : out.proposal.regions) {
    if (hooks.cancel.isCancelled()) throw CodedError("cancelled", "Master Mold generation was cancelled.");
    if (onlyPiece >= 0 && static_cast<std::size_t>(onlyPiece) != out.pieces.size()) {  // a probe of one piece: the others are left out
      out.pieces.emplace_back();
      out.pieces.back().region = region;
      out.pieces.back().outcome = makeMasterFailure(MasterFailure{MasterOutcomeCode::InternalError, MasterReleaseStage::None, "not planned (probe of another piece).", {}, "", std::nullopt}, 0);
      continue;
    }
    MasterPiecePlan piece;
    piece.region = region;
    const auto cutStart = std::chrono::steady_clock::now();
    SolidPtr current = solid;
    for (const auto& [plane, above] : region.sides) {
      const auto halves = engine.splitByPlane(current, plane.normal, plane.offset);
      current = above ? halves.first : halves.second;
      if (!current || current->isEmpty()) break;
    }
    piece.cutMs = since(cutStart);
    if (!current || current->isEmpty()) {
      piece.outcome = makeMasterFailure(MasterFailure{MasterOutcomeCode::ConstructionFailure, MasterReleaseStage::None, "the cut left this piece empty.", {}, "kernel", std::nullopt}, 0);
      out.pieces.push_back(std::move(piece));
      continue;
    }
    const MeshPayload mesh = engine.meshFromSolid(current, {}, "Piece");
    piece.mesh = mesh;
    MasterSeedSnapshot pieceSeed = seed;
    pieceSeed.sourceMesh.positions.assign(mesh.positions.begin(), mesh.positions.end());
    pieceSeed.sourceMesh.indices = mesh.indices;
    pieceSeed.seedId += "#piece" + std::to_string(out.pieces.size() + 1);
    const auto planStart = std::chrono::steady_clock::now();
    piece.outcome = planTwoPartMasters(engine, pieceSeed, profile, hooks);
    piece.planMs = since(planStart);
    out.pieces.push_back(std::move(piece));
  }
  out.totalMs = since(started);
  out.note = std::to_string(out.proposal.cuts) + " cut(s), " + std::to_string(out.pieces.size()) + " piece(s); " + out.proposal.note;
  return out;
}

}  // namespace craft
