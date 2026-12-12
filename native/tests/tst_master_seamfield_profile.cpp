// Step 047: where the seam solvers spend their work. The solvers count what they do (triangle projections, cell clips and the share that miss, relaxation sweeps, the adaptive rounds, the
// vertices bounded again in each round, the leaves) and time their phases into a trace the caller installs; the trace changes no result. Four kinds of case: a planar one (a box, which the
// solver finds trivially satisfiable), a curved one (a wavy plate), a thin-column one (the plate clipped flat, turned, which the planner refines) and an exhausted one (a hollow ball, whose
// column holds mold that can leave neither way). Each is solved at the planner's grids (64 and 160 cells, then the adaptive solver from 64) and, for the planner's own runs, the whole plan is traced.

#include <QtTest>

#include <chrono>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "master/MasterSeamField.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;
using namespace craft::planner;

namespace {

struct Pull {
  PullTriangles tris;
  Bounds3 domain;
};

Pull pullAlongZ(const MeshPayload& mesh) {
  const std::vector<float> positions(mesh.positions.begin(), mesh.positions.end());
  Pull p;
  p.tris = pullTriangles(positions, mesh.indices, frameForAxis({0, 0, 1}));
  const double margin = 6.0;
  p.domain = {{p.tris.bounds.min.x - margin, p.tris.bounds.min.y - margin, 0}, {p.tris.bounds.max.x + margin, p.tris.bounds.max.y + margin, 0}};
  return p;
}

}  // namespace

class TstMasterSeamFieldProfile : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

  MeshPayload hollowBall() { return engine_->meshFromSolid(engine_->subtract(engine_->sphere(25, 24, Point3{0, 0, 0}), engine_->sphere(14, 24, Point3{0, 0, 0})), {}, "hollow ball"); }

  MeshPayload clippedWavyPlate() {
    const SolidPtr wavy = engine_->solidFromMesh(wavyPlate(20, 24, 4, 6, 3), 1e-4, "wavy plate");
    MeshPayload m = engine_->meshFromSolid(engine_->intersect(wavy, engine_->box({{-30, -30, -2}, {30, 30, 5}})), {}, "clipped wavy plate");
    rotate(m, 0.4, -0.6, 0.5, 63);
    return m;
  }

 private slots:
  void theSolversAreProfiledOnAPlanarACurvedAThinColumnAndAnExhaustedCase() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Case> cases{{"planar (box)", box(30, 20, 40)}, {"curved (wavy plate)", wavyPlate(20, 24, 4, 6, 3)}, {"exhausted (hollow ball)", hollowBall()}};
    for (const Case& c : cases) {
      SeamFieldTrace trace;
      HeightFieldAttempt u64, u160, adaptive;
      Pull pull;
      {
        const SeamFieldTraceScope scope(trace);
        pull = pullAlongZ(c.mesh);
        u64 = solveHeightField(pull.tris, pull.domain, 64, 1e-5, 1e-6, {});
        u160 = solveHeightField(pull.tris, pull.domain, 160, 1e-5, 1e-6, {});
        adaptive = solveAdaptiveHeightField(pull.tris, pull.domain, 64, 6, 1e-5, 0.1, {});
      }
      qInfo("%-24s %6zu triangles: project %.1f ms; grid 64 %s, grid 160 %s, adaptive %s", c.name, pull.tris.count(), 1e3 * trace.projectSeconds, u64.field ? "ok" : "no seam", u160.field ? "ok" : "no seam",
            adaptive.field ? "ok" : "no seam");
      qInfo("    uniform: %d calls (%d failed), %llu vertices, %llu triangles used, %llu cell clips (%.0f %% empty), %llu relax sweeps; bounds %.1f ms, relax %.1f ms, whole %.1f ms", trace.uniformCalls,
            trace.uniformFailed, static_cast<unsigned long long>(trace.uniformVertices), static_cast<unsigned long long>(trace.uniformTrianglesUsed), static_cast<unsigned long long>(trace.uniformCellClips),
            trace.uniformCellClips ? 100.0 * static_cast<double>(trace.uniformClipsEmpty) / static_cast<double>(trace.uniformCellClips) : 0.0, static_cast<unsigned long long>(trace.uniformRelaxSweeps),
            1e3 * trace.uniformBoundsSeconds, 1e3 * trace.uniformRelaxSeconds, 1e3 * trace.uniformSeconds);
      qInfo("    adaptive: %llu rounds, %llu vertex bounds (%llu triangle visits, %llu clips), leaves %llu at the end (most %llu), %llu relax sweeps; bounds %.1f ms, structure %.1f ms, relax %.1f ms, whole %.1f ms",
            static_cast<unsigned long long>(trace.adaptiveIterations), static_cast<unsigned long long>(trace.adaptiveVertexRounds), static_cast<unsigned long long>(trace.adaptiveTriangleVisits),
            static_cast<unsigned long long>(trace.adaptiveClips), static_cast<unsigned long long>(trace.adaptiveLeavesLast), static_cast<unsigned long long>(trace.adaptiveLeavesMax),
            static_cast<unsigned long long>(trace.adaptiveRelaxSweeps), 1e3 * trace.adaptiveBoundsSeconds, 1e3 * trace.adaptiveStructureSeconds, 1e3 * trace.adaptiveRelaxSeconds, 1e3 * trace.adaptiveSeconds);
      QCOMPARE(trace.uniformCalls, 2);
      QCOMPARE(trace.adaptiveCalls, 1);
      QVERIFY(trace.uniformCellClips > 0 && trace.adaptiveIterations >= 1);
      // a trace changes no result: the same solve with none installed gives the same seam
      const HeightFieldAttempt again = solveHeightField(pull.tris, pull.domain, 64, 1e-5, 1e-6, {});
      QCOMPARE(again.field != nullptr, u64.field != nullptr);
      if (again.field) QVERIFY(again.field->h == u64.field->h);
      else QCOMPARE(again.worstGapMm, u64.worstGapMm);
    }
  }

  void aWholePlanIsTracedAndTheShareOfTheSolversIsSaid() {
    struct Case {
      const char* name;
      MeshPayload mesh;
    };
    const std::vector<Case> cases{{"planar (box)", box(30, 20, 40)}, {"curved (wavy plate)", wavyPlate(20, 24, 4, 6, 3)}, {"thin column (clipped plate, turned)", clippedWavyPlate()}, {"exhausted (hollow ball)", hollowBall()}};
    for (const Case& c : cases) {
      SeamFieldTrace trace;
      MasterMoldOutcome o;
      const auto t0 = std::chrono::steady_clock::now();
      {
        const SeamFieldTraceScope scope(trace);
        o = planTwoPartMasters(*engine_, seedFor(c.mesh, c.name));
      }
      const double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      const double solvers = trace.projectSeconds + trace.uniformSeconds + trace.adaptiveSeconds;
      qInfo("%-36s %s in %6.2f s: the seam solvers %6.3f s (%4.1f %%): %d projections (%.3f s), %d uniform solves (%.3f s), %d adaptive (%.3f s)", c.name, o.success() ? "planned" : "refused", total, solvers,
            100 * solvers / total, trace.projections, trace.projectSeconds, trace.uniformCalls, trace.uniformSeconds, trace.adaptiveCalls, trace.adaptiveSeconds);
    }
  }
};

QTEST_GUILESS_MAIN(TstMasterSeamFieldProfile)
#include "tst_master_seamfield_profile.moc"
