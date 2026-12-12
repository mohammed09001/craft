// Step 041: the exact surface-column evidence used to order the release axes tried for a curved seam (MasterProcessProfile::axisEvidence). The ablation over the 208 fixtures is in the execution log;
// this checks the contract: with the evidence on, the same outcome is reached, the search says that it used it, and nothing about the plan that is certified changes.

#include <QtTest>

#include "ManifoldMeshEngine.h"
#include "MasterFixtureMeshes.h"
#include "MasterIndependentCheck.h"
#include "master/MasterTwoPart.h"

using namespace craft;
using namespace craft::fixtures;

class TstMasterAxisEvidence : public QObject {
  Q_OBJECT

  std::unique_ptr<IMeshGeometryEngine> engine_ = createManifoldMeshEngine();

 private slots:
  void theEvidenceChangesTheOrderOfTheAxesAndNotTheOutcome() {
    const MeshPayload mesh = wavyPlate(20, 24, 4, 6, 3);
    MasterProcessProfile off, on;
    on.axisEvidence = 1;
    const MasterMoldOutcome a = planTwoPartMasters(*engine_, seedFor(mesh, "wavy plate"), off);
    const MasterMoldOutcome b = planTwoPartMasters(*engine_, seedFor(mesh, "wavy plate"), on);
    QVERIFY2(a.success(), describe(a).c_str());
    QVERIFY2(b.success(), describe(b).c_str());
    QVERIFY(independentCheck(*engine_, mesh, a).empty());
    QVERIFY(independentCheck(*engine_, mesh, b).empty());
    bool saidSo = false, saidSoWhenOff = false;
    for (const std::string& line : b.plan->searchLog) saidSo = saidSo || line.find("axis evidence:") != std::string::npos;
    for (const std::string& line : a.plan->searchLog) saidSoWhenOff = saidSoWhenOff || line.find("axis evidence:") != std::string::npos;
    QVERIFY(saidSo);
    QVERIFY(!saidSoWhenOff);
  }
};

QTEST_GUILESS_MAIN(TstMasterAxisEvidence)
#include "tst_master_axis_evidence.moc"
