// Step 080: exactly one release-validation contract in production. The release of a plan is certified by the sweeps (`verifySweep`, with the moved-apart check of a thin seam and the read-back of the
// exported meshes), and by nothing else: the faster verifiers of steps 069 to 079 (`TranslationClearance`, `InitialOverlap`) were not proven for the owner's film rule and are test code, and the
// test engines are not production. This test reads the sources of the production directories and fails if a second verifier appears in them, if the sweep is called from anywhere but the
// construction, or if a thread is detached anywhere but in the two places that give up a hung kernel call (each tested in `tst_master_resource_stress`).

#include <QtTest>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>

class TstMasterSingleReleaseContract : public QObject {
  Q_OBJECT

  static QMap<QString, QString> productionSources() {
    QMap<QString, QString> files;
    for (const char* dir : {"core", "app", "engines", "io", "viewport"}) {
      QDirIterator it(QStringLiteral(CRAFT_REPO_ROOT "/native/") + QLatin1String(dir), {"*.cpp", "*.h", "*.qml"}, QDir::Files, QDirIterator::Subdirectories);
      while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) files.insert(QDir(QStringLiteral(CRAFT_REPO_ROOT "/native")).relativeFilePath(path), QString::fromUtf8(f.readAll()));
      }
    }
    return files;
  }

 private slots:
  void noTestOnlyVerifierIsReachableFromProduction() {
    const QMap<QString, QString> files = productionSources();
    QVERIFY(files.size() > 100);
    for (auto it = files.begin(); it != files.end(); ++it)
      for (const char* testOnly : {"TranslationClearance", "InitialOverlap", "StallingMeshEngine", "MasterIndependentCheck", "TranslationClearance.h"})
        QVERIFY2(!it.value().contains(QLatin1String(testOnly)), qPrintable(it.key() + " mentions the test-only verifier " + QLatin1String(testOnly)));
  }

  void theSweepIsCalledOnlyByTheConstruction() {
    const QMap<QString, QString> files = productionSources();
    const QRegularExpression call(QStringLiteral("\\bverifySweep\\s*\\("));
    QStringList callers;
    for (auto it = files.begin(); it != files.end(); ++it)
      if (it.value().contains(call)) callers << it.key();
    callers.sort();
    // the definition and declaration, and the construction's calls: the six of a two-part plan, the two of a three-piece plan and the one that runs the same sweep on the exported meshes
    QCOMPARE(callers, (QStringList{QStringLiteral("core/master/MasterConstruction.cpp"), QStringLiteral("core/master/MasterSweep.cpp"), QStringLiteral("core/master/MasterSweep.h")}));
    const QString& construction = files.value(QStringLiteral("core/master/MasterConstruction.cpp"));
    QCOMPARE(construction.count(call), 9);  // the six of a two-part plan, the two of a three-piece plan, and the same sweep run again on the exported meshes (steps 076 and 077)
  }

  void aThreadIsDetachedOnlyWhereAHungKernelCallIsGivenUp() {
    const QMap<QString, QString> files = productionSources();
    QStringList detachers;
    for (auto it = files.begin(); it != files.end(); ++it)
      if (it.value().contains(QLatin1String(".detach()"))) detachers << it.key();
    detachers.sort();
    QCOMPARE(detachers, (QStringList{QStringLiteral("core/master/MasterReadBack.cpp"), QStringLiteral("core/master/MasterSweep.cpp")}));
  }
};

QTEST_GUILESS_MAIN(TstMasterSingleReleaseContract)
#include "tst_master_single_release_contract.moc"
