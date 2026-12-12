#include "geometry/ValidityLayers.h"

#include <map>

namespace craft {

const char* validityLayerName(ValidityLayer layer) {
  switch (layer) {
    case ValidityLayer::InputRepresentation: return "input representation";
    case ValidityLayer::ClosedSolid: return "closed solid";
    case ValidityLayer::ManufacturingFeasibility: return "manufacturing feasibility";
    case ValidityLayer::PlannerFailure: return "planner failure";
    case ValidityLayer::Unknown: break;
  }
  return "unknown";
}

ValidityLayer layerOfMoldPartSolidCode(const std::string& code) {
  static const std::map<std::string, ValidityLayer> table{
      {"part_solid_empty", ValidityLayer::InputRepresentation},
      {"part_solid_indices_invalid", ValidityLayer::InputRepresentation},
      {"part_solid_non_finite_vertex", ValidityLayer::InputRepresentation},
      {"part_solid_triangle_reference_invalid", ValidityLayer::InputRepresentation},
      {"part_solid_transform_invalid", ValidityLayer::InputRepresentation},
      {"part_solid_degenerate_faces_removed", ValidityLayer::ClosedSolid},
      {"part_solid_duplicate_faces_removed", ValidityLayer::ClosedSolid},
      {"part_solid_opposite_duplicate_faces", ValidityLayer::ClosedSolid},
      {"part_solid_hole_repair_orientation_failed", ValidityLayer::ClosedSolid},
      {"part_solid_hole_repair_invalid", ValidityLayer::ClosedSolid},
      {"part_solid_triangular_holes_repaired", ValidityLayer::ClosedSolid},
      {"part_solid_open_mesh", ValidityLayer::ClosedSolid},
      {"part_solid_non_manifold", ValidityLayer::ClosedSolid},
      {"part_solid_inconsistent_winding", ValidityLayer::ClosedSolid},
      {"part_solid_bow_tie_vertex", ValidityLayer::ClosedSolid},
      {"part_solid_overlapping_components", ValidityLayer::ClosedSolid},
      {"part_solid_zero_volume_component", ValidityLayer::ClosedSolid},
      {"part_solid_multiple_components", ValidityLayer::ClosedSolid},
      {"part_solid_audit_budget_exceeded", ValidityLayer::PlannerFailure}};  // the check could not finish: a limit of the tool, not a property of the model
  const auto it = table.find(code);
  return it == table.end() ? ValidityLayer::Unknown : it->second;
}

ValidityLayer layerOfMasterPreflightCode(const std::string& code) {
  static const std::map<std::string, ValidityLayer> table{{"non_finite_geometry", ValidityLayer::InputRepresentation},
                                                          {"duplicate_face", ValidityLayer::ClosedSolid},
                                                          {"open_boundary_edge", ValidityLayer::ClosedSolid},
                                                          {"non_manifold_edge", ValidityLayer::ClosedSolid},
                                                          {"inconsistent_winding", ValidityLayer::ClosedSolid},
                                                          {"disconnected_component", ValidityLayer::ClosedSolid},
                                                          {"invalid_volume", ValidityLayer::ClosedSolid},
                                                          {"self_intersection", ValidityLayer::ClosedSolid},
                                                          {"surface_contact", ValidityLayer::ClosedSolid},
                                                          {"self_intersection_check_limited", ValidityLayer::PlannerFailure}};
  const auto it = table.find(code);
  return it == table.end() ? ValidityLayer::Unknown : it->second;
}

ValidityLayer layerOfMasterFailure(const std::string& outcomeCodeName, const std::string& subcode) {
  if (outcomeCodeName == "invalid_input") return subcode == "preflight_incomplete" ? ValidityLayer::PlannerFailure : ValidityLayer::ClosedSolid;
  if (outcomeCodeName == "no_feasible_plan" || outcomeCodeName == "witnessed_obstruction" || outcomeCodeName == "blocked_release" || outcomeCodeName == "unresolved_verification" || outcomeCodeName == "internal_error")
    return ValidityLayer::PlannerFailure;
  if (outcomeCodeName == "resource_limit") return subcode == "printer_volume" ? ValidityLayer::ManufacturingFeasibility : ValidityLayer::PlannerFailure;
  if (outcomeCodeName == "construction_failure") {
    if (subcode == "no_inlet" || subcode == "registration_keys") return ValidityLayer::ManufacturingFeasibility;  // "not_single_closed_solid" is the planner's own output failing its check: below
    return ValidityLayer::PlannerFailure;  // kernel, partition, seam_field, ...
  }
  return ValidityLayer::Unknown;
}

}  // namespace craft
