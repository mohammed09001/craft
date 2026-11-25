#include "master/MasterEngine.h"

#include <chrono>

#include "master/MasterTwoPart.h"

namespace craft {

namespace {
// Cutting is a last resort and must leave the application's own time limit (15 minutes) for the pieces still being planned: no new piece is started after this.
constexpr double kPieceBudgetMs = 700000;
constexpr int kMaxCutDepth = 3;  // at most eight pieces

std::string pieceId(const std::string& id) { return id.rfind("whole.", 0) == 0 ? id.substr(6) : id; }
}  // namespace

MasterMoldOutcome runMasterMoldEngine(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterMoldEngineHooks& hooks) {
  const auto started = std::chrono::steady_clock::now();
  const auto elapsed = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); };

  // One pair of masters for the whole model when that works (the usual case and the only one before pieces existed); otherwise the model is cut up.
  std::vector<MasterPiece> pieces = planMasterPieces(engine, seed, seed.processProfile, hooks, kMaxCutDepth, kPieceBudgetMs);
  if (pieces.size() == 1) return std::move(pieces.front().outcome);

  std::size_t firstOk = pieces.size();
  std::size_t planned = 0;
  for (std::size_t i = 0; i < pieces.size(); ++i)
    if (pieces[i].outcome.success()) {
      if (firstOk == pieces.size()) firstOk = i;
      ++planned;
    }

  if (planned == 0) {
    MasterFailure failure = pieces.empty() ? MasterFailure{MasterOutcomeCode::InternalError, MasterReleaseStage::None, "no piece of the model was planned.", {}}
                                           : pieces.front().outcome.failure.value_or(MasterFailure{MasterOutcomeCode::InternalError, MasterReleaseStage::None, "no piece of the model was planned.", {}});
    failure.diagnostics.insert(failure.diagnostics.begin(), "The model was cut into " + std::to_string(pieces.size()) + " pieces and none of them could be planned either.");
    for (const MasterPiece& piece : pieces)
      if (piece.outcome.failure) failure.diagnostics.push_back("piece " + pieceId(piece.id) + ": " + piece.outcome.failure->message);
    return makeMasterFailure(std::move(failure), elapsed());
  }

  MasterMoldPlan lead = *pieces[firstOk].outcome.plan;
  lead.warnings.insert(lead.warnings.begin(), "One pair of masters cannot cast this model, so it was cut into " + std::to_string(pieces.size()) + " pieces with flat solid cut faces; " + std::to_string(planned) +
                                                  " of them have their own pair of masters" + (planned < pieces.size() ? " and the others could not be planned (see the piece list)." : "."));
  MasterMoldOutcome outcome = makeMasterOutcome(std::move(lead), elapsed());
  if (!outcome.success()) return outcome;
  for (MasterPiece& piece : pieces) {
    MasterPiecePlan entry;
    entry.id = pieceId(piece.id);
    entry.bounds = piece.bounds;
    if (piece.outcome.success()) entry.plan = std::move(*piece.outcome.plan);
    else entry.failureMessage = piece.outcome.failure ? piece.outcome.failure->message : std::string("this piece could not be planned.");
    outcome.pieces.push_back(std::move(entry));
  }
  return outcome;
}

}  // namespace craft
