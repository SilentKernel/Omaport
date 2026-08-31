#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "backend.h"
#include "listing.h"
#include "localpane.h"
#include "settings.h"
#include "transfers.h"

// The preferences, their store, and — the part that actually matters —
// the wiring that makes them bite. A preference that saves perfectly and never
// reaches the model it names is worse than no preference at all, so the last
// tests here run against a real Backend rather than against Settings alone.
class SettingsTests : public QObject {
    Q_OBJECT

private slots:
    void init();
    void aFreshInstallGetsTheDefaults();
    void everySettingSurvivesARestart();
    void concurrencyIsClampedToWhatTheQueueCanUse();
    void writingIsAtomicAndPrivate();
    void aDamagedFileIsLeftAloneAndNeverOverwritten();
    void theBackendHandsThePreferencesToTheModels();
    void changingAPreferenceReachesTheModelImmediately();

private:
    QTemporaryDir m_dir;
    QString storePath() const { return m_dir.filePath(QStringLiteral("settings.json")); }
    // Where a Backend built in this process will look for its preferences.
    // QStandardPaths' test mode redirects it, but not into a directory that is
    // fresh per run, so every test that builds a Backend clears it first.
    static QString appStorePath() {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
            .filePath(QStringLiteral("settings.json"));
    }
    static void clearAppStore() {
        QStandardPaths::setTestModeEnabled(true);
        QDir().mkpath(QFileInfo(appStorePath()).absolutePath());
        QFile::remove(appStorePath());
    }
};

void SettingsTests::init() {
    QVERIFY(m_dir.isValid());
    QFile::remove(storePath());
}

void SettingsTests::aFreshInstallGetsTheDefaults() {
    Settings settings;
    settings.setStorePath(storePath());

    QCOMPARE(settings.downloadFolder(), QString());
    QCOMPARE(settings.concurrentTransfers(), Settings::DefaultConcurrency);
    // Dotfiles are a remote's plumbing until someone says otherwise, and a
    // delete on a remote is never undoable.
    QCOMPARE(settings.showHidden(), false);
    QCOMPARE(settings.confirmOnDelete(), true);
    // And a fresh install opens in its one-pane shape.
    QCOMPARE(settings.localPaneVisible(), false);
    // A missing file is a fresh install, not a failure.
    QCOMPARE(settings.error(), QString());
    QVERIFY(!settings.loadFailed());
}

void SettingsTests::everySettingSurvivesARestart() {
    {
        Settings settings;
        settings.setStorePath(storePath());

        QSignalSpy folderSpy(&settings, &Settings::downloadFolderChanged);
        settings.setDownloadFolder(m_dir.path());
        settings.setConcurrentTransfers(7);
        settings.setShowHidden(true);
        settings.setConfirmOnDelete(false);
        settings.setLocalPaneVisible(true);
        // No Apply button anywhere: each setter writes.
        QCOMPARE(folderSpy.count(), 1);
        QVERIFY(QFile::exists(storePath()));
    }

    Settings reopened;
    reopened.setStorePath(storePath());
    QCOMPARE(reopened.downloadFolder(), m_dir.path());
    QCOMPARE(reopened.concurrentTransfers(), 7);
    QCOMPARE(reopened.showHidden(), true);
    QCOMPARE(reopened.confirmOnDelete(), false);
    QCOMPARE(reopened.localPaneVisible(), true);
}

void SettingsTests::concurrencyIsClampedToWhatTheQueueCanUse() {
    Settings settings;
    settings.setStorePath(storePath());

    settings.setConcurrentTransfers(0);
    QCOMPARE(settings.concurrentTransfers(), Settings::MinConcurrency);
    settings.setConcurrentTransfers(9999);
    QCOMPARE(settings.concurrentTransfers(), Settings::MaxConcurrency);

    // A hand-edited file is clamped on the way in too, so nothing can wedge
    // the queue at zero from outside the app.
    QFile file(storePath());
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("concurrentTransfers"), -4}})
                   .toJson());
    file.close();

    Settings reopened;
    reopened.setStorePath(storePath());
    QCOMPARE(reopened.concurrentTransfers(), Settings::MinConcurrency);
}

void SettingsTests::writingIsAtomicAndPrivate() {
    Settings settings;
    settings.setStorePath(storePath());
    settings.setShowHidden(true);

    // Temp file, renamed: nothing is left behind for the next run to find.
    QVERIFY(!QFile::exists(storePath() + QStringLiteral(".tmp")));
    const QFile::Permissions permissions = QFile(storePath()).permissions();
    QVERIFY(!(permissions & QFile::ReadGroup));
    QVERIFY(!(permissions & QFile::ReadOther));
}

void SettingsTests::aDamagedFileIsLeftAloneAndNeverOverwritten() {
    const QByteArray damaged("{ this is not json");
    {
        QFile file(storePath());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(damaged);
    }

    Settings settings;
    settings.setStorePath(storePath());

    // Defaults for this session, and a sentence saying what happened.
    QCOMPARE(settings.concurrentTransfers(), Settings::DefaultConcurrency);
    QVERIFY(settings.loadFailed());
    QVERIFY(settings.error().contains(QStringLiteral("settings.json")));

    settings.setShowHidden(true);
    QVERIFY(!settings.persist());

    // Whatever is in there, it is the user's.
    QFile file(storePath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), damaged);
}

void SettingsTests::theBackendHandsThePreferencesToTheModels() {
    // Written before the Backend exists, which is the case that matters: this
    // is what a restart looks like.
    {
        Settings settings;
        settings.setStorePath(storePath());
        settings.setConcurrentTransfers(2);
        settings.setShowHidden(true);
        settings.setDownloadFolder(m_dir.path());
        settings.setLocalPaneVisible(true);
    }

    clearAppStore();
    QVERIFY(QFile::copy(storePath(), appStorePath()));

    Backend backend;
    QCOMPARE(backend.settings()->concurrentTransfers(), 2);
    QCOMPARE(backend.transfers()->concurrencyLimit(), 2);
    QCOMPARE(backend.listing()->showHidden(), true);
    QCOMPARE(backend.transfers()->downloadFolder(), m_dir.path());
    // The window shape is a preference like the others: open last time, open
    // now, before a single key is pressed.
    QCOMPARE(backend.localPane()->isVisible(), true);
}

void SettingsTests::changingAPreferenceReachesTheModelImmediately() {
    clearAppStore();

    Backend backend;
    // The shipped defaults, seen through the models rather than the store.
    QCOMPARE(backend.transfers()->concurrencyLimit(), Settings::DefaultConcurrency);
    QCOMPARE(backend.listing()->showHidden(), false);

    backend.settings()->setShowHidden(true);
    QCOMPARE(backend.listing()->showHidden(), true);

    backend.settings()->setConcurrentTransfers(8);
    QCOMPARE(backend.transfers()->concurrencyLimit(), 8);
}

QTEST_MAIN(SettingsTests)

#include "settings_tests.moc"
