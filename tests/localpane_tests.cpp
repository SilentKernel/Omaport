#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <functional>

#include "backend.h"
#include "listing.h"
#include "localpane.h"
#include "navigator.h"
#include "rcdaemon.h"
#include "settings.h"
#include "transfers.h"

// The local pane: the second half of a two-sided browser, and the only way a
// file leaves Omaport by hand.
//
// Nothing here is mocked. The pane lists real directories through a real
// `rclone rcd` on rclone's own `:local:` backend, and every claim about a
// transfer is checked against the bytes on disk rather than against the model
// that queued it. `$HOME` is pointed at a temporary directory for the whole
// suite, so "falls back to the user's home" is an assertion this can make
// without going anywhere near the actual one.
class LocalPaneTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void theStartingFolderIsRememberedUnlessItHasGone();
    void aLocalPathIsANavigatorPathAndBackAgain();

    void thePaneOpensOnHomeTheFirstTime();
    void thePaneListsWhatIsActuallyOnDisk();
    void walkingTheTreeNeverEscapesTheRoot();

    void uploadingTheSelectionCopiesTheBytesToTheRemote();
    void downloadingLandsInTheFolderThePaneIsShowing();
    void aDownloadIntoTheOpenFolderShowsUpWithoutAManualRefresh();
    void anUploadStillRefreshesTheRemoteThatReceivedIt();
    void rowsThatAreNotThereAreDroppedRatherThanInvented();

    void theFolderIsWrittenDownAsTheUserMovesAndComesBackNextTime();
    void aRememberedFolderThatHasGoneOpensHomeAndKeepsTheOldOneWrittenDown();
    void thePaneComesBackOpenWhenItWasLeftOpen();

private:
    // Connects the browser to `directory` through the real Connector, exactly
    // as clicking a Local-disk bookmark does, and waits for its first listing.
    bool openRemote(const QString &directory);
    // Points the pane at `directory` and waits for the listing to land.
    bool openLocalFolder(const QString &directory);
    bool waitForDaemon();
    static bool waitFor(const std::function<bool()> &done, int timeoutMs = 30000);
    static void writeFile(const QString &path, const QByteArray &contents);
    static QByteArray readFile(const QString &path);

    QTemporaryDir m_config;
    QTemporaryDir m_home;
    QByteArray m_originalHome;
    Backend *m_backend = nullptr;
};

void LocalPaneTests::initTestCase() {
    QVERIFY(m_config.isValid());
    QVERIFY(m_home.isValid());

    // Nothing in this suite may read or write the machine's real config or
    // home: the pane persists a folder, and the fallback under test is
    // literally "the user's home".
    qputenv("XDG_CONFIG_HOME", m_config.path().toUtf8());
    qputenv("OMAPORT_OMARCHY_STATE", m_config.filePath(QStringLiteral("omarchy-state")).toUtf8());
    qputenv("OMAPORT_OMARCHY_CONFIG", m_config.filePath(QStringLiteral("omarchy")).toUtf8());
    m_originalHome = qgetenv("HOME");
    qputenv("HOME", m_home.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    QCOMPARE(QDir::homePath(), m_home.path());

    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");

    m_backend = new Backend(this);
    m_backend->bookmarks()->setStorePath(m_config.filePath(QStringLiteral("bookmarks.json")));
    m_backend->bookmarks()->load();
    // Headless: the overwrite prompt is a dialog nobody is here to answer.
    m_backend->transfers()->setDefaultPolicy(QStringLiteral("overwrite"));
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
}

void LocalPaneTests::cleanupTestCase() {
    if (!m_originalHome.isEmpty())
        qputenv("HOME", m_originalHome);
}

bool LocalPaneTests::waitForDaemon() {
    if (m_backend->rcloneReady())
        return true;
    QSignalSpy readySpy(m_backend->rclone(), &RcDaemon::ready);
    return readySpy.wait(20000);
}

bool LocalPaneTests::waitFor(const std::function<bool()> &done, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

void LocalPaneTests::writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(contents), qint64(contents.size()));
    file.close();
}

QByteArray LocalPaneTests::readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

bool LocalPaneTests::openRemote(const QString &directory) {
    QVariantMap map;
    map.insert(QStringLiteral("nickname"), QStringLiteral("the far end"));
    map.insert(QStringLiteral("type"), QStringLiteral("local"));
    map.insert(QStringLiteral("path"), directory);
    const QString id = m_backend->bookmarks()->put(map);

    QSignalSpy loadedSpy(m_backend->listing(), &ListingModel::loaded);
    m_backend->connector()->resolve(id);
    return waitFor([&loadedSpy] { return !loadedSpy.isEmpty(); });
}

bool LocalPaneTests::openLocalFolder(const QString &directory) {
    ListingModel *listing = m_backend->localPane()->listing();
    QSignalSpy loadedSpy(listing, &ListingModel::loaded);
    m_backend->localPane()->openFolder(directory);
    if (!waitFor([&loadedSpy] { return !loadedSpy.isEmpty(); }))
        return false;
    return QDir(m_backend->localPane()->directory()) == QDir(directory);
}

// ── The rule the user asked for, on its own ───────────────────────────────
void LocalPaneTests::theStartingFolderIsRememberedUnlessItHasGone() {
    const QString home = QDir::homePath();

    // First run: nothing remembered.
    QCOMPARE(localpane::startingFolder(QString()), home);

    // A folder that is still there is where the pane opens.
    QTemporaryDir kept;
    QVERIFY(kept.isValid());
    QCOMPARE(localpane::startingFolder(kept.path()), QDir(kept.path()).absolutePath());

    // One that has been deleted or moved since is not an error to report — it
    // is simply not where the pane opens any more.
    QString gonePath;
    {
        QTemporaryDir gone;
        QVERIFY(gone.isValid());
        gonePath = gone.path();
    }
    QVERIFY(!QFileInfo::exists(gonePath));
    QCOMPARE(localpane::startingFolder(gonePath), home);

    // A path that is a file rather than a directory is the same story.
    const QString file = kept.filePath(QStringLiteral("not-a-folder.txt"));
    writeFile(file, "x");
    QCOMPARE(localpane::startingFolder(file), home);

    // And one nobody may enter: readable in the listing sense is not the
    // question, being able to walk into it is.
    const QString sealed = kept.filePath(QStringLiteral("sealed"));
    QVERIFY(QDir().mkpath(sealed));
    QVERIFY(QFile::setPermissions(sealed, QFile::WriteOwner));
    QCOMPARE(localpane::startingFolder(sealed), home);
    QVERIFY(QFile::setPermissions(sealed, QFile::ReadOwner | QFile::WriteOwner
                                              | QFile::ExeOwner));
}

void LocalPaneTests::aLocalPathIsANavigatorPathAndBackAgain() {
    // The pane browses `:local:/`, so a path is the absolute one without its
    // leading slash — and the root of the filesystem is the root of the pane.
    QCOMPARE(localpane::localFs(), QStringLiteral(":local:/"));
    QCOMPARE(localpane::pathForDirectory(QStringLiteral("/home/me/Documents")),
             QStringLiteral("home/me/Documents"));
    QCOMPARE(localpane::pathForDirectory(QStringLiteral("/home/me/../me/./Docs/")),
             QStringLiteral("home/me/Docs"));
    QCOMPARE(localpane::pathForDirectory(QStringLiteral("/")), QString());
    QCOMPARE(localpane::directoryForPath(QStringLiteral("home/me")),
             QStringLiteral("/home/me"));
    QCOMPARE(localpane::directoryForPath(QString()), QStringLiteral("/"));
}

// ── The pane itself ───────────────────────────────────────────────────────
void LocalPaneTests::thePaneOpensOnHomeTheFirstTime() {
    // Nothing was ever remembered in this run's config, so the pane the
    // Backend built at startup is showing the user's home.
    QVERIFY(waitFor([this] { return m_backend->localPane()->navigator()->isConnected(); }));
    QCOMPARE(QDir(m_backend->localPane()->directory()), QDir(QDir::homePath()));
    // And it is closed until asked for: Omaport opens in its one-pane shape.
    QVERIFY(!m_backend->localPane()->isVisible());
    m_backend->localPane()->toggle();
    QVERIFY(m_backend->localPane()->isVisible());
    m_backend->localPane()->toggle();
    QVERIFY(!m_backend->localPane()->isVisible());
}

void LocalPaneTests::thePaneListsWhatIsActuallyOnDisk() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeFile(dir.filePath(QStringLiteral("alpha.txt")), "alpha");
    writeFile(dir.filePath(QStringLiteral("beta.txt")), "beta beta");
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("photos"))));

    QVERIFY(openLocalFolder(dir.path()));

    ListingModel *listing = m_backend->localPane()->listing();
    QCOMPARE(listing->count(), 3);
    // Folders first, then names: the same rule the remote side sorts by.
    QCOMPARE(listing->get(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("photos"));
    QVERIFY(listing->get(0).value(QStringLiteral("isDir")).toBool());
    QCOMPARE(listing->get(1).value(QStringLiteral("name")).toString(),
             QStringLiteral("alpha.txt"));
    QCOMPARE(listing->get(1).value(QStringLiteral("size")).toLongLong(), qint64(5));
    QCOMPARE(listing->get(2).value(QStringLiteral("size")).toLongLong(), qint64(9));
}

void LocalPaneTests::walkingTheTreeNeverEscapesTheRoot() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("inner"))));
    writeFile(dir.filePath(QStringLiteral("inner/deep.txt")), "deep");

    QVERIFY(openLocalFolder(dir.path()));
    Navigator *nav = m_backend->localPane()->navigator();
    ListingModel *listing = m_backend->localPane()->listing();

    nav->descend(QStringLiteral("inner"));
    QVERIFY(waitFor([listing] { return listing->count() == 1; }));
    QCOMPARE(QDir(m_backend->localPane()->directory()),
             QDir(dir.filePath(QStringLiteral("inner"))));

    nav->up();
    QVERIFY(waitFor([this, &dir] {
        return QDir(m_backend->localPane()->directory()) == QDir(dir.path());
    }));
    QVERIFY(nav->canGoBack());

    // The filesystem root is the top of the pane, and `..` there stays there
    // rather than addressing something that does not exist.
    m_backend->localPane()->openFolder(QStringLiteral("/"));
    QCOMPARE(m_backend->localPane()->directory(), QStringLiteral("/"));
    nav->up();
    QCOMPARE(m_backend->localPane()->directory(), QStringLiteral("/"));
}

// ── Both directions, byte for byte ────────────────────────────────────────
void LocalPaneTests::uploadingTheSelectionCopiesTheBytesToTheRemote() {
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid());
    QVERIFY(local.isValid());
    writeFile(local.filePath(QStringLiteral("one.txt")), "the first file\n");
    writeFile(local.filePath(QStringLiteral("two.txt")), "the second file\n");

    QVERIFY(openRemote(remote.path()));
    QVERIFY(openLocalFolder(local.path()));
    QCOMPARE(m_backend->localPane()->listing()->count(), 2);

    QSignalSpy drained(m_backend->transfers(), &TransferModel::queueDrained);
    // Exactly what a drag from the local pane to the remote one calls, and
    // what Ctrl+Up calls with the pane open.
    m_backend->uploadLocalRows(QVariantList{0, 1});
    QVERIFY2(waitFor([&drained] { return !drained.isEmpty(); }, 60000),
             "the upload queue never drained");

    QCOMPARE(readFile(remote.filePath(QStringLiteral("one.txt"))),
             QByteArray("the first file\n"));
    QCOMPARE(readFile(remote.filePath(QStringLiteral("two.txt"))),
             QByteArray("the second file\n"));
}

void LocalPaneTests::downloadingLandsInTheFolderThePaneIsShowing() {
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid());
    QVERIFY(local.isValid());
    writeFile(remote.filePath(QStringLiteral("report.txt")), "a report worth having\n");

    QVERIFY(openRemote(remote.path()));
    QVERIFY(openLocalFolder(local.path()));

    // The download folder is deliberately somewhere else entirely: the point
    // of the pane is that a download goes where you are looking.
    QTemporaryDir elsewhere;
    QVERIFY(elsewhere.isValid());
    m_backend->transfers()->setDownloadFolder(elsewhere.path());

    const int row = m_backend->listing()->rowOfName(QStringLiteral("report.txt"));
    QVERIFY(row >= 0);

    QSignalSpy drained(m_backend->transfers(), &TransferModel::queueDrained);
    m_backend->downloadRowsToLocal(QVariantList{row});
    QVERIFY2(waitFor([&drained] { return !drained.isEmpty(); }, 60000),
             "the download queue never drained");

    QCOMPARE(readFile(local.filePath(QStringLiteral("report.txt"))),
             QByteArray("a report worth having\n"));
    QVERIFY(!QFileInfo::exists(elsewhere.filePath(QStringLiteral("report.txt"))));
}

// ── And both sides show what just happened ────────────────────────────────
void LocalPaneTests::aDownloadIntoTheOpenFolderShowsUpWithoutAManualRefresh() {
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid());
    QVERIFY(local.isValid());
    writeFile(remote.filePath(QStringLiteral("arrival.txt")), "here I am\n");

    QVERIFY(openRemote(remote.path()));
    QVERIFY(openLocalFolder(local.path()));
    QCOMPARE(m_backend->localPane()->listing()->count(), 0);

    const int row = m_backend->listing()->rowOfName(QStringLiteral("arrival.txt"));
    QVERIFY(row >= 0);
    m_backend->downloadRowsToLocal(QVariantList{row});

    // Nobody presses refresh: the file has to appear in the pane on its own,
    // or the transfer reads as one that failed.
    ListingModel *listing = m_backend->localPane()->listing();
    QVERIFY2(waitFor([listing] {
                 return listing->rowOfName(QStringLiteral("arrival.txt")) >= 0;
             }, 60000),
             "the downloaded file never appeared in the local pane");
}

void LocalPaneTests::anUploadStillRefreshesTheRemoteThatReceivedIt() {
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid());
    QVERIFY(local.isValid());
    writeFile(local.filePath(QStringLiteral("outbound.txt")), "on its way\n");

    QVERIFY(openRemote(remote.path()));
    QVERIFY(openLocalFolder(local.path()));
    QCOMPARE(m_backend->listing()->count(), 0);

    m_backend->uploadLocalRows(QVariantList{0});

    ListingModel *listing = m_backend->listing();
    QVERIFY2(waitFor([listing] {
                 return listing->rowOfName(QStringLiteral("outbound.txt")) >= 0;
             }, 60000),
             "the uploaded file never appeared in the remote pane");
}

void LocalPaneTests::rowsThatAreNotThereAreDroppedRatherThanInvented() {
    QTemporaryDir local;
    QVERIFY(local.isValid());
    writeFile(local.filePath(QStringLiteral("only.txt")), "one");
    QVERIFY(openLocalFolder(local.path()));

    const QVariantList paths =
        m_backend->localPane()->pathsFor(QVariantList{0, 7, -1});
    QCOMPARE(paths.size(), 1);
    QCOMPARE(QFileInfo(paths.first().toString()).absoluteFilePath(),
             QFileInfo(local.filePath(QStringLiteral("only.txt"))).absoluteFilePath());
}

// ── The folder memory, through the real store ─────────────────────────────
void LocalPaneTests::theFolderIsWrittenDownAsTheUserMovesAndComesBackNextTime() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("projects"))));

    QVERIFY(openLocalFolder(dir.filePath(QStringLiteral("projects"))));
    // Written through the ordinary preference store, atomically, the moment
    // the pane moved.
    QCOMPARE(QDir(m_backend->settings()->localFolder()),
             QDir(dir.filePath(QStringLiteral("projects"))));

    const QString store = m_backend->settings()->storePath();
    QFile file(store);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(QDir(saved.value(QStringLiteral("localFolder")).toString()),
             QDir(dir.filePath(QStringLiteral("projects"))));

    // Next time round, that is where it opens.
    QCOMPARE(localpane::startingFolder(m_backend->settings()->localFolder()),
             QDir(dir.filePath(QStringLiteral("projects"))).absolutePath());
}

void LocalPaneTests::aRememberedFolderThatHasGoneOpensHomeAndKeepsTheOldOneWrittenDown() {
    QString gonePath;
    {
        QTemporaryDir gone;
        QVERIFY(gone.isValid());
        gonePath = QDir(gone.path()).absolutePath();
        QVERIFY(openLocalFolder(gonePath));
    }
    QVERIFY(!QFileInfo::exists(gonePath));
    QCOMPARE(QDir(m_backend->settings()->localFolder()), QDir(gonePath));

    // A fresh Backend, reading the same store: the folder it remembers is not
    // there any more, so it opens home — and leaves the stored folder alone,
    // because a directory that is merely unplugged today is still the one the
    // user chose.
    Backend second;
    QVERIFY(waitFor([&second] { return second.rcloneReady(); }));
    QVERIFY(waitFor([&second] { return second.localPane()->navigator()->isConnected(); }));
    QCOMPARE(QDir(second.localPane()->directory()), QDir(QDir::homePath()));
    QCOMPARE(second.settings()->localFolder(), gonePath);
}

// ── The window shape, through the same store ──────────────────────────────
void LocalPaneTests::thePaneComesBackOpenWhenItWasLeftOpen() {
    QVERIFY(!m_backend->localPane()->isVisible());
    // What Ctrl+L does.
    m_backend->localPane()->toggle();
    QVERIFY(m_backend->localPane()->isVisible());
    QCOMPARE(m_backend->settings()->localPaneVisible(), true);

    // Written down there and then, atomically, like every other preference.
    const QString store = m_backend->settings()->storePath();
    const auto savedVisibility = [&store] {
        QFile file(store);
        return file.open(QIODevice::ReadOnly)
               && QJsonDocument::fromJson(file.readAll())
                      .object()
                      .value(QStringLiteral("localPaneVisible"))
                      .toBool();
    };
    QVERIFY(savedVisibility());

    {
        // A fresh Backend, reading the same store: two panes before anyone
        // touches a key.
        Backend second;
        QVERIFY(waitFor([&second] { return second.rcloneReady(); }));
        QVERIFY(second.localPane()->isVisible());
    }

    // And closing it is remembered just as well.
    m_backend->localPane()->toggle();
    QVERIFY(!m_backend->localPane()->isVisible());
    QVERIFY(!savedVisibility());

    Backend third;
    QVERIFY(waitFor([&third] { return third.rcloneReady(); }));
    QVERIFY(!third.localPane()->isVisible());
}

QTEST_MAIN(LocalPaneTests)
#include "localpane_tests.moc"
