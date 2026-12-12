#pragma once

// The layers of "is this usable" (step 021), common to the direct Mold tool and the Master Mold tool. A mesh and a job can fail at four different levels, and a message that says only "invalid" hides
// which, and so what to do about it:
//
//   InputRepresentation      the numbers are not a triangle mesh at all: nothing to read, an index outside the vertex list, a coordinate that is not finite, a transform that cannot be applied.
//                            Nothing is wrong with the shape; the data is unusable. Fix: re-export.
//   ClosedSolid              it is a triangle mesh and not a closed, consistently wound, manifold solid with volume: an open boundary, an edge used by more than two faces, a flipped face, a
//                            surface that crosses itself, a component without volume. Fix: repair the model (a tool may repair some of this itself and must then say so).
//   ManufacturingFeasibility it is a closed solid and the tool's rules for making something from it do not hold: a printer too small, a wall too thin, no place for an inlet, keys that do not fit.
//                            Fix: change the product, the profile or the printer.
//   PlannerFailure           it is valid and feasible as far as is known and the tool did not get an answer: the search found nothing within its bounds, a time or memory limit stopped it, the
//                            geometry kernel failed, a self-check was violated. NOT a statement about the model.
//
// What each layer holds is the tool's own business: the codes below are each tool's, kept as they are, and this header says which layer a code is in. The rules (what a tool repairs, what it refuses,
// what it warns of) are not shared and are not meant to be: direct Mold repairs a small triangular hole, Master Mold refuses it; Mold audits overlapping components, Master Mold audits the surface
// crossing itself. `tst_validity_layers` runs the same defective meshes through both and pins where they agree and where they differ.

#include <string>

namespace craft {

enum class ValidityLayer { InputRepresentation, ClosedSolid, ManufacturingFeasibility, PlannerFailure, Unknown };

const char* validityLayerName(ValidityLayer layer);

/// The layer of an issue code of the direct Mold tool's part-solid validation (`part_solid_*`), or Unknown for a code that is not in the table.
ValidityLayer layerOfMoldPartSolidCode(const std::string& code);

/// The layer of an issue code of the Master Mold tool's mesh preflight.
ValidityLayer layerOfMasterPreflightCode(const std::string& code);

/// The layer of a Master Mold failure: its outcome code name (`invalid_input`, `no_feasible_plan`, ...) and its subcode.
ValidityLayer layerOfMasterFailure(const std::string& outcomeCodeName, const std::string& subcode);

}  // namespace craft
