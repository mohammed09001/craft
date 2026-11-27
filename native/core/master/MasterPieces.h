#pragma once

// Masters for a product that no two rigid halves can mould whole: cut the PRODUCT apart where the split proposer says (MasterSplit.h), plan every piece on its own
// with the two-part planner, and report the pieces. Each piece keeps the two-rigid-masters contract; the pieces are joined after casting. A product that already
// plans whole is not cut.

#include <string>
#include <vector>

#include "master/MasterContract.h"
#include "master/MasterSplit.h"
#include "master/MasterTwoPart.h"
#include "IMeshGeometryEngine.h"

namespace craft {

struct MasterPiecePlan {
  SplitRegion region;          // the cuts that bound it (empty for the whole product)
  MeshPayload mesh;            // the piece as cut (the solid its masters were planned from)
  MasterMoldOutcome outcome;   // the two-part planner's result for this piece
  double planMs = 0;
  double cutMs = 0;
};

struct MasterPiecesOutcome {
  bool cutNeeded = false;
  SplitProposal proposal;      // the proposer's answer (ran only when the whole product did not plan)
  MasterMoldOutcome whole;     // the whole-product attempt
  std::vector<MasterPiecePlan> pieces;  // empty when the whole product planned
  bool success() const;        // the whole product planned, or every piece did
  double totalMs = 0;
  std::string note;
};

/// Throws CodedError("cancelled"). `seed` carries world-space positions (worldMeshFromSnapshot). `tryWholeFirst` false skips the whole-product attempt (when it is
/// already known to fail), and `onlyPiece` >= 0 plans just that piece: both are for development probes.
MasterPiecesOutcome planWithPieces(IMeshGeometryEngine& engine, const MasterSeedSnapshot& seed, const MasterProcessProfile& profile = MasterProcessProfile{},
                                   const MasterMoldEngineHooks& hooks = {}, const SplitOptions& options = SplitOptions{}, bool tryWholeFirst = true, int onlyPiece = -1);

}  // namespace craft
