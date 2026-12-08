// Step 021: the same defective meshes through both tools' input validation (direct Mold's `validateAndPreparePartSolid`, Master Mold's `runMeshPreflight`), each outcome placed in a validity layer
// (core/geometry/ValidityLayers.h). Pinned: the layer the two tools agree on for every defect, and the differences in what they do about it (repair, refuse, warn), which are the tools' own rules and
// are meant to differ. Also pinned: every code of both validators and every Master failure code has a layer.

#include <QtTest>

#include <set>

#include "geometry/ValidityLayers.h"
#include "master/MasterContract.h"
#include "master/MasterPlanning.h"
#include "master/MeshRepair.h"
#include "master/PlannerCommon.h"
#include "mold/PartSolid.h"
#include "MasterFixtureMeshes.h"

using namespace craft;
using namespace craft::fixtures;

namespace {

struct Mesh {
  std::vector<double> p;
  std::vector<std::uint32_t> i;
};

Mesh baseSolid() {
  const MeshPayload m = cylinder(10, 20, 24);
  return {std::vector<double>(m.positions.begin(), m.positions.end()), std::vector<std::uint32_t>(m.indices.begin(), m.indices.end())};
}

struct Verdict {
  bool usable = false;
  bool repaired = false;  // the tool repaired it and says so (Master Mold: the repair that moves no point, as the planner does before it judges the preflight)
  std::set<ValidityLayer> blockerLayers, warningLayers;
  std::set<std::string> blockers, warnings;
};

Verdict moldVerdict(const Mesh& m) {
  const Bounds3 b = planner::boundsFromCorners(-20, -20, -5, 20, 20, 30);
  const PartSolidValidationResult r = validateAndPreparePartSolid(m.p, m.i, Transform{}, buildGeometryTolerancePolicy(b, 0));
  Verdict v;
  v.usable = r.ok;
  for (const Issue& x : r.blockers) {
    v.blockers.insert(x.reasonCode);
    v.blockerLayers.insert(layerOfMoldPartSolidCode(x.reasonCode));
  }
  for (const Issue& x : r.warnings) {
    v.warnings.insert(x.reasonCode);
    v.warningLayers.insert(layerOfMoldPartSolidCode(x.reasonCode));
  }
  return v;
}

Verdict masterVerdict(const Mesh& m) {
  const std::vector<float> p(m.p.begin(), m.p.end());
  MeshPreflightResult r = runMeshPreflight(p, m.i);
  Verdict v;
  // the planner's own order: defects whose repair moves no point (a face twice, a face turned inward) are repaired first and the preflight is run again
  if (std::any_of(r.issues.begin(), r.issues.end(), [](const MeshPreflightIssue& i) { return i.code == "duplicate_face" || i.code == "inconsistent_winding"; }))
    if (const auto fix = repairUnambiguousDefects(p, m.i)) {
      const MeshPreflightResult again = runMeshPreflight(p, fix->indices);
      if (std::none_of(again.issues.begin(), again.issues.end(), [](const MeshPreflightIssue& i) { return i.code == "duplicate_face" || i.code == "inconsistent_winding" || (i.severity == "error" && i.code != "self_intersection"); })) {
        r = again;
        v.repaired = true;
      }
    }
  v.usable = r.status != "invalid-for-master-mold";
  for (const MeshPreflightIssue& x : r.issues) {
    (x.severity == "error" ? v.blockers : v.warnings).insert(x.code);
    (x.severity == "error" ? v.blockerLayers : v.warningLayers).insert(layerOfMasterPreflightCode(x.code));
  }
  return v;
}

std::string join(const std::set<std::string>& s) {
  std::string out;
  for (const std::string& x : s) out += (out.empty() ? "" : ",") + x;
  return out.empty() ? "-" : out;
}

}  // namespace

class TstValidityLayers : public QObject {
  Q_OBJECT

 private slots:
  void everyCodeOfBothValidatorsHasALayer() {
    for (const char* code : {"part_solid_empty", "part_solid_indices_invalid", "part_solid_non_finite_vertex", "part_solid_triangle_reference_invalid", "part_solid_transform_invalid", "part_solid_degenerate_faces_removed",
                             "part_solid_duplicate_faces_removed", "part_solid_opposite_duplicate_faces", "part_solid_hole_repair_orientation_failed", "part_solid_hole_repair_invalid", "part_solid_triangular_holes_repaired",
                             "part_solid_open_mesh", "part_solid_non_manifold", "part_solid_inconsistent_winding", "part_solid_bow_tie_vertex", "part_solid_overlapping_components", "part_solid_zero_volume_component", "part_solid_multiple_components",
                             "part_solid_audit_budget_exceeded"})
      QVERIFY2(layerOfMoldPartSolidCode(code) != ValidityLayer::Unknown, code);
    for (const char* code : {"non_finite_geometry", "duplicate_face", "open_boundary_edge", "non_manifold_edge", "inconsistent_winding", "disconnected_component", "invalid_volume", "self_intersection", "surface_contact",
                             "self_intersection_check_limited"})
      QVERIFY2(layerOfMasterPreflightCode(code) != ValidityLayer::Unknown, code);
    for (const MasterOutcomeCode c : {MasterOutcomeCode::InvalidInput, MasterOutcomeCode::NoFeasiblePlan, MasterOutcomeCode::BlockedRelease, MasterOutcomeCode::UnresolvedVerification, MasterOutcomeCode::ResourceLimit,
                                      MasterOutcomeCode::InternalError, MasterOutcomeCode::WitnessedObstruction, MasterOutcomeCode::ConstructionFailure})
      QVERIFY2(layerOfMasterFailure(masterOutcomeCodeName(c), "") != ValidityLayer::Unknown, masterOutcomeCodeName(c));
    QCOMPARE(layerOfMasterFailure("invalid_input", "unrepairable"), ValidityLayer::ClosedSolid);
    QCOMPARE(layerOfMasterFailure("invalid_input", "preflight_incomplete"), ValidityLayer::PlannerFailure);
    QCOMPARE(layerOfMasterFailure("resource_limit", "printer_volume"), ValidityLayer::ManufacturingFeasibility);
    QCOMPARE(layerOfMasterFailure("resource_limit", "deadline"), ValidityLayer::PlannerFailure);
    QCOMPARE(layerOfMasterFailure("construction_failure", "no_inlet"), ValidityLayer::ManufacturingFeasibility);
    QCOMPARE(layerOfMasterFailure("construction_failure", "kernel"), ValidityLayer::PlannerFailure);
    QCOMPARE(layerOfMasterFailure("no_feasible_plan", "search_exhausted"), ValidityLayer::PlannerFailure);
  }

  void theSameDefectiveMeshesAreJudgedByBothToolsAndPlacedInTheSameLayer() {
    struct Row {
      const char* name;
      Mesh mesh;
      bool moldUsable, masterUsable;       // each tool's verdict, pinned
      ValidityLayer layer;                 // the layer both tools put the defect in (of the blockers; of the warnings when neither blocks)
    };
    std::vector<Row> rows;
    {
      rows.push_back({"a closed cylinder", baseSolid(), true, true, ValidityLayer::Unknown});
    }
    {
      Mesh m = baseSolid();
      m.p[4] = std::numeric_limits<double>::quiet_NaN();
      rows.push_back({"a NaN coordinate", m, false, false, ValidityLayer::InputRepresentation});
    }
    {
      Mesh m = baseSolid();
      m.i[5] = 100000;
      rows.push_back({"an index past the vertex list", m, false, false, ValidityLayer::InputRepresentation});
    }
    {
      Mesh m = baseSolid();
      m.i.resize(m.i.size() - 3 * 8);  // eight triangles missing: an open boundary of several faces
      rows.push_back({"eight faces missing (an open boundary)", m, false, false, ValidityLayer::ClosedSolid});
    }
    {
      Mesh m = baseSolid();
      m.i.resize(m.i.size() - 3);  // one triangle missing: a small triangular hole
      rows.push_back({"one face missing (a triangular hole)", m, true, false, ValidityLayer::ClosedSolid});  // Mold repairs it and says so; Master refuses
    }
    {
      Mesh m = baseSolid();
      std::swap(m.i[1], m.i[2]);  // one face flipped
      // AUDIT FINDING, answered by the owner with a warning: direct Mold's validation did not test that neighbouring faces agree on orientation, so a single flipped face passed with no blocker, no
      // warning and no repair. It now warns (`part_solid_inconsistent_winding`) and still accepts, as the reference does; Master Mold finds it (`inconsistent_winding`), repairs it without moving a
      // point and says so.
      rows.push_back({"one face flipped", m, true, true, ValidityLayer::Unknown});
    }
    {
      Mesh m = baseSolid();
      const std::uint32_t a = m.i[0], b = m.i[1], c = m.i[2];
      m.i.insert(m.i.end(), {a, b, c});  // the same face twice
      rows.push_back({"a face twice", m, true, true, ValidityLayer::Unknown});  // Mold drops it and warns; Master repairs it before it judges, and says so
    }
    {
      Mesh m = baseSolid();
      for (std::size_t k = 0; k < m.i.size(); k += 3) std::swap(m.i[k + 1], m.i[k + 2]);  // inside out
      rows.push_back({"inside out", m, true, false, ValidityLayer::ClosedSolid});  // Mold normalises the winding; Master refuses a solid of negative volume
    }
    {
      Mesh m = baseSolid();
      const std::uint32_t base = static_cast<std::uint32_t>(m.p.size() / 3);
      const Mesh other = baseSolid();
      for (std::size_t k = 0; k < other.p.size(); k += 3) m.p.insert(m.p.end(), {other.p[k] + 100, other.p[k + 1], other.p[k + 2]});
      for (const std::uint32_t x : other.i) m.i.push_back(base + x);
      rows.push_back({"two separate solids", m, true, true, ValidityLayer::ClosedSolid});  // both accept, with a warning
    }
    {
      Mesh m = baseSolid();
      const std::uint32_t base = static_cast<std::uint32_t>(m.p.size() / 3);
      const Mesh other = baseSolid();
      for (std::size_t k = 0; k < other.p.size(); k += 3) m.p.insert(m.p.end(), {other.p[k] + 6, other.p[k + 1], other.p[k + 2] + 6});
      for (const std::uint32_t x : other.i) m.i.push_back(base + x);
      rows.push_back({"two solids that cross", m, false, false, ValidityLayer::ClosedSolid});
    }
    qInfo("%-40s | %-34s | %-40s", "defect", "direct Mold (usable; blockers; warnings)", "Master Mold (usable; blockers; warnings)");
    for (const Row& r : rows) {
      const Verdict mo = moldVerdict(r.mesh), ma = masterVerdict(r.mesh);
      qInfo("%-40s | %s; %s; %s | %s; %s; %s", r.name, mo.usable ? "yes" : "no", join(mo.blockers).c_str(), join(mo.warnings).c_str(), ma.usable ? (ma.repaired ? "yes, repaired" : "yes") : "no", join(ma.blockers).c_str(), join(ma.warnings).c_str());
      QVERIFY2(mo.usable == r.moldUsable, (std::string(r.name) + ": direct Mold").c_str());
      if (std::string(r.name) == "one face flipped") QVERIFY(ma.repaired && layerOfMasterPreflightCode("inconsistent_winding") == ValidityLayer::ClosedSolid && mo.blockers.empty() && mo.warnings.count("part_solid_inconsistent_winding"));
      if (std::string(r.name) == "a face twice") QVERIFY(ma.repaired && mo.warnings.count("part_solid_duplicate_faces_removed"));
      QVERIFY2(ma.usable == r.masterUsable, (std::string(r.name) + ": Master Mold").c_str());
      for (const ValidityLayer l : mo.blockerLayers) QVERIFY2(l != ValidityLayer::Unknown, r.name);
      for (const ValidityLayer l : ma.blockerLayers) QVERIFY2(l != ValidityLayer::Unknown, r.name);
      if (r.layer != ValidityLayer::Unknown) {
        // where a tool blocks, the layer of what blocks is the one pinned; where it only warns, the warning is in that layer
        for (const Verdict* v : {&mo, &ma}) {
          const std::set<ValidityLayer>& ls = v->usable ? v->warningLayers : v->blockerLayers;
          if (ls.empty() && v->usable) continue;  // accepted with nothing said (see the audit findings): there is no finding to place
          QVERIFY2(!ls.empty() && *ls.begin() == r.layer && ls.size() == 1, (std::string(r.name) + ": " + (v == &mo ? "direct Mold" : "Master Mold") + " puts it in " + validityLayerName(ls.empty() ? ValidityLayer::Unknown : *ls.begin())).c_str());
        }
      }
    }
  }
};

QTEST_GUILESS_MAIN(TstValidityLayers)
#include "tst_validity_layers.moc"
