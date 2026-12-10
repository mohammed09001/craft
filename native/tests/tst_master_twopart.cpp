// The planar fast path of the two-part Master Mold planner, on independently built fixtures.
//
// Every successful result is re-checked here with code that does not share the planner's verification: the returned halves are rebuilt from their
// meshes, must not overlap each other or the original model, are translated step by step along their release axis against the rest, and are mapped into
// each master's own print frame through the reported transform and checked against the printed master. Failure cases are built to be genuinely
// unmoldable with rigid halves (the trap is a cube pierced by three orthogonal holes), not tuned to the planner.

#include <QtTest>

#include <chrono>
#include <cmath>
#include <set>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "SideCoreFixtures.h"
#include "MasterIndependentCheck.h"
#include "TranslationClearance.h"
#include <QTemporaryDir>

#include <fstream>

#include "geometry/TriangleTree.h"
#include "geometry/MeshAnalysis.h"
#include "stl/Stl.h"
#include "tooling/MasterToolingExport.h"
#include "master/MasterContract.h"
#include "master/MasterPlanning.h"
#include "master/MasterCoverage.h"
#include "master/MasterTwoPart.h"
#include "master/MeshRepair.h"
#include "master/TriangleIntersection.h"
#include "master/PlannerCommon.h"
#include "master/MasterSideCore.h"

using namespace craft;

using namespace craft::fixtures;


class TstMasterTwoPart : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  /// Independent re-verification of a success; shares no code with the planner's sweep.
  void verifyIndependently(const MeshPayload& original, const MasterMoldOutcome& outcome) {
    const std::string why = independentCheck(*engine_, original, outcome);
    QVERIFY2(why.empty(), (why + " | " + describe(outcome)).c_str());
  }

  void runAndVerify(const MeshPayload& mesh, const std::string& name) {
    const auto started = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(mesh, name));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    qInfo("%s: %s in %.0f ms", name.c_str(), describe(o).c_str(), ms);
    verifyIndependently(mesh, o);
  }

 private slots:
  void axis_boxIsFeasibleAlongEachFaceNormal() {
    const MeshPayload b = box(20, 30, 40);
    const std::vector<float> pos(b.positions.begin(), b.positions.end());
    const PlanarAxisEvaluation z = evaluatePlanarAxis(pos, b.indices, {0, 0, 1}, 1e-6);
    QVERIFY(z.feasible);
    QCOMPARE(z.widthMm, 40.0);
    QVERIFY(!evaluatePlanarAxis(pos, b.indices, {1, 1, 1}, 1e-6).feasible);
  }
  void axis_spoolIsBlockedAlongItsAxisButFreeAcrossIt() {
    const MeshPayload s = lathe({{0, 0}, {10, 0}, {10, 3}, {4, 5}, {4, 10}, {10, 12}, {10, 15}, {0, 15}}, 48);
    const std::vector<float> pos(s.positions.begin(), s.positions.end());
    QVERIFY(!evaluatePlanarAxis(pos, s.indices, {0, 0, 1}, 1e-6).feasible);
    QVERIFY(evaluatePlanarAxis(pos, s.indices, {1, 0, 0}, 1e-6).feasible);
  }

  void box_succeeds() { runAndVerify(box(30, 20, 40), "box"); }
  void sphere_succeeds() { runAndVerify(sphere(25, 24, 48), "sphere"); }
  void cylinder_succeeds() { runAndVerify(cylinder(15, 40, 48), "cylinder"); }
  void search_theLogRecordsOrientationsOffsetsAndBuildsAndIsDeterministic() {
    const MeshPayload m = box(30, 20, 40);  // a flat seam is feasible on every face axis
    const MasterMoldOutcome a = planTwoPartMasters(*engine_, seedFor(m, "log"));
    const MasterMoldOutcome b = planTwoPartMasters(*engine_, seedFor(m, "log"));
    QVERIFY2(a.success() && b.success(), describe(a).c_str());
    const std::vector<std::string>& log = a.plan->searchLog;
    QVERIFY(log.size() >= 3);
    QVERIFY(log.front().find("orientations:") != std::string::npos);
    QVERIFY(std::any_of(log.begin(), log.end(), [](const std::string& l) { return l.find("offsets (score = 0.45 clearance + 0.35 seam + 0.20 balance)") != std::string::npos; }));
    QVERIFY(std::any_of(log.begin(), log.end(), [](const std::string& l) { return l.find("built candidate 1:") != std::string::npos && l.find("-> success") != std::string::npos; }));
    QCOMPARE(a.plan->searchLog, b.plan->searchLog);  // the same input explores the same candidates in the same order
  }
  void search_aSeamAwayFromTheMiddleOfTheOnlyFeasibleIntervalIsFound() {
    // A mushroom: a stem with a wide cap. Along its own axis the underside of the cap opposes half A's pull, so a flat seam must lie at or above the cap's
    // underside (z 20 to 28), well away from the part's centre of mass and middle; across the axis any offset is feasible. Whatever axis and offset the search
    // picks is re-verified independently by runAndVerify.
    runAndVerify(lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48), "mushroom");
  }
  /// A model stored as vertex and triangle counts, then positions and indices.
  static MeshPayload modelFixture(const char* name) {
    std::ifstream in(std::string(CRAFT_MODEL_FIXTURE_DIR) + "/" + name);
    std::size_t vertices = 0, triangles = 0;
    in >> vertices >> triangles;
    MeshPayload mesh;
    mesh.positions.resize(3 * vertices);
    mesh.indices.resize(3 * triangles);
    for (auto& value : mesh.positions) in >> value;
    for (std::uint32_t& index : mesh.indices) in >> index;
    if (!in) mesh = {};
    return mesh;
  }
  void search_aTiltedFlaredCupIsFoundAlongItsOwnAxisAndItsRimDoesNotPinchTheHalf() {
    // A flared cup in an arbitrary orientation. It separates only within a few degrees of its own axis, closer than a sampled direction comes, and its curved
    // seam runs onto the flat rim, which left zero-thickness membranes in a working half.
    const MeshPayload cup = modelFixture("flared_cup_tilted.mesh");
    QVERIFY(cup.triangleCount() > 0);
    runAndVerify(cup, "tilted flared cup");
  }
  void search_twoMergedBallsAreFoundByTheSweepSquareToTheirAxis() {
    // Two overlapping faceted balls in an arbitrary orientation. Nothing is trapped on any direction square to the line of centres, but a height-field seam
    // exists only near particular ones.
    const MeshPayload balls = modelFixture("merged_balls_tilted.mesh");
    QVERIFY(balls.triangleCount() > 0);
    runAndVerify(balls, "two merged balls");
  }
  void search_aRingWhoseVerticalWallIsTiltedByRoundingAloneIsReleased() {
    // A faceted ring with an odd number of tube segments, in an arbitrary orientation: its inner wall is parallel to the ring's axis, but the stored coordinates
    // leave it tilted by about 1e-5 rad against the motion, an overlap film thinner than the coordinates can express.
    const MeshPayload ring = modelFixture("ring_tilted.mesh");
    QVERIFY(ring.triangleCount() > 0);
    runAndVerify(ring, "tilted ring");
  }
  void release_aThinRimSeamThatCutsTooDeepIsNotCertified() {
    // A lens with a 1 mm rim and a wavy underside. The first seam found clears every release sweep as thin films, yet 0.013 mm^3 still overlaps once half B is
    // moved; it used to be reported as a success. Another release axis gives a seam that holds up.
    const MeshPayload lens = modelFixture("thin_rim_lens.mesh");
    QVERIFY(lens.triangleCount() > 0);
    runAndVerify(lens, "thin-rim lens");
  }
  void fidelity_theSampledDeviationIsNotTakenFromASheetWhereTheHalvesTouch() {
    // An ellipsoid-like pebble cut flat through its middle: the halves reproduce it, so no sampled point of either surface may be far from the other.
    MeshPayload pebble = sphere(1, 40, 80);
    scale(pebble, 20, 15, 11);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(pebble, "pebble"));
    QVERIFY2(o.success(), describe(o).c_str());
    QVERIFY(o.plan->fidelity.sampledMaxDeviationMm >= 0);
    QVERIFY2(o.plan->fidelity.sampledMaxDeviationMm < 0.5, std::to_string(o.plan->fidelity.sampledMaxDeviationMm).c_str());
  }
  /// The taper, in degrees, of the containment's inner wall on each of the four sides of a master: of the largest face there that looks into the mold space.
  static std::array<double, 4> innerWallTaperDeg(const MasterTool& tool) {
    const MeshPayload& m = tool.mesh;
    std::array<double, 4> taper{}, area{};
    for (std::size_t t = 0; t < m.triangleCount(); ++t) {
      double p[3][3];
      for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t a = 0; a < 3; ++a) p[k][a] = m.positions[3 * m.indices[3 * t + k] + a];
      const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2], vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
      const double n[3] = {uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
      const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
      if (!(length > 0)) continue;
      for (std::size_t axis = 0; axis < 2; ++axis) {
        if (std::fabs(n[axis]) < 0.99 * length) continue;
        const double lo = axis == 0 ? tool.facts.bounds.min.x : tool.facts.bounds.min.y, hi = axis == 0 ? tool.facts.bounds.max.x : tool.facts.bounds.max.y;
        const double at = (p[0][axis] + p[1][axis] + p[2][axis]) / 3;
        const bool low = at < (lo + hi) / 2;
        const double depth = low ? at - lo : hi - at;  // behind the master's outer face: the containment wall, not that outer face
        if (depth < 1 || depth > 9 || (n[axis] > 0) != low) continue;
        const std::size_t side = 2 * axis + (low ? 0 : 1);
        if (length > area[side]) {
          area[side] = length;
          taper[side] = std::asin(std::min(1.0, std::fabs(n[2]) / length)) * 180 / kPi;
        }
      }
    }
    for (std::size_t side = 0; side < 4; ++side)
      if (!(area[side] > 0)) taper[side] = -1;  // no wall found there
    return taper;
  }
  void construction_theContainmentWallsOfAFlatSeamMasterAreDrafted() {
    const MeshPayload b = box(30, 20, 40);
    MasterProcessProfile straight;
    straight.sideDraftDeg = 0;
    for (const MasterProcessProfile& profile : {MasterProcessProfile{}, straight}) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(b, "draft"), profile);
      QVERIFY2(o.success(), describe(o).c_str());
      verifyIndependently(b, o);
      for (const MasterTool& tool : o.plan->masters)
        for (const double deg : innerWallTaperDeg(tool)) QVERIFY2(std::fabs(deg - profile.sideDraftDeg) < 0.1, (tool.name + " wall " + std::to_string(deg)).c_str());
    }
  }
  void construction_aSecondPeakOfTheCavityGetsAnAirVent() {
    // A bar with a dome at each end, the domes different heights: whichever the inlet takes, the other is a high point of its own.
    const MeshPayload body = engine_->meshFromSolid(
        engine_->unionOf({engine_->box({{-20, -12, 0}, {20, 12, 6}}), engine_->sphere(7, 48, {-11, -4, 6}), engine_->sphere(5, 48, {11, 4, 6})}), {}, "twin domes");
    MasterProcessProfile none;
    none.maxVents = 0;
    const MasterMoldOutcome with = planTwoPartMasters(*engine_, seedFor(body, "vents")), without = planTwoPartMasters(*engine_, seedFor(body, "vents"), none);
    QVERIFY2(with.success() && without.success(), describe(with).c_str());
    verifyIndependently(body, with);
    qInfo("vents: %s", with.plan->seam.description.c_str());
    std::string all;
    for (const std::string& w : with.plan->warnings) all += w + " | ";
    QVERIFY2(with.plan->masters[0].ventFeatureIds.size() >= 2, all.c_str());  // the inlet post and at least one vent post
    QCOMPARE(without.plan->masters[0].ventFeatureIds.size(), std::size_t{1});
  }
  MeshPayload blockWithBlindHolesOnAdjacentFaces() {
    SolidPtr part = engine_->box({{-15, -15, -15}, {15, 15, 15}});
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {1, 0, 0}, {4, -5, 0}));  // opens on +x
    part = engine_->subtract(part, engine_->cylinder(4, 14, 32, {0, 1, 0}, {-5, 4, 0}));  // opens on +y
    return engine_->meshFromSolid(part, {}, "block with two blind holes");
  }
  /// A product that still needs a side core: holes opening on +x, -x and +z (step 053 gives a block with holes on two faces two halves, turned or not).
  MeshPayload blockNeedingASideCore() { return blockWithHolesInThreeDirections(*engine_); }
  void construction_aBlockWithBlindHolesOnTwoFacesGetsTwoHalvesThatLeaveInTwoDirections() {
    const MeshPayload block = blockWithBlindHolesOnAdjacentFaces();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(block, "ordered halves"));
    QVERIFY2(o.success(), describe(o).c_str());
    QCOMPARE(o.plan->masters.size(), std::size_t{2});
    QCOMPARE(o.plan->halves.size(), std::size_t{2});
    QCOMPARE(o.plan->materials.size(), std::size_t{2});
    QCOMPARE(o.plan->seam.kind, std::string("ordered"));
    verifyIndependently(block, o);
  }
  void construction_aBlockWithHolesInThreeDirectionsGetsAThreePieceMold() {
    const MeshPayload block = blockNeedingASideCore();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(block, "three pieces"));
    QVERIFY2(o.success(), describe(o).c_str());
    QCOMPARE(o.plan->masters.size(), std::size_t{3});
    QCOMPARE(o.plan->halves.size(), std::size_t{3});
    QCOMPARE(o.plan->materials.size(), std::size_t{3});
    QCOMPARE(o.plan->seam.kind, std::string("three-piece"));
    QCOMPARE(std::string(o.plan->masters[2].name), std::string("Master C"));
    verifyIndependently(block, o);
  }
  void construction_aTurnedBlockGetsItsHalvesAndPassesTheIndependentCheck() {
    // A block turned by an arbitrary rotation, with blind holes in two adjacent faces. Its pieces are the direct overlaps of the two shadows, built on the
    // double-precision engine in the frame of the two release directions, in which the block's faces are put on exact planes (the single-precision input has them in
    // planes only to a few nanometres, and the pieces then carried layers of picometres that single-precision consumers cannot hold). The head space of each master stands on
    // a top face whose slivers are snapped; a sheet of picometres in an obstacle does not block a release; and the delivered pieces are read back in single precision.
    struct Turn { double x, y, z, degrees; };
    for (const Turn& turn : {Turn{0.3, -0.5, 0.8, 37}, Turn{1, 2, 3, 71}, Turn{-0.2, 0.9, 0.1, 113}}) {
      MeshPayload turned = blockWithBlindHolesOnAdjacentFaces();
      rotate(turned, turn.x, turn.y, turn.z, turn.degrees);
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(turned, "rotated block"));
      QVERIFY2(o.success(), (std::to_string(turn.degrees) + " degrees: " + describe(o)).c_str());
      QCOMPARE(o.plan->seam.kind, std::string("ordered"));  // step 053: a turned block with holes on two faces is two halves, whatever the turn
      QCOMPARE(o.plan->masters.size(), std::size_t(2));
      verifyIndependently(turned, o);
    }
  }

  void export_aThreePieceMoldWritesEveryMaster() {
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(blockNeedingASideCore(), "export three"));
    QVERIFY2(o.success(), describe(o).c_str());
    const auto plan = std::make_shared<const MasterMoldPlan>(*o.plan);
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const toolingexport::MasterExportPlan what = toolingexport::planMasterToolingExport({"current", plan, {}}, "block.stl");
    QCOMPARE(what.files.size(), std::size_t{3});
    toolingexport::MasterExportOptions options;
    options.modelName = "block.stl";
    options.exportedAtUtc = "2026-01-01T00:00:00Z";
    options.write3mf = true;
    const toolingexport::MasterExportResult written = toolingexport::writeMasterToolingExport(what, folder.path().toStdWString(), options);
    QCOMPARE(written.files.size(), std::size_t{3});
    QVERIFY(!written.threeMf.empty());
    for (const char* letter : {"A", "B", "C"}) {
      bool found = false;
      for (const auto& file : written.files) found = found || file.filename().string().find(std::string("_master_") + letter + ".stl") != std::string::npos;
      QVERIFY2(found, letter);
    }
  }
  void construction_sideCoresCanBeSwitchedOff() {
    MasterProcessProfile off;
    off.allowSideCores = false;
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(blockNeedingASideCore(), "no cores"), off);
    QVERIFY(!o.success());
    QVERIFY2(o.failure.has_value() && o.failure->subcode == "needs_side_core", describe(o).c_str());
  }
  void search_aRotatedMushroomIsStillFound() {
    MeshPayload m = lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48);
    rotate(m, 2, 1, 3, 53);
    runAndVerify(m, "mushroom-rotated");
  }
  void search_rankingOnThreeGeometries_isPrintedForTheRecord() {
    // Evidence for the report: the axes and offsets the search scores on a box, a mushroom (narrow off-centre interval) and a rotated mushroom.
    struct Case { const char* name; MeshPayload mesh; };
    MeshPayload rotated = lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48);
    rotate(rotated, 2, 1, 3, 53);
    for (const Case& c : {Case{"box 30x20x40", box(30, 20, 40)}, Case{"mushroom", lathe({{0, 0}, {5, 0}, {5, 20}, {15, 20}, {15, 28}, {0, 28}}, 48)}, Case{"mushroom rotated", rotated}}) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
      QVERIFY2(o.success(), describe(o).c_str());
      int shown = 0;
      for (const std::string& line : o.plan->searchLog)
        if (shown++ < 4 || line.rfind("built candidate", 0) == 0) qInfo("[%s] %s", c.name, line.substr(0, 420).c_str());
    }
  }
  void taperedSolid_succeeds() { runAndVerify(frustum(20, 8, 35, 48), "frustum"); }
  void torus_succeeds() { runAndVerify(torus(25, 8, 48, 24), "torus"); }
  void dimpledBlob_succeeds() { runAndVerify(dimpledBlob(48), "dimpled-blob"); }

  void rotatedTaperedSolid_findsTheRotatedAxis() {
    MeshPayload m = frustum(20, 8, 35, 48);
    rotate(m, 1, 2, 3, 37);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "frustum-rot"));
    verifyIndependently(m, o);
    MeshPayload axis;
    axis.positions = {0, 0, 1};
    rotate(axis, 1, 2, 3, 37);
    const Point3 p = o.plan->seam.pullAxis;
    const double d = std::fabs(p.x * axis.positions[0] + p.y * axis.positions[1] + p.z * axis.positions[2]);
    QVERIFY2(d > 0.9999, "the pull axis did not follow the rotated solid");
  }
  void rotatedOrganicShape_isReleasedAutomatically() {
    MeshPayload m = dimpledBlob(48);
    scale(m, 1.3, 0.8, 1.0);
    rotate(m, 0.3, -1, 0.7, 52);
    runAndVerify(m, "dimpled-blob-rot");
  }
  void offAxisBox_isReleasedAutomatically() {
    MeshPayload m = box(30, 20, 40);
    rotate(m, 1, 1, 0.2, 29);
    runAndVerify(m, "box-rot");
  }

  void wavyPlate_hasNoFlatSeamOnAnyAxis_butAColumnWiseSimpleCurvedOne() {
    const MeshPayload plate = wavyPlate(20, 40, 4, 5, 6);
    const std::vector<float> pos(plate.positions.begin(), plate.positions.end());
    for (const Point3 axis : {Point3{0, 0, 1}, Point3{1, 0, 0}, Point3{0, 1, 0}, Point3{1, 1, 1}})
      QVERIFY2(!evaluatePlanarAxis(pos, plate.indices, axis, 1e-5).feasible, "a flat seam would have worked: the fixture is not testing the curved path");
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(plate, "wavy"));
    QVERIFY2(o.success(), describe(o).c_str());
    QCOMPARE(o.plan->seam.kind, std::string("height-field"));
    QVERIFY(o.plan->seam.description.find("curved") != std::string::npos);
    verifyIndependently(plate, o);
    const auto& r = o.plan->residualUncertainty;
    QVERIFY(std::any_of(r.begin(), r.end(), [](const std::string& s) { return s.find("height field") != std::string::npos; }));
  }
  void rotatedWavyPlate_isFoundOffAxis() {
    MeshPayload plate = wavyPlate(20, 40, 4, 5, 6);
    rotate(plate, 1, 2, 3, 37);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(plate, "wavy-rot"));
    QVERIFY2(o.success(), describe(o).c_str());
    QCOMPARE(o.plan->seam.kind, std::string("height-field"));
    verifyIndependently(plate, o);
  }
  void aCurvedSeamStillRefusesAnEnclosedCavity() {
    // The hollow sphere has mold trapped inside the product: no column is simple, so no seam of any shape lets the halves slide apart.
    MeshPayload outer = sphere(25, 24, 48), inner = sphere(10, 24, 48);
    const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
    outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) outer.indices.insert(outer.indices.end(), {inner.indices[i] + base, inner.indices[i + 2] + base, inner.indices[i + 1] + base});
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(outer, "hollow2"));
    QVERIFY(!o.success());
    if (o.code == MasterOutcomeCode::NoFeasiblePlan) QVERIFY(o.failure->message.find("not proof") != std::string::npos);
  }

  void hollowSphere_isReportedAsAWitnessedObstructionWithItsRegion() {
    // An enclosed internal cavity: mold material cast into it could never leave through rigid halves. The census witnesses it, so it is not a plain search failure.
    MeshPayload outer = sphere(25, 24, 48), inner = sphere(10, 24, 48);
    const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
    outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) outer.indices.insert(outer.indices.end(), {inner.indices[i] + base, inner.indices[i + 2] + base, inner.indices[i + 1] + base});
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(outer, "hollow"));
    QVERIFY(!o.success());
    QCOMPARE(o.code, MasterOutcomeCode::WitnessedObstruction);
    QCOMPARE(o.failure->subcode, std::string("census_trapped"));
    QVERIFY(!o.plan.has_value());
    // The region is the trapped mold: inside the outer sphere, around the cavity.
    QVERIFY(o.failure->region.has_value());
    QVERIFY(o.failure->region->min.x > -25 && o.failure->region->max.x < 25 && o.failure->region->max.x > 0);
  }
  void crossHoledCube_isRejectedByEveryAxis() {
    auto& e = *engine_;
    SolidPtr cube = e.box({{-20, -20, -20}, {20, 20, 20}});
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {1, 0, 0}, {-25, 0, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 1, 0}, {0, -25, 0}));
    cube = e.subtract(cube, e.cylinder(6, 50, 32, {0, 0, 1}, {0, 0, -25}));
    const MeshPayload m = e.meshFromSolid(cube, {}, "trap");
    const MasterMoldOutcome o = planTwoPartMasters(e, seedFor(m, "trap"));
    QVERIFY(!o.success());
    QCOMPARE(o.code, MasterOutcomeCode::WitnessedObstruction);  // the census finds the three holes trap mold for every pair of directions
    QVERIFY2(o.failure->message.find("not proof") != std::string::npos, "a bounded search must not claim impossibility");
    QVERIFY(!o.failure->diagnostics.empty());
  }
  void openMesh_isInvalidInput() {
    MeshPayload m = box(10, 10, 10);
    m.indices.resize(m.indices.size() - 3);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "open"));
    QCOMPARE(o.code, MasterOutcomeCode::InvalidInput);
    QCOMPARE(o.failure->subcode, std::string("unrepairable"));  // an open boundary is not something a repair could close without choosing a surface
  }
  void printerTooSmall_isAResourceLimitNotAPlanningFailure() {
    MasterSeedSnapshot seed = seedFor(box(30, 20, 40), "small-printer");
    seed.printerBuildVolume = Point3{20, 20, 20};  // no master of a 30 x 20 x 40 part fits it
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed);
    QVERIFY(!o.success());
    QCOMPARE(o.code, MasterOutcomeCode::ResourceLimit);
    QCOMPARE(o.failure->subcode, std::string("printer_volume"));
    QVERIFY(o.failure->message.find("printer build volume") != std::string::npos);
  }
  void everyOutcomeCodeHasAUniqueNameAndLabel() {
    std::set<std::string> names, labels;
    for (const MasterOutcomeCode c : {MasterOutcomeCode::Success, MasterOutcomeCode::InvalidInput, MasterOutcomeCode::NoFeasiblePlan, MasterOutcomeCode::BlockedRelease, MasterOutcomeCode::UnresolvedVerification,
                                      MasterOutcomeCode::ResourceLimit, MasterOutcomeCode::InternalError, MasterOutcomeCode::WitnessedObstruction, MasterOutcomeCode::ConstructionFailure}) {
      QVERIFY(names.insert(masterOutcomeCodeName(c)).second);
      QVERIFY(labels.insert(masterOutcomeCategoryLabel(c)).second);
      QVERIFY(std::string(masterOutcomeCodeName(c)).size() > 0);
    }
  }

  void result_isDeterministic() {
    const MeshPayload m = sphere(20, 16, 32);
    const MasterMoldOutcome a = planTwoPartMasters(*engine_, seedFor(m, "det")), b = planTwoPartMasters(*engine_, seedFor(m, "det"));
    QVERIFY(a.success() && b.success());
    QCOMPARE(a.plan->fingerprint, b.plan->fingerprint);
    QCOMPARE(a.plan->masters[0].mesh.positions, b.plan->masters[0].mesh.positions);
    QCOMPARE(a.plan->masters[1].mesh.indices, b.plan->masters[1].mesh.indices);
  }
  void cancellation_isHonoured() {
    MasterMoldEngineHooks hooks;
    hooks.cancel.cancel();
    try {
      planTwoPartMasters(*engine_, seedFor(box(10, 10, 10), "cancel"), {}, hooks);
      QFAIL("expected a cancellation");
    } catch (const CodedError& e) {
      QCOMPARE(e.code(), std::string("cancelled"));
    }
  }
  void printerBuildVolume_isEnforced() {
    MasterSeedSnapshot seed = seedFor(box(30, 20, 40), "small-printer");
    seed.printerBuildVolume = Point3{20, 20, 20};
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seed);
    QVERIFY(!o.success());
  }
  void materialEstimate_usesTheFillVolume() {
    MasterProcessProfile profile;
    profile.workingMoldDensityGPerCm3 = 1.6;
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "material"), profile);
    QVERIFY2(o.success(), describe(o).c_str());
    for (const auto& m : o.plan->materials) {
      QVERIFY(m.massG.has_value());
      QVERIFY(std::fabs(*m.massG - m.volumeWithWasteMm3 / 1000.0 * 1.6) < 1e-9);
    }
    QVERIFY(!planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "material2")).plan->materials[0].massG.has_value());
  }
  void realFixture_fromEnvironment() {
    // Optional: CRAFT_MASTER_STL names a binary STL (the duck, a cup, a gear ...). The outcome is recorded, never assumed: success is asserted only by
    // the independent verification, and any failure must carry a code and a diagnosis.
    const QByteArray path = qgetenv("CRAFT_MASTER_STL");
    if (path.isEmpty()) QSKIP("CRAFT_MASTER_STL is not set");
    QFile f(QString::fromLocal8Bit(path));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    QVERIFY(bytes.size() > 84);
    quint32 count = 0;
    memcpy(&count, bytes.constData() + 80, 4);
    MeshPayload m;
    for (quint32 i = 0; i < count; ++i) {
      const char* rec = bytes.constData() + 84 + static_cast<qsizetype>(i) * 50;
      for (int v = 0; v < 3; ++v) {
        float p[3];
        memcpy(p, rec + 12 + v * 12, 12);
        m.positions.insert(m.positions.end(), {p[0], p[1], p[2]});
        m.indices.push_back(i * 3 + static_cast<std::uint32_t>(v));
      }
    }
    const auto started = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "real"));
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    qInfo("REAL FIXTURE %s: %u triangles, %.1f s, %s", path.constData(), count, s, describe(o).c_str());
    if (o.success()) verifyIndependently(m, o);
    else QVERIFY(o.failure.has_value() && !o.failure->message.empty());
  }
  void preflight_coplanarWallTrianglesThatOnlyTouchThroughNeighboursAreNotSelfIntersection() {
    // The false refusal of the small gear and ring: walls built this way hold triangles that are coplanar only to float32 rounding.
    const MeshPayload m = threadedPrism(96, 30, 15);
    const std::vector<float> pos(m.positions.begin(), m.positions.end());
    const MeshPreflightResult r = runMeshPreflight(pos, m.indices);
    for (const auto& issue : r.issues) QVERIFY2(issue.code != "self_intersection", issue.message.c_str());
    QVERIFY(r.selfIntersectionChecked);
    QCOMPARE(r.status, std::string("valid"));
    // ... and it is a perfectly good part for the planner.
    QVERIFY2(planTwoPartMasters(*engine_, seedFor(m, "threaded-prism")).success(), "the planner refused the prism");
  }
  void preflight_theExactPairThatRefusedTheSmallGear() {
    // The first pair the old preflight flagged in the small gear: two disjoint, coplanar-to-float32 wall triangles 7.5 mm apart.
    const auto f = [](double v) { return static_cast<double>(static_cast<float>(v)); };  // the STL coordinates are float32
    const IntersectTriangle upper{{f(-29.87415), f(-2.74505), 7.5}, {f(-29.83566), f(-3.13585), 15}, {f(-29.87415), f(-2.74505), 15}};
    const IntersectTriangle lower{{f(-29.87415), f(-2.74505), 0}, {f(-29.83566), f(-3.13585), 0}, {f(-29.83566), f(-3.13585), 7.5}};
    QVERIFY2(trianglesIntersect(upper, lower), "the exact test no longer shows the old false positive; the fixture proves nothing");
    QVERIFY(!trianglesIntersect(upper, lower, 8e-6));
    // Two triangles that really overlap in one plane are still intersecting under the tolerance.
    const IntersectTriangle a{{0, 0, 0}, {10, 0, 0}, {0, 10, 0}}, b{{2, 2, 0}, {12, 2, 0}, {2, 12, 0}};
    QVERIFY(trianglesIntersect(a, b, 8e-6));
    // ... and two that cross at a real angle.
    const IntersectTriangle c{{0, 0, -1}, {10, 0, -1}, {0, 0, 1}};
    QVERIFY(trianglesIntersect(a, c, 8e-6));
  }
  void preflight_aWallEdgeRestingOnAFlatBaseSliverIsContactNotACrossing() {
    // From the duck: a wall triangle whose bottom edge lies in the plane of a flat base sliver and runs across its tip. Nothing passes through anything.
    const auto f = [](double v) { return static_cast<double>(static_cast<float>(v)); };
    const IntersectTriangle wall{{f(90.0325), f(85.8740), f(0.0002)}, {f(90.2017), f(86.2038), f(0.0002)}, {f(90.1727), f(85.9637), f(0.1206)}};
    const IntersectTriangle sliver{{f(89.6265), f(85.5141), f(0.0002)}, {f(90.1910), f(86.1825), f(0.0002)}, {f(89.9879), f(85.9267), f(0.0002)}};
    QVERIFY(trianglesIntersect(wall, sliver, 8e-6));
    QCOMPARE(static_cast<int>(classifyTriangleContact(wall, sliver, 8e-6)), static_cast<int>(TriangleContact::Touch));
    const IntersectTriangle a{{0, 0, -1}, {10, 0, -1}, {0, 0, 1}}, b{{2, -3, 0}, {8, -3, 0}, {5, 3, 0}};
    QCOMPARE(static_cast<int>(classifyTriangleContact(a, b, 8e-6)), static_cast<int>(TriangleContact::Cross));
    const IntersectTriangle c{{0, 0, 0}, {10, 0, 0}, {0, 10, 0}}, d{{2, 2, 0}, {12, 2, 0}, {2, 12, 0}};
    QCOMPARE(static_cast<int>(classifyTriangleContact(c, d, 8e-6)), static_cast<int>(TriangleContact::Coplanar));
  }
  void preflight_aRealSelfIntersectionIsStillRefused() {
    // Two closed boxes crossing each other as one mesh: genuinely intersecting, at a large angle.
    MeshPayload a = box(20, 20, 20), b = box(20, 20, 20);
    for (std::size_t i = 0; i < b.vertexCount(); ++i) { b.positions[3 * i] += 10; b.positions[3 * i + 1] += 10; b.positions[3 * i + 2] += 10; }
    const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
    a.positions.insert(a.positions.end(), b.positions.begin(), b.positions.end());
    for (const std::uint32_t i : b.indices) a.indices.push_back(i + base);
    const std::vector<float> pos(a.positions.begin(), a.positions.end());
    const MeshPreflightResult r = runMeshPreflight(pos, a.indices);
    QVERIFY(std::any_of(r.issues.begin(), r.issues.end(), [](const auto& i) { return i.code == "self_intersection"; }));
    QCOMPARE(r.status, std::string("invalid-for-master-mold"));
    // The preflight still names the defect, but planning repairs it first: two separate closed boxes are merged into one solid by a Boolean union.
    QVERIFY(planTwoPartMasters(*engine_, seedFor(a, "crossing-boxes")).code != MasterOutcomeCode::InvalidInput);
  }
  void preflight_aBoxPokingThroughAWallAtAShallowAngleIsStillRefused() {
    // A thin plate tilted 3 degrees through a box wall: shallow, but far above the float32 resolution, so it must not be taken for coplanar.
    MeshPayload a = box(20, 20, 20), b = box(30, 30, 0.4);
    rotate(b, 0, 1, 0, 3);
    for (std::size_t i = 0; i < b.vertexCount(); ++i) { b.positions[3 * i] -= 5; b.positions[3 * i + 1] -= 5; b.positions[3 * i + 2] += 10; }
    const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
    a.positions.insert(a.positions.end(), b.positions.begin(), b.positions.end());
    for (const std::uint32_t i : b.indices) a.indices.push_back(i + base);
    const std::vector<float> pos(a.positions.begin(), a.positions.end());
    QVERIFY(std::any_of(runMeshPreflight(pos, a.indices).issues.begin(), runMeshPreflight(pos, a.indices).issues.end(), [](const auto& i) { return i.code == "self_intersection"; }));
  }
  void preflight_anIncompleteIntersectionCheckNeverAcceptsAMesh() {
    // Two closed boxes crossing each other as one mesh, with a pair-test budget of one: the check cannot finish, so the mesh must not come out as usable.
    MeshPayload a = box(20, 20, 20), b = box(20, 20, 20);
    for (std::size_t i = 0; i < b.vertexCount(); ++i) { b.positions[3 * i] += 10; b.positions[3 * i + 1] += 10; b.positions[3 * i + 2] += 10; }
    const std::uint32_t base = static_cast<std::uint32_t>(a.vertexCount());
    a.positions.insert(a.positions.end(), b.positions.begin(), b.positions.end());
    for (const std::uint32_t i : b.indices) a.indices.push_back(i + base);
    const std::vector<float> pos(a.positions.begin(), a.positions.end());
    const MeshPreflightResult r = runMeshPreflight(pos, a.indices, 1);
    QVERIFY(!r.selfIntersectionChecked);
    QCOMPARE(r.status, std::string("invalid-for-master-mold"));
    QVERIFY(std::any_of(r.issues.begin(), r.issues.end(), [](const auto& i) { return i.code == "self_intersection_check_limited" && i.severity == "error"; }));
  }
  void preflight_overlapBeyondASharedVertexOrEdgeIsFound_data() {
    QTest::addColumn<QList<double>>("second");  // the second triangle; the first is (0,0,0) (10,0,0) (0,10,0)
    QTest::addColumn<bool>("overlaps");
    // shares the vertex (0,0,0)
    QTest::newRow("vertex: far edge pierces the first") << QList<double>{0, 0, 0, 3, 3, 5, 3, 3, -5} << true;
    QTest::newRow("vertex: folded up and away") << QList<double>{0, 0, 0, -5, 0, 5, 0, -5, 5} << false;
    QTest::newRow("vertex: coplanar neighbour of a fan") << QList<double>{0, 0, 0, 0, 10, 0, -10, 0, 0} << false;
    QTest::newRow("vertex: coplanar and lying on it") << QList<double>{0, 0, 0, 6, 2, 0, 2, 6, 0} << true;
    // shares the edge (0,0,0)-(10,0,0)
    QTest::newRow("edge: flat neighbour") << QList<double>{10, 0, 0, 0, 0, 0, 5, -8, 0} << false;
    QTest::newRow("edge: at a right angle") << QList<double>{10, 0, 0, 0, 0, 0, 5, 0, 8} << false;
    QTest::newRow("edge: folded back onto it") << QList<double>{10, 0, 0, 0, 0, 0, 3, 4, 0} << true;
  }
  void preflight_overlapBeyondASharedVertexOrEdgeIsFound() {
    QFETCH(QList<double>, second);
    QFETCH(bool, overlaps);
    const IntersectTriangle first{{0, 0, 0}, {10, 0, 0}, {0, 10, 0}};
    const IntersectTriangle other{{second[0], second[1], second[2]}, {second[3], second[4], second[5]}, {second[6], second[7], second[8]}};
    const auto shared = [](const IntersectTriangle& t, const IntersectTriangle& u) {
      unsigned mask = 0;
      const TriVec* a[3] = {&t.a, &t.b, &t.c};
      const TriVec* b[3] = {&u.a, &u.b, &u.c};
      for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
          if (a[i]->x == b[j]->x && a[i]->y == b[j]->y && a[i]->z == b[j]->z) mask |= 1u << i;
      return mask;
    };
    // The verdict is a property of the shape: the same at any size, tilted and moved away from the origin (tolerance grows with the coordinates, as in preflight).
    const unsigned maskFirst = shared(first, other), maskOther = shared(other, first);
    for (const double scale : {0.01, 1.0, 1000.0})
      for (const bool tilted : {false, true}) {
        const auto place = [&](const TriVec& p) {
          TriVec q{p.x * scale, p.y * scale, p.z * scale};
          if (!tilted) return q;
          const double a = 0.7, b = 1.1;  // radians about z, then about x
          q = {std::cos(a) * q.x - std::sin(a) * q.y, std::sin(a) * q.x + std::cos(a) * q.y, q.z};
          q = {q.x, std::cos(b) * q.y - std::sin(b) * q.z, std::sin(b) * q.y + std::cos(b) * q.z};
          return TriVec{q.x + 37 * scale, q.y - 21 * scale, q.z + 13 * scale};
        };
        const IntersectTriangle f{place(first.a), place(first.b), place(first.c)}, o{place(other.a), place(other.b), place(other.c)};
        const double tolerance = 2e-7 * 60 * scale;
        QCOMPARE(adjacentTrianglesOverlap(f, o, maskFirst, maskOther, tolerance), overlaps);
        QCOMPARE(adjacentTrianglesOverlap(o, f, maskOther, maskFirst, tolerance), overlaps);
      }
  }
  void contact_aFilmIsContactButALumpAveragedWithItIsNot() {
    const auto filmOf = [&](const SolidPtr& s, double limit) { return isContactFilm(engine_->meshFromSolid(s, {}, "overlap"), s->volume(), limit); };
    const SolidPtr film = engine_->box({{0, 0, 0}, {100, 100, 0.001}});
    const SolidPtr lump = engine_->box({{120, 0, 0}, {120.3, 0.3, 0.3}});
    QVERIFY(filmOf(film, 0.005));
    QVERIFY(filmOf(engine_->unionOf({film, engine_->box({{0, 0, 0}, {0.001, 100, 20}})}), 0.005));  // two films meeting in a corner
    QVERIFY(!filmOf(lump, 0.005));
    // The mean thickness of the pair is about 0.001 mm, well inside the limit: only the per-body test sees the lump.
    QVERIFY(!filmOf(engine_->unionOf({film, lump}), 0.005));
    QVERIFY(!filmOf(engine_->unionOf({film, engine_->box({{120, 0, 0}, {120.05, 0.05, 0.05}})}), 2e-5));  // 50 um, apart from the film
  }
  void contact_aHookFusedToAFilmIsNotContactAndALoneFilmOrSliverIs() {
    // Step 075: the mean thickness of a body made mostly of film hides a hook standing on it; the local thickness does not. The controls: a sub-resolution sliver (a sheet 1e-5 mm thick), a film, a
    // film with a corner wall, a real thin hook alone, and the same hook fused to the film (one body, so no per-body test sees it).
    const auto filmOf = [&](const SolidPtr& s, double limit) { return isContactFilm(engine_->meshFromSolid(s, {}, "overlap"), s->volume(), limit); };
    const SolidPtr film = engine_->box({{0, 0, 0}, {100, 100, 0.001}});
    QVERIFY(filmOf(engine_->box({{0, 0, 0}, {100, 100, 1e-5}}), 0.005));  // a sub-resolution sliver
    QVERIFY(filmOf(film, 0.005));
    QVERIFY(filmOf(engine_->unionOf({film, engine_->box({{0, 0, 0}, {0.001, 100, 20}})}), 0.005));  // two films in a corner: still contact
    const SolidPtr hook = engine_->box({{50, 50, 0}, {50.3, 50.3, 0.3}});
    QVERIFY(!filmOf(hook, 0.005));                                    // a real thin hook alone
    QVERIFY(!filmOf(engine_->unionOf({film, hook}), 0.005));          // the same hook standing on the film: ONE body, the mean is 0.001 mm
    QVERIFY(!filmOf(engine_->unionOf({film, engine_->box({{20, 20, 0}, {20.05, 20.05, 0.05}})}), 0.005));  // a 50 um bump fused to it, 10 times the limit
    QVERIFY(filmOf(engine_->unionOf({film, engine_->box({{20, 20, 0}, {20.05, 20.05, 0.004}})}), 0.005));   // a bump within the limit is still film
    // an adaptive seam's declared film (0.2 mm) is contact; a 0.5 mm hook on it is not
    const SolidPtr thick = engine_->box({{0, 0, 0}, {100, 100, 0.15}});
    QVERIFY(filmOf(thick, 0.2));
    QVERIFY(!filmOf(engine_->unionOf({thick, engine_->box({{50, 50, 0}, {50.6, 50.6, 0.5}})}), 0.2));
  }
  void fidelity_aSmallLostFeatureMovesTheSampledMaximumNotTheMean() {
    const SolidPtr ball = engine_->sphere(20, 96, {0, 0, 0});
    const SolidPtr withPin = engine_->unionOf({ball, engine_->cylinder(0.4, 3, 24, {0, 0, 1}, {0, 0, 19})});  // a pin standing 2 mm above the ball
    const MeshPayload a = engine_->meshFromSolid(ball, {}, "ball"), b = engine_->meshFromSolid(withPin, {}, "ball with pin");
    const double mean = (withPin->volume() - ball->volume()) / (4 * 3.14159265358979 * 20 * 20);
    const double sampled = sampledSurfaceDeviationMm(a, b);
    qInfo("lost pin: mean deviation %.2g mm, sampled maximum %.3f mm", mean, sampled);
    QVERIFY(mean < MasterProcessProfile{}.fidelityToleranceMm);  // the average passes the declared tolerance
    QVERIFY(sampled > 1.8 && sampled < 2.1);
    QVERIFY(sampledSurfaceDeviationMm(a, a) < 1e-5);
  }
  void clearance_analyticMotionsAreClearOrBlockedByTheirKnownAmount() {
    const auto meshOf = [&](const SolidPtr& s) { return engine_->meshFromSolid(s, {}, "clearance"); };
    const auto box3 = [&](double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); };
    const auto run = [&](const MeshPayload& moving, const MeshPayload& obstacle, double dir) { return translationClearance(moving, {&obstacle}, dir, 1e-5); };
    // A block seated in a pocket of its own size (contact on the floor and on four zero-draft walls).
    const MeshPayload block = meshOf(box3(0, 0, 0, 10, 10, 10));
    const MeshPayload pocket = meshOf(engine_->subtract(box3(-5, -5, -5, 15, 15, 10), box3(0, 0, 0, 10, 10, 11)));
    QVERIFY(run(block, pocket, 1).thicknessMm < 1e-9);          // lifts straight out
    QVERIFY(std::fabs(run(block, pocket, -1).depthMm - 15) < 1e-6);  // cannot go down: its top leaves the far side of the 5 mm floor after 15 mm
    // The same pocket with its walls off by less than the rounding of a model's coordinates: still contact, although the rim is 10 mm above the block's floor.
    const MeshPayload rounded = meshOf(engine_->subtract(box3(-5, -5, -5, 15, 15, 10), box3(4e-6, 4e-6, 0, 10 - 4e-6, 10 - 4e-6, 11)));
    QCOMPARE(run(block, rounded, 1).thicknessMm, 0.0);
    // A thin sheet far above, in the way of an unbounded motion (stepped checks stop short of it or jump over it).
    const MeshPayload sheet = meshOf(box3(2, 2, 500, 8, 8, 500.01));
    QVERIFY(std::fabs(run(block, sheet, 1).depthMm - 500.01) < 1e-4);  // the kernel stores float32: 500.01 is 500.01001
    QCOMPARE(run(block, sheet, -1).depthMm, 0.0);
    // A 0.05 mm skin under that sheet: the material in the way is the skin, although it travels 500 mm to get there.
    const MeshPayload skin = meshOf(box3(0, 0, 0, 10, 10, 0.05));
    QVERIFY(std::fabs(run(skin, sheet, 1).columnThicknessMm - 0.05) < 1e-6);
    // The known blind spot: 0.05 mm of sideways overlap along a 10 mm wall reads as the wall's height.
    QVERIFY(std::fabs(run(block, meshOf(box3(9.95, 0, 20, 12, 10, 22)), 1).columnThicknessMm - 10) < 1e-6);
    // A lip reaching 0.05 mm over the block's top face.
    const MeshPayload lip = meshOf(box3(9.95, 0, 10, 12, 10, 12));
    QVERIFY(std::fabs(run(block, lip, 1).depthMm - 12) < 1e-6);
    // Beside it, and touching it only along an edge of the footprint: clear in both senses.
    const MeshPayload beside = meshOf(box3(10, 0, 3, 12, 10, 20));
    QCOMPARE(run(block, beside, 1).thicknessMm, 0.0);
    QCOMPARE(run(block, beside, -1).thicknessMm, 0.0);
    // A tapered plug in its own socket: it lifts out, and cannot be pushed further in.
    const SolidPtr plug = engine_->intersect(engine_->sphere(10, 64, {0, 0, 0}), box3(-20, -20, -20, 20, 20, 0));  // a bowl-shaped half ball
    const MeshPayload socket = meshOf(engine_->subtract(box3(-15, -15, -15, 15, 15, 0), plug));
    QVERIFY(run(meshOf(plug), socket, 1).thicknessMm < 1e-5);
    QVERIFY(run(meshOf(plug), socket, -1).depthMm > 4);
  }
  void clearance_agreesWithTheAnalyticAnswerForBoxesAtRandom() {
    std::uint64_t state = 0x2545F4914F6CDD1Dull;
    const auto next = [&] { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return static_cast<double>(state >> 11) / 9007199254740992.0; };
    int blocked = 0, clear = 0;
    for (int i = 0; i < 400; ++i) {
      double a[3], b[3], c[3], d[3];
      for (int k = 0; k < 3; ++k) {
        a[k] = std::floor(20 * next()); b[k] = a[k] + 1 + std::floor(8 * next());
        c[k] = std::floor(20 * next()); d[k] = c[k] + 1 + std::floor(8 * next());
      }
      const bool overlap = a[0] < d[0] && c[0] < b[0] && a[1] < d[1] && c[1] < b[1] && a[2] < d[2] && c[2] < b[2];
      if (overlap) continue;  // the predicate assumes no overlap at the start
      const bool footprint = a[0] < d[0] && c[0] < b[0] && a[1] < d[1] && c[1] < b[1];
      const MeshPayload moving = engine_->meshFromSolid(engine_->box({{a[0], a[1], a[2]}, {b[0], b[1], b[2]}}), {}, "a");
      const MeshPayload fixed = engine_->meshFromSolid(engine_->box({{c[0], c[1], c[2]}, {d[0], d[1], d[2]}}), {}, "b");
      for (const double dir : {1.0, -1.0}) {
        const bool expected = footprint && (dir > 0 ? c[2] >= b[2] : d[2] <= a[2]);
        const TranslationClearance r = translationClearance(moving, {&fixed}, dir, 1e-5);
        QCOMPARE(r.depthMm > 1e-9, expected);
        if (expected) QVERIFY(std::fabs(r.depthMm - (dir > 0 ? d[2] - a[2] : b[2] - c[2])) < 1e-9);
        (expected ? blocked : clear)++;
      }
    }
    qInfo("%d blocked and %d clear motions of random boxes", blocked, clear);
    QVERIFY(blocked > 20 && clear > 200);
  }
  void repair_aDuplicatedFaceAndAFewReversedFacesAreRepairedWithoutMovingAPoint() {
    const MeshPayload clean = box(30, 20, 40);
    MeshPayload twice = clean, reversed = clean;
    twice.indices.insert(twice.indices.end(), {clean.indices[0], clean.indices[1], clean.indices[2]});
    std::swap(reversed.indices[1], reversed.indices[2]);
    for (const auto& [name, mesh] : {std::pair<std::string, const MeshPayload*>{"twice", &twice}, {"reversed", &reversed}}) {
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(*mesh, name));
      QVERIFY2(o.success(), describe(o).c_str());
      QVERIFY(std::any_of(o.plan->warnings.begin(), o.plan->warnings.end(), [](const std::string& w) { return w.find("without moving any point") != std::string::npos; }));
      verifyIndependently(clean, o);  // against the shape that was meant
    }
    // A cavity's inward shell is a body of its own: nothing about it is "reversed".
    MeshPayload hollow = box(30, 30, 30), inner = box(10, 10, 10);
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) std::swap(inner.indices[i + 1], inner.indices[i + 2]);
    const std::uint32_t base = static_cast<std::uint32_t>(hollow.vertexCount());
    for (std::size_t i = 0; i < inner.vertexCount(); ++i)
      hollow.positions.insert(hollow.positions.end(), {inner.positions[3 * i] + 10, inner.positions[3 * i + 1] + 10, inner.positions[3 * i + 2] + 10});
    for (const std::uint32_t i : inner.indices) hollow.indices.push_back(base + i);
    const std::vector<float> pos(hollow.positions.begin(), hollow.positions.end());
    QVERIFY(!repairUnambiguousDefects(pos, hollow.indices).has_value());
  }
  void repair_refusesWhatWouldNeedAChoice() {
    const MeshPayload clean = box(30, 20, 40);
    const std::vector<float> pos(clean.positions.begin(), clean.positions.end());
    QVERIFY(!repairUnambiguousDefects(pos, clean.indices).has_value());  // nothing to do
    std::vector<std::uint32_t> half = clean.indices;
    for (std::size_t t = 0; t < 6; ++t) std::swap(half[3 * t + 1], half[3 * t + 2]);  // half of the faces each way: which is outside?
    const auto fix = repairUnambiguousDefects(pos, half);
    std::vector<std::uint32_t> open = clean.indices;
    open.resize(open.size() - 3);
    std::swap(open[1], open[2]);
    QVERIFY(!repairUnambiguousDefects(pos, open).has_value());  // a hole is never closed
    if (fix) {  // faces of a box have unequal areas: if one side clearly dominates, the result must still be a valid solid
      const MeshPreflightResult r = runMeshPreflight(pos, fix->indices);
      QVERIFY(std::none_of(r.issues.begin(), r.issues.end(), [](const MeshPreflightIssue& i) { return i.code == "inconsistent_winding"; }));
    }
  }
  void frame_aModelFarFromTheOriginPlansAsItDoesAtTheOrigin() {
    int compared = 0, checked = 0;
    for (const double shift : {10000.0, 100000.0}) {
      for (MeshPayload mesh : {box(30, 20, 40), torus(25, 8, 48, 24)}) {
        rotate(mesh, 1, 2, 3, 37);
        // The coordinates a file at that place would hold (float32), and the same ones brought back by the same whole millimetres.
        MeshPayload far = mesh, near = mesh;
        for (std::size_t i = 0; i < mesh.vertexCount(); ++i) {
          far.positions[3 * i] = static_cast<float>(mesh.positions[3 * i] + shift);
          near.positions[3 * i] = far.positions[3 * i] - shift;
        }
        const MasterMoldOutcome a = planTwoPartMasters(*engine_, seedFor(far, "frame")), b = planTwoPartMasters(*engine_, seedFor(near, "frame"));
        qInfo("shift %.0f, %zu triangles: %s", shift, mesh.triangleCount(), masterOutcomeCodeName(a.code));
        // Where the model is changes nothing about whether it can be planned, except for the better: the far plan judges the faces by the resolution its coordinates were rounded at,
        // so it can succeed where the same numbers at the origin, judged at a finer resolution than they have, fail on a film of 0.004 mm^3 (never the other way).
        QVERIFY2(!b.success() || a.success(), ("far: " + describe(a) + " | near: " + describe(b)).c_str());
        QVERIFY(a.success());
        // The far plan's own frame, by itself: its halves are where the model is (inside the model's box grown by the mold's margin, a few tens of mm at most), and its print
        // transforms put the lowest point of each half on the same height of the print bed.
        {
          Bounds3 mb = emptyBounds();
          for (std::size_t v = 0; v < far.vertexCount(); ++v)
            for (std::size_t axis = 0; axis < 3; ++axis) {
              mb.min[axis] = std::min(mb.min[axis], far.positions[3 * v + axis]);
              mb.max[axis] = std::max(mb.max[axis], far.positions[3 * v + axis]);
            }
          double lowestOf[2] = {0, 0};
          for (std::size_t k = 0; k < 2; ++k) {
            const Bounds3& hb = a.plan->halves[k].facts.bounds;
            QVERIFY2(hb.min.x > mb.min.x - 60 && hb.max.x < mb.max.x + 60 && hb.min.y > mb.min.y - 60 && hb.max.y < mb.max.y + 60 && hb.min.z > mb.min.z - 60 && hb.max.z < mb.max.z + 60,
                     "a half is not where the model is");
            const auto& m = a.plan->masters[k].printFromModel;
            double lowest = 1e30;
            for (std::size_t v = 0; v < a.plan->halves[k].mesh.vertexCount(); ++v) {
              const double* p = &a.plan->halves[k].mesh.positions[3 * v];
              lowest = std::min(lowest, m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]);
            }
            lowestOf[k] = lowest;
          }
          QVERIFY2(std::fabs(lowestOf[0] - lowestOf[1]) < 0.5 * std::max(1.0, std::fabs(lowestOf[0])), "the print transforms do not put the halves on the same bed height");
          ++checked;
        }
        if (!b.success()) {
          qInfo("   far plans, near does not: %s", describe(b).substr(0, 140).c_str());
          continue;
        }
        if (!a.success()) continue;
        // Far away the input was rounded at that distance (a coordinate of 100,000 mm is known to 0.008 mm), and the planner judges faces by the resolution the coordinates came
        // with, not by the finer one of the frame it plans in. On a turned box, whose three face normals are equally good release axes, the two may then pick different ones: the
        // same kind of plan, not the same plan, and nothing about it is comparable but the answer. The comparison below is for the pairs that chose the same axis.
        const bool sameAxis = std::fabs(a.plan->seam.pullAxis.x * b.plan->seam.pullAxis.x + a.plan->seam.pullAxis.y * b.plan->seam.pullAxis.y + a.plan->seam.pullAxis.z * b.plan->seam.pullAxis.z) > 0.9999;
        // A far model may also get a flat seam where the near one, whose rounding is judged at a finer resolution than it was made at, needed a curved one (a torus: a flat parting
        // plane through its middle releases it, and the near plan found only a seam of 40,000 triangles). Such a pair is a better plan, not a mismatch, and is not compared.
        if (!sameAxis || a.plan->seam.kind != b.plan->seam.kind) {
          qInfo("   not compared: far %s seam along (%.3f %.3f %.3f), near %s seam along (%.3f %.3f %.3f)", a.plan->seam.kind.c_str(), a.plan->seam.pullAxis.x, a.plan->seam.pullAxis.y, a.plan->seam.pullAxis.z,
                b.plan->seam.kind.c_str(), b.plan->seam.pullAxis.x, b.plan->seam.pullAxis.y, b.plan->seam.pullAxis.z);
          continue;
        }
        ++compared;
        for (std::size_t k = 0; k < 2; ++k) {
          // The masters are cut from the same halves at two resolutions of the input (the far one coarser): their triangle counts agree to a tenth, not exactly.
          const double triangles = static_cast<double>(a.plan->masters[k].mesh.indices.size()), expectedTriangles = static_cast<double>(b.plan->masters[k].mesh.indices.size());
          QVERIFY2(std::fabs(triangles - expectedTriangles) <= 0.1 * expectedTriangles, (std::to_string(triangles) + " against " + std::to_string(expectedTriangles)).c_str());
          QVERIFY2(std::fabs(a.plan->halves[k].facts.volumeMm3 - b.plan->halves[k].facts.volumeMm3) < 5e-3 * b.plan->halves[k].facts.volumeMm3,
                   (std::to_string(a.plan->halves[k].facts.volumeMm3) + " mm^3 far against " + std::to_string(b.plan->halves[k].facts.volumeMm3) + " near, shift " + std::to_string(shift)).c_str());
          QVERIFY(std::fabs(a.plan->halves[k].facts.bounds.min.x - b.plan->halves[k].facts.bounds.min.x - shift) < 0.05);
          // The print transform still takes the half, where the model is, onto the print bed.
          const auto& m = a.plan->masters[k].printFromModel;
          double lowest = 1e30;
          for (std::size_t v = 0; v < a.plan->halves[k].mesh.vertexCount(); ++v) {
            const double* p = &a.plan->halves[k].mesh.positions[3 * v];
            lowest = std::min(lowest, m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]);
          }
          const auto& n = b.plan->masters[k].printFromModel;
          double expected = 1e30;
          for (std::size_t v = 0; v < b.plan->halves[k].mesh.vertexCount(); ++v) {
            const double* p = &b.plan->halves[k].mesh.positions[3 * v];
            expected = std::min(expected, n[2] * p[0] + n[6] * p[1] + n[10] * p[2] + n[14]);
          }
          QVERIFY(std::fabs(lowest - expected) < 0.05);
        }
      }
    }
    QVERIFY2(checked >= 4, "too few successful far plans to prove anything about the returned frame");
    qInfo("%d far plans checked by themselves, %d also compared with the same numbers at the origin", checked, compared);
  }
  void print_aMasterThatFitsOnlyTurnedIsHandedOverTurned() {
    const MeshPayload part = box(70, 20, 30);
    const MasterMoldOutcome free = planTwoPartMasters(*engine_, seedFor(part, "bed"));
    QVERIFY(free.success());
    double width = 0, depth = 0, height = 0;
    for (const MasterTool& t : free.plan->masters) {
      width = std::max(width, t.facts.bounds.max.x - t.facts.bounds.min.x);
      depth = std::max(depth, t.facts.bounds.max.y - t.facts.bounds.min.y);
      height = std::max(height, t.facts.bounds.max.z - t.facts.bounds.min.z);
    }
    QVERIFY2(std::fabs(width - depth) > 5, "the control needs an oblong footprint");
    MasterSeedSnapshot seed = seedFor(part, "bed");
    seed.printerBuildVolume = Point3{depth + 0.5, width + 0.5, height + 0.5};  // the bed is oblong the other way
    const MasterMoldOutcome turned = planTwoPartMasters(*engine_, seed);
    QVERIFY2(turned.success(), describe(turned).c_str());
    for (const MasterTool& t : turned.plan->masters) {
      QVERIFY(t.facts.bounds.max.x - t.facts.bounds.min.x <= seed.printerBuildVolume->x);
      QVERIFY(t.facts.bounds.max.y - t.facts.bounds.min.y <= seed.printerBuildVolume->y);
    }
    QVERIFY(std::any_of(turned.plan->warnings.begin(), turned.plan->warnings.end(), [](const std::string& w) { return w.find("quarter turn") != std::string::npos; }));
    verifyIndependently(part, turned);  // the print transform still seats each half in its master
    seed.printerBuildVolume = Point3{std::min(width, depth) - 1, std::max(width, depth) + 10, height + 1};
    QCOMPARE(planTwoPartMasters(*engine_, seed).failure->subcode, std::string("printer_volume"));
  }
  void keys_theHalvesAssembleOnlyOneWay() {
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "keys"));
    QVERIFY(o.success());
    const SolidPtr a = engine_->solidFromMesh(o.plan->halves[0].mesh, 1e-5, "A"), b = engine_->solidFromMesh(o.plan->halves[1].mesh, 1e-5, "B");
    QVERIFY(engine_->intersect(a, b)->volume() < 1e-2);
    // A box: the release axis is a coordinate axis, so half a turn about it through the middle of half A swaps the flange corners.
    const Point3 u = o.plan->seam.pullAxis;
    const Bounds3 s = a->bounds();
    const double c[3] = {0.5 * (s.min.x + s.max.x), 0.5 * (s.min.y + s.max.y), 0.5 * (s.min.z + s.max.z)}, n[3] = {u.x, u.y, u.z};
    MeshPayload spun = o.plan->halves[0].mesh;
    for (std::size_t v = 0; v < spun.vertexCount(); ++v) {
      double d[3], along = 0;
      for (int k = 0; k < 3; ++k) { d[k] = spun.positions[3 * v + static_cast<std::size_t>(k)] - c[k]; along += d[k] * n[k]; }
      for (int k = 0; k < 3; ++k) spun.positions[3 * v + static_cast<std::size_t>(k)] = c[k] + 2 * along * n[k] - d[k];
    }
    const double clash = engine_->intersect(engine_->solidFromMesh(spun, 1e-5, "A spun"), b)->volume();
    qInfo("half A turned half way round overlaps half B by %.1f mm^3", clash);
    QVERIFY(clash > 10);
  }
  void containment_aBreachedWallOrATrappedPocketIsSeen() {
    const auto block = [&](double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); };
    const SolidPtr tool = block(0, 0, 0, 40, 40, 30);
    const SolidPtr good = engine_->subtract(tool, block(4, 4, 3, 36, 36, 31));
    const MasterContainment a = inspectMasterContainment(*engine_, good);
    QCOMPARE(a.fillBodies, 1);
    QVERIFY(a.openAtTop);
    QVERIFY(std::fabs(a.wallMm - 4) < 1e-3 && std::fabs(a.floorMm - 3) < 1e-3);
    // A slot through one wall: it would leak.
    QVERIFY(inspectMasterContainment(*engine_, engine_->subtract(good, block(18, -1, 10, 22, 5, 15))).wallMm < 1e-3);
    // A closed void inside the floor and wall material: nothing can be poured into it.
    QCOMPARE(inspectMasterContainment(*engine_, engine_->subtract(good, block(1, 1, 1, 2, 2, 2))).fillBodies, 2);
    // A lid: closed at the top.
    QVERIFY(!inspectMasterContainment(*engine_, engine_->subtract(tool, block(4, 4, 3, 36, 36, 27))).openAtTop);
    // And the masters of a real plan: one open space, walls of the declared size.
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(torus(25, 8, 48, 24), "containment"));
    QVERIFY(o.success());
    for (const MasterTool& t : o.plan->masters) QVERIFY2(t.minimumWallMm > 2.9 && t.minimumWallMm <= 4.001, std::to_string(t.minimumWallMm).c_str());
  }
  void print_thinWallsAndNarrowGapsAreReported() {
    const auto meshOf = [&](const SolidPtr& s) { return engine_->meshFromSolid(s, {}, "thin"); };
    const auto block = [&](double x0, double y0, double z0, double x1, double y1, double z1) { return engine_->box({{x0, y0, z0}, {x1, y1, z1}}); };
    const ThinFeatures plate = findThinFeatures(meshOf(block(0, 0, 0, 20, 20, 0.5)), kThinFeatureLimitMm);
    QVERIFY(plate.walls > 0 && plate.gaps == 0);
    QVERIFY(std::fabs(plate.thinnestWallMm - 0.5) < 1e-3);
    const ThinFeatures slotted = findThinFeatures(meshOf(engine_->subtract(block(0, 0, 0, 20, 20, 20), block(9.8, -1, 5, 10.2, 21, 21))), kThinFeatureLimitMm);
    QVERIFY(slotted.gaps > 0 && slotted.walls == 0);
    QVERIFY(std::fabs(slotted.narrowestGapMm - 0.4) < 1e-3);
    const ThinFeatures solid = findThinFeatures(meshOf(block(0, 0, 0, 20, 20, 20)), kThinFeatureLimitMm);
    QCOMPARE(solid.walls + solid.gaps, 0);
    const ThinFeatures wedge = findThinFeatures(frustum(20, 8, 35, 48), kThinFeatureLimitMm);  // sharp edges are not thin walls
    QCOMPARE(wedge.walls + wedge.gaps, 0);
  }
  void keys_taperByTheDraftAngle() {
    const double draft = std::sin(MasterProcessProfile{}.keyDraftDeg * 3.14159265358979323846 / 180);
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(box(30, 20, 40), "draft"));
    QVERIFY(o.success());
    for (const MasterTool& t : o.plan->masters) {
      double drafted = 0;
      const MeshPayload& m = t.mesh;
      for (std::size_t i = 0; i < m.triangleCount(); ++i) {
        const double* a = &m.positions[3 * m.indices[3 * i]];
        const double* b = &m.positions[3 * m.indices[3 * i + 1]];
        const double* c = &m.positions[3 * m.indices[3 * i + 2]];
        const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const double n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0 && std::fabs(std::fabs(n[2]) / len - draft) < 0.004) drafted += 0.5 * len;
      }
      qInfo("%s: %.1f mm^2 of drafted key surface", t.name.c_str(), drafted);
      QVERIFY(drafted > 100);  // three keys of about 55 mm^2 each
    }
    verifyIndependently(box(30, 20, 40), o);
  }
  void export_theFilesOfARealPlanReadBackAsTheSameSolids() {
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(torus(25, 8, 48, 24), "export"));
    QVERIFY(o.success());
    const auto plan = std::make_shared<const MasterMoldPlan>(*o.plan);
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const toolingexport::MasterExportPlan what = toolingexport::planMasterToolingExport({"current", plan, {}}, "ring.stl");
    toolingexport::MasterExportOptions options;
    options.modelName = "ring.stl";
    options.exportedAtUtc = "2026-01-01T00:00:00Z";
    options.write3mf = true;
    const toolingexport::MasterExportResult written = toolingexport::writeMasterToolingExport(what, folder.path().toStdWString(), options);
    QCOMPARE(written.files.size(), std::size_t{2});
    for (std::size_t i = 0; i < 2; ++i) {
      const stl::ReadResult read = stl::readFile(written.files[i]);
      // Weld the file's triangle soup by its exact coordinates and build a solid from nothing but what is in the file.
      MeshPayload m;
      std::map<std::tuple<float, float, float>, std::uint32_t> ids;
      for (std::size_t v = 0; v < read.soup.positions.size() / 3; ++v) {
        const float x = read.soup.positions[3 * v], y = read.soup.positions[3 * v + 1], z = read.soup.positions[3 * v + 2];
        const auto [it, added] = ids.emplace(std::make_tuple(x, y, z), static_cast<std::uint32_t>(ids.size()));
        if (added) m.positions.insert(m.positions.end(), {x, y, z});
        m.indices.push_back(it->second);
      }
      const MasterTool& tool = plan->masters[i];
      const MasterBodyFacts facts = analyzeSolidBody(m);
      QVERIFY2(facts.watertight && facts.manifold && facts.componentCount == 1, (tool.name + " does not read back as one closed solid").c_str());
      QVERIFY(std::fabs(facts.volumeMm3 - tool.facts.volumeMm3) < 1e-5 * tool.facts.volumeMm3);
      QVERIFY(std::fabs(facts.bounds.min.z) < 1e-5);  // standing on the bed
      // The half it was inverted from, carried by the plan's print transform, sits in the file's solid without cutting into it.
      MeshPayload half = plan->halves[i].mesh;
      const auto& t = tool.printFromModel;
      for (std::size_t v = 0; v < half.vertexCount(); ++v) {
        const double p[3] = {half.positions[3 * v], half.positions[3 * v + 1], half.positions[3 * v + 2]};
        for (std::size_t r = 0; r < 3; ++r) half.positions[3 * v + r] = t[r] * p[0] + t[4 + r] * p[1] + t[8 + r] * p[2] + t[12 + r];
      }
      const SolidPtr master = engine_->solidFromMesh(m, 1e-5, "from file"), cast = engine_->solidFromMesh(half, 1e-5, "half");
      const double clash = engine_->intersect(master, cast)->volume();
      QVERIFY2(clash < fixtures::filmBound(m), std::to_string(clash).c_str());
    }
  }
  void topology_bodiesAndThroughHolesAreCounted() {
    const auto of = [](const MeshPayload& m) { return surfaceTopology(m); };
    QCOMPARE(of(box(10, 10, 10)).bodies, 1);
    QCOMPARE(of(box(10, 10, 10)).holes, 0);
    QCOMPARE(of(torus(20, 5, 36, 18)).holes, 1);
    QCOMPARE(of(sphere(10, 24, 48)).holes, 0);
    // A thin hole through a block, and a block with a second small body beside it: both are what a distance budget would not notice.
    const SolidPtr block = engine_->box({{0, 0, 0}, {20, 20, 10}});
    const SolidPtr drilled = engine_->subtract(block, engine_->cylinder(0.1, 12, 16, {0, 0, 1}, {10, 10, -1}));
    QCOMPARE(of(engine_->meshFromSolid(drilled, {}, "drilled")).holes, 1);
    const SolidPtr two = engine_->unionOf({block, engine_->box({{30, 0, 0}, {30.1, 0.1, 0.1}})});
    QCOMPARE(of(engine_->meshFromSolid(two, {}, "two")).bodies, 2);
    // A hole through a thin sheet lies everywhere within the budget of the undrilled sheet's faces: distance alone would accept losing it.
    const SolidPtr sheet = engine_->box({{0, 0, 0}, {20, 20, 0.3}});
    const SolidPtr pierced = engine_->subtract(sheet, engine_->cylinder(0.1, 2, 16, {0, 0, 1}, {10, 10, -1}));
    const MeshPayload whole = engine_->meshFromSolid(sheet, {}, "sheet"), holed = engine_->meshFromSolid(pierced, {}, "pierced");
    QVERIFY(sampledSurfaceDeviationMm(whole, holed) < kRepairBudgetFloorMm);
    QCOMPARE(of(whole).holes, 0);
    QCOMPARE(of(holed).holes, 1);
  }
  void tolerances_scaleRotationAndTessellationDoNotChangeTheAnswer() {
    struct Shape { const char* name; MeshPayload mesh; };
    for (const double scale : {0.5, 1.0, 3.0})
      for (const int fine : {1, 2}) {
        for (Shape s : {Shape{"torus", torus(25, 8, 36 * fine, 18 * fine)}, Shape{"frustum", frustum(20, 8, 35, 36 * fine)}, Shape{"cylinder", cylinder(15, 40, 36 * fine)}}) {
          for (double& c : s.mesh.positions) c *= scale;
          rotate(s.mesh, 1, 2, 3, 37);
          const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(s.mesh, s.name));
          QVERIFY2(o.success(), (std::string(s.name) + " at scale " + std::to_string(scale) + " x" + std::to_string(fine) + ": " + describe(o)).c_str());
        }
      }
  }
  void threads_theDirectionScanGivesTheSameAnswerOnAnyNumber() {
    const MeshPayload dense = sphere(30, 120, 240);  // above the size at which the scan uses helpers
    std::string first;
    for (const int threads : {1, 2, 4}) {
      MasterMoldEngineHooks hooks;
      hooks.maxThreads = threads;
      double scanMs = 0;
      hooks.onStage = [&](const MasterMoldProgressStage& s) {
        if (s.stage == "searching_release_axes") scanMs = -s.elapsedMs;
        else if (s.stage == "choosing_seam" && scanMs < 0) scanMs += s.elapsedMs;
      };
      const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(dense, "threads"), {}, hooks);
      QVERIFY(o.success());
      qInfo("%d thread(s): direction scan %.0f ms", threads, scanMs);
      if (first.empty()) first = o.plan->fingerprint;
      QCOMPARE(o.plan->fingerprint, first);
    }
  }
  void preflight_aDenseMeshIsCheckedInBoundedTime() {
    const MeshPayload m = sphere(30, 200, 400);  // ~160k triangles
    const std::vector<float> pos(m.positions.begin(), m.positions.end());
    const auto started = std::chrono::steady_clock::now();
    const MeshPreflightResult r = runMeshPreflight(pos, m.indices);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    qInfo("preflight of %zu triangles: %.1f s, status %s, self-intersection checked: %d", m.triangleCount(), s, r.status.c_str(), r.selfIntersectionChecked ? 1 : 0);
    QVERIFY(r.selfIntersectionChecked);
    QVERIFY(s < 30);
    for (const auto& issue : r.issues) QVERIFY2(issue.code != "self_intersection", issue.message.c_str());
  }
  void preflight_realFixtureFromEnvironment() {
    const QByteArray path = qgetenv("CRAFT_PREFLIGHT_STL");
    if (path.isEmpty()) QSKIP("CRAFT_PREFLIGHT_STL is not set");
    QFile f(QString::fromLocal8Bit(path));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    quint32 count = 0;
    memcpy(&count, bytes.constData() + 80, 4);
    std::vector<float> pos;
    std::vector<std::uint32_t> idx;
    for (quint32 i = 0; i < count; ++i) {
      const char* rec = bytes.constData() + 84 + static_cast<qsizetype>(i) * 50;
      for (int v = 0; v < 3; ++v) {
        float p[3];
        memcpy(p, rec + 12 + v * 12, 12);
        pos.insert(pos.end(), {p[0], p[1], p[2]});
        idx.push_back(i * 3 + static_cast<std::uint32_t>(v));
      }
    }
    const auto started = std::chrono::steady_clock::now();
    const MeshPreflightResult r = runMeshPreflight(pos, idx);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::string issues;
    for (const auto& i : r.issues) issues += " [" + i.code + ": " + i.message + "]";
    qInfo("PREFLIGHT %s: %u triangles, %.1f s, status %s, checked %d,%s", path.constData(), count, s, r.status.c_str(), r.selfIntersectionChecked ? 1 : 0, issues.c_str());
  }
  void coverage_aConvexPartLeavesNothingTrapped() {
    const MeshPayload m = sphere(25, 24, 48);
    const std::vector<float> pos(m.positions.begin(), m.positions.end());
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(pos, m.indices, 10, 96, 32, {});
    QVERIFY(c.ran);
    QVERIFY(c.best.trappedMm3 < 1e-6 * c.moldVolumeMm3 + 1.0);
    QVERIFY(c.bestOpposing.trappedMm3 < 1.0);
  }
  void coverage_anEnclosedCavityIsTrappedForEveryPairOfDirections() {
    MeshPayload outer = sphere(25, 24, 48), inner = sphere(10, 24, 48);
    const std::uint32_t base = static_cast<std::uint32_t>(outer.vertexCount());
    outer.positions.insert(outer.positions.end(), inner.positions.begin(), inner.positions.end());
    for (std::size_t i = 0; i < inner.indices.size(); i += 3) outer.indices.insert(outer.indices.end(), {inner.indices[i] + base, inner.indices[i + 2] + base, inner.indices[i + 1] + base});
    const std::vector<float> pos(outer.positions.begin(), outer.positions.end());
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(pos, outer.indices, 10, 128, 64, {});
    const double cavity = 4.0 / 3.0 * kPi * 10 * 10 * 10;
    QVERIFY2(c.best.trappedMm3 > 0.8 * cavity && c.best.trappedMm3 < 1.2 * cavity, qPrintable(QString("best pair traps %1 mm^3, the cavity is %2").arg(c.best.trappedMm3).arg(cavity)));
    QVERIFY(c.trappedComponents >= 1);
  }
  void coverage_aTwoDirectionPartHasAPairThatTrapsNothing() {
    // An L: an arm that goes sideways under an overhang. Opposite directions trap the pocket under the arm's roof; two directions at right angles free it.
    const MeshPayload plate = wavyPlate(20, 40, 4, 5, 6);
    const std::vector<float> pos(plate.positions.begin(), plate.positions.end());
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(pos, plate.indices, 12, 128, 64, {});
    QVERIFY(c.ran);
    QVERIFY2(c.bestOpposing.trappedMm3 < 0.002 * c.moldVolumeMm3, qPrintable(QString("the wavy plate has a column-simple curved seam, but the best opposing pair traps %1 mm^3").arg(c.bestOpposing.trappedMm3)));
  }
  void coverage_realFixtureFromEnvironment() {
    const QByteArray path = qgetenv("CRAFT_COVERAGE_STL");
    if (path.isEmpty()) QSKIP("CRAFT_COVERAGE_STL is not set");
    QFile f(QString::fromLocal8Bit(path));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    quint32 count = 0;
    memcpy(&count, bytes.constData() + 80, 4);
    std::vector<float> pos;
    std::vector<std::uint32_t> idx;
    for (quint32 i = 0; i < count; ++i) {
      const char* rec = bytes.constData() + 84 + static_cast<qsizetype>(i) * 50;
      for (int v = 0; v < 3; ++v) {
        float p[3];
        memcpy(p, rec + 12 + v * 12, 12);
        pos.insert(pos.end(), {p[0], p[1], p[2]});
        idx.push_back(i * 3 + static_cast<std::uint32_t>(v));
      }
    }
    const auto started = std::chrono::steady_clock::now();
    const CoverageAnalysis c = analyzeTwoDirectionCoverage(pos, idx, 10, qEnvironmentVariableIntValue("CRAFT_COVERAGE_RES") > 0 ? qEnvironmentVariableIntValue("CRAFT_COVERAGE_RES") : 128, 96, {});
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    qInfo("COVERAGE %s: %u tris, %.1f s, voxel %.3f mm, mold %.0f mm^3, %d directions, %d pairs", path.constData(), count, s, c.voxelMm, c.moldVolumeMm3, c.directions, c.pairs);
    qInfo("  best pair (%.2f %.2f %.2f) then (%.2f %.2f %.2f): traps %.1f mm^3 (%.4f %%), %d pocket(s), largest %.1f mm^3, centroid (%.1f %.1f %.1f)", c.best.first.x, c.best.first.y, c.best.first.z,
          c.best.second.x, c.best.second.y, c.best.second.z, c.best.trappedMm3, 100 * c.best.trappedFraction, c.trappedComponents, c.largestPocketMm3, c.trappedCentroid.x, c.trappedCentroid.y, c.trappedCentroid.z);
    qInfo("  best opposing pair (%.2f %.2f %.2f): traps %.1f mm^3 (%.4f %%)", c.bestOpposing.first.x, c.bestOpposing.first.y, c.bestOpposing.first.z, c.bestOpposing.trappedMm3, 100 * c.bestOpposing.trappedFraction);
  }
  void denseSphere_isBounded() {
    const MeshPayload m = sphere(30, 120, 240);  // ~57k triangles
    const auto started = std::chrono::steady_clock::now();
    const MasterMoldOutcome o = planTwoPartMasters(*engine_, seedFor(m, "dense"));
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    qInfo("dense sphere: %zu triangles, %.1f s, %s", m.triangleCount(), s, describe(o).c_str());
    QVERIFY2(o.success(), describe(o).c_str());
    QVERIFY2(s < 170, "the dense sphere exceeded the interactive budget");
  }
};

QTEST_APPLESS_MAIN(TstMasterTwoPart)
#include "tst_master_twopart.moc"
