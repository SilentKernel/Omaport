#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QRegularExpression>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QKeySequence>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "backend.h"
#include "theme.h"
#include "settings.h"
#include "fileeditor.h"
#include "fileinfo.h"
#include "listing.h"
#include "localpane.h"
#include "transfers.h"
#include "navigator.h"
#include "rcdaemon.h"

// The QML shell, driven headlessly: the bookmark list, the connection dialog's
// field logic, and the wiring that turns a resolved connection into rows on
// screen. Everything runs against the real Backend — the only thing faked is
// the platform, which is `offscreen`.
class UiTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void mainQmlLoadsTheBookmarkList();
    void theDialogShowsTheFieldsEachProtocolActuallyHas();
    void theSftpAuthSelectorDefaultsToWhateverCanActuallyWork();
    void theBrowserStartsInItsDisconnectedState();
    void aListingReachesTheTable();
    void navigatingDescendsAndComesBack();
    void aFailedListingReachesTheErrorBar();
    void theTransferPanelStaysOutOfTheWayUntilThereIsAQueue();
    void theInfoDrawerShowsTheSelectedFile();
    void thePermissionControlsRenderDeadWithTheirReasonShowing();
    void editingAFolderIsRefusedRatherThanHalfDone();
    void theHelpSheetOpensAndCloses();
    void theHelpSheetDocumentsEveryShortcutThatExists();
    void thePreferencesDialogWritesThroughToTheStore();
    void withoutRcloneTheBrowserSaysSoInsteadOfSittingEmpty();
    void theAccentButtonWritesItsLabelInAColourThatCanBeRead();
    void anUploadIntoTheOpenFolderShowsUpWithoutAManualRefresh();
    void theExportDialogOffersOneTwoOrAllOfTheBookmarks();
    void theSelectedRowStandsOutFromTheRowsAroundIt();
    void aClickedRowStaysSelectedAfterTheClick();
    void ctrlAndShiftClickBuildASelectionOfMoreThanOneRow();
    void deletingASelectionSaysHowManyRatherThanNamingOne();
    void downloadingASelectionQueuesEveryRowInIt();
    void theMouseSideButtonsWalkTheHistory();
    void noQmlSourceHardcodesATextSize();
    void theLocalPaneOpensOnCtrlLAndOnItsButton();
    void bothPanesAreRealTablesWithSelectionsOfTheirOwn();
    void aDropFromOnePaneIntoTheOtherTransfersThatWay();
    void theTransferKeysFollowTheLocalPaneWhenItIsOpen();
    void aRowDraggedFromOnePaneToTheOtherIsARealGesture();
    void everyTransferRowPaintsItsOwnTransfer();
    void theServerPaneSitsLeftOfTheLocalOne();

private:
    // The cell delegate at (row, column), or nullptr when the TableView has
    // not instantiated it. A TableView creates delegates lazily, so callers
    // force a layout first.
    QQuickItem *cellAt(int row, int column) const;
    // Clicks the middle of a row the way a mouse does: a real press and
    // release delivered to the window, so TableView's own pointer handling is
    // in the picture exactly as it is for a user.
    bool clickRow(int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    // The rows the browser considers selected, as plain ints.
    QList<int> selectedRows() const;
    // Shuts any Popup still on screen and reports whether the window is now
    // clear of them. Repeatable, so it can be waited on.
    bool closeLingeringPopups() const;

    QObject *root() const;
    QObject *findByName(const QString &name) const;
    // Items a Repeater created have a visual parent but no QObject parent, so
    // findChild() cannot see them. The rwx grid is exactly that, so these walk
    // the scene the way the compositor does.
    QQuickItem *findItem(const QString &name) const;
    QList<QQuickItem *> findItems(const QString &name) const;
    // Opens `directory`, points the Info drawer at `fileName`, and waits for
    // both the stat and the capability probe to land.
    bool openInfoFor(const QString &directory, const QString &fileName);
    bool waitForDaemon();
    // Saves a Local-disk bookmark for `directory` and connects to it through
    // the real Connector, so the whole chain — bookmark, connection string,
    // navigator, listing, table — is what the assertions run against.
    bool openLocal(const QString &directory);

    // Every Shortcut declared anywhere in the loaded tree, as portable key
    // sequence text. This is what the help sheet is checked against.
    QStringList declaredShortcuts() const;

    // Opens the local pane at `directory` and waits for its listing.
    bool openLocalPane(const QString &directory);

    QTemporaryDir m_config;
    QQmlApplicationEngine *m_engine = nullptr;
    Backend *m_backend = nullptr;
};

void UiTests::initTestCase() {
    QQuickStyle::setStyle(QStringLiteral("Material"));

    // Test mode moves AppConfigLocation into a test-only directory, so nothing
    // here can read or write the user's real bookmarks or rclone config.
    QVERIFY(m_config.isValid());
    qputenv("XDG_CONFIG_HOME", m_config.path().toUtf8());
    // The omarchy palette and text size are pinned to this run's empty temp
    // dir, so the suite measures omaport's own defaults rather than whatever
    // theme and `omarchy display text size` the machine happens to be set to.
    qputenv("OMAPORT_OMARCHY_STATE", m_config.filePath(QStringLiteral("omarchy-state")).toUtf8());
    qputenv("OMAPORT_OMARCHY_CONFIG", m_config.filePath(QStringLiteral("omarchy")).toUtf8());
    QStandardPaths::setTestModeEnabled(true);

    m_backend = new Backend(this);
    // Test mode's own config directory persists between runs, so the store is
    // pinned inside this run's temp dir: a bookmark saved by one test can
    // never be waiting for the next run.
    m_backend->bookmarks()->setStorePath(
        m_config.filePath(QStringLiteral("bookmarks.json")));
    m_backend->bookmarks()->load();
    QCOMPARE(m_backend->bookmarks()->count(), 0);

    m_engine = new QQmlApplicationEngine(this);
    m_engine->rootContext()->setContextProperty(QStringLiteral("backend"), m_backend);
    m_engine->load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!m_engine->rootObjects().isEmpty(), "Main.qml failed to load");
}

QObject *UiTests::root() const {
    return m_engine->rootObjects().isEmpty() ? nullptr : m_engine->rootObjects().constFirst();
}

QObject *UiTests::findByName(const QString &name) const {
    return root() ? root()->findChild<QObject *>(name) : nullptr;
}

namespace {

void collectItems(QQuickItem *item, const QString &name, QList<QQuickItem *> *found) {
    if (!item)
        return;
    if (item->objectName() == name)
        found->append(item);
    const QList<QQuickItem *> children = item->childItems();
    for (QQuickItem *child : children)
        collectItems(child, name, found);
}

} // namespace

QList<QQuickItem *> UiTests::findItems(const QString &name) const {
    QList<QQuickItem *> found;
    auto *window = qobject_cast<QQuickWindow *>(root());
    if (window)
        collectItems(window->contentItem(), name, &found);
    return found;
}

QQuickItem *UiTests::findItem(const QString &name) const {
    const QList<QQuickItem *> found = findItems(name);
    return found.isEmpty() ? nullptr : found.first();
}

bool UiTests::openInfoFor(const QString &directory, const QString &fileName) {
    if (!openLocal(directory))
        return false;

    const int row = m_backend->listing()->rowOfName(fileName);
    if (row < 0)
        return false;

    FileInfo *info = m_backend->fileInfo();
    QSignalSpy inspectedSpy(info, &FileInfo::inspected);
    m_backend->showInfo(row);
    if (!inspectedSpy.wait(20000))
        return false;

    // The capability probe is a second request, and the reason text waits on it.
    QElapsedTimer timer;
    timer.start();
    while (info->permissionsReason().isEmpty() && timer.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    QObject *drawer = findByName(QStringLiteral("infoPanel"));
    if (!drawer || !QMetaObject::invokeMethod(drawer, "open"))
        return false;

    // A drawer slides in, so it is not `opened` until its transition has run.
    timer.restart();
    while (!drawer->property("opened").toBool() && timer.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return drawer->property("opened").toBool();
}

bool UiTests::openLocalPane(const QString &directory) {
    ListingModel *listing = m_backend->localPane()->listing();
    QSignalSpy loadedSpy(listing, &ListingModel::loaded);
    m_backend->localPane()->setVisible(true);
    m_backend->localPane()->openFolder(directory);

    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return !loadedSpy.isEmpty();
}

bool UiTests::waitForDaemon() {
    if (m_backend->rcloneReady())
        return true;
    QSignalSpy readySpy(m_backend->rclone(), &RcDaemon::ready);
    return readySpy.wait(20000);
}

bool UiTests::openLocal(const QString &directory) {
    QVariantMap map;
    map.insert(QStringLiteral("nickname"), QStringLiteral("test tree"));
    map.insert(QStringLiteral("type"), QStringLiteral("local"));
    map.insert(QStringLiteral("path"), directory);
    const QString id = m_backend->bookmarks()->put(map);

    ListingModel *listing = m_backend->listing();
    QSignalSpy loadedSpy(listing, &ListingModel::loaded);
    QSignalSpy errorSpy(listing, &ListingModel::errorChanged);
    m_backend->connector()->resolve(id);

    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && errorSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    // One more turn so the bindings the listing feeds have run.
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return !loadedSpy.isEmpty();
}

void UiTests::mainQmlLoadsTheBookmarkList() {
    QVERIFY(root());
    // A fresh profile starts empty, and says so rather than showing nothing.
    QCOMPARE(m_backend->bookmarks()->count(), 0);
    QCOMPARE(m_backend->currentRemote(), QString());

    // The catalogue reaches QML intact, OAuth entries included.
    const QVariantList list = m_backend->protocolList();
    QVERIFY(list.size() >= 10);
    QCOMPARE(list.first().toMap().value(QStringLiteral("id")).toString(),
             QStringLiteral("local"));
}

void UiTests::theDialogShowsTheFieldsEachProtocolActuallyHas() {
    QQmlComponent component(m_engine, QUrl(QStringLiteral("qrc:/ConnectionDialog.qml")));
    QScopedPointer<QObject> dialog(component.create(m_engine->rootContext()));
    QVERIFY2(dialog, qPrintable(component.errorString()));

    const QVariantList list = dialog->property("protocolList").toList();
    QVERIFY(!list.isEmpty());

    const auto infoFor = [&list](const QString &id) {
        for (const QVariant &entry : list) {
            const QVariantMap map = entry.toMap();
            if (map.value(QStringLiteral("id")).toString() == id)
                return map;
        }
        return QVariantMap();
    };

    // SFTP: host, port, user, password.
    const QVariantMap sftp = infoFor(QStringLiteral("sftp"));
    QVERIFY(sftp.value(QStringLiteral("hasHost")).toBool());
    QVERIFY(sftp.value(QStringLiteral("hasPort")).toBool());
    QVERIFY(sftp.value(QStringLiteral("hasPassword")).toBool());
    QCOMPARE(sftp.value(QStringLiteral("defaultPort")).toInt(), 22);

    // WebDAV has no port of its own: it is part of the URL.
    const QVariantMap webdav = infoFor(QStringLiteral("webdav"));
    QVERIFY(webdav.value(QStringLiteral("hasHost")).toBool());
    QVERIFY(!webdav.value(QStringLiteral("hasPort")).toBool());
    QCOMPARE(webdav.value(QStringLiteral("hostLabel")).toString(), QStringLiteral("Server URL"));

    // S3 renames the credential fields rather than lying about them.
    const QVariantMap s3 = infoFor(QStringLiteral("s3"));
    QVERIFY(!s3.value(QStringLiteral("hasHost")).toBool());
    QVERIFY(s3.value(QStringLiteral("hasRegion")).toBool());
    QCOMPARE(s3.value(QStringLiteral("userLabel")).toString(), QStringLiteral("Access key ID"));

    // Drive is offered, marked unconnectable, and carries the note the dialog
    // shows instead of a set of fields it cannot honour.
    const QVariantMap drive = infoFor(QStringLiteral("drive"));
    QVERIFY(!drive.value(QStringLiteral("connectable")).toBool());
    QVERIFY(drive.value(QStringLiteral("note")).toString().contains(
        QStringLiteral("rclone config")));
}

// A new SFTP bookmark should propose the thing that will work: the agent when
// one was found, and a key file when there is no agent to ask.
void UiTests::theSftpAuthSelectorDefaultsToWhateverCanActuallyWork() {
    // The dialog the window actually owns, so its fields are on screen and
    // their visibility means what it says.
    QObject *dialog = findByName(QStringLiteral("connectionDialog"));
    QVERIFY2(dialog, "ConnectionDialog.qml is not in the window");

    // The catalogue is what tells the dialog SFTP has a key file at all — no
    // protocol id is spelled out in the QML.
    const QVariantList list = dialog->property("protocolList").toList();
    bool sftpHasKeyFile = false;
    for (const QVariant &entry : list) {
        const QVariantMap map = entry.toMap();
        if (map.value(QStringLiteral("id")).toString() == QStringLiteral("sftp"))
            sftpHasKeyFile = map.value(QStringLiteral("hasKeyFile")).toBool();
    }
    QVERIFY(sftpHasKeyFile);

    QMetaObject::invokeMethod(dialog, "edit", Q_ARG(QVariant, QString()));
    QVERIFY(QTest::qWaitFor([dialog] { return dialog->property("opened").toBool(); }, 2000));

    QObject *authBox = dialog->findChild<QObject *>(QStringLiteral("sftpAuthBox"));
    QVERIFY2(authBox, "the SFTP auth selector is not in the dialog");

    // Asserted against the backend's own answer, so this is deterministic on a
    // machine with an agent and on one without.
    const int expected = m_backend->sshAgentAvailable() ? 0 : 1;
    QCOMPARE(authBox->property("currentIndex").toInt(), expected);

    // The key-file field is shown exactly for the Key file choice.
    QObject *keyFile = dialog->findChild<QObject *>(QStringLiteral("keyFileField"));
    QVERIFY(keyFile);
    authBox->setProperty("currentIndex", 1);
    QVERIFY(keyFile->property("visible").toBool());
    QVERIFY(!dialog->property("passwordChosen").toBool());
    authBox->setProperty("currentIndex", 2);
    QVERIFY(!keyFile->property("visible").toBool());
    QVERIFY(dialog->property("passwordChosen").toBool());

    QMetaObject::invokeMethod(dialog, "close");
    QVERIFY(QTest::qWaitFor([this] { return closeLingeringPopups(); }, 2000));
}

void UiTests::theBrowserStartsInItsDisconnectedState() {
    QObject *browser = findByName(QStringLiteral("browser"));
    QVERIFY2(browser, "Browser.qml is not in the window");
    QVERIFY(!m_backend->navigator()->isConnected());
    QCOMPARE(m_backend->currentRemote(), QString());
    // No table until there is something to put in it.
    QCOMPARE(m_backend->listing()->count(), 0);
}

void UiTests::aListingReachesTheTable() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("photos"))));
    QFile file(dir.filePath(QStringLiteral("readme.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("hi");
    file.close();

    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));

    // The rows the model holds are the rows the TableView is showing.
    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY2(table, "the browser has no table");
    QCOMPARE(m_backend->listing()->count(), 2);
    // A TableView loads lazily and nothing paints in an offscreen window, so
    // the layout is asked for explicitly rather than waited on.
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(table->property("rows").toInt(), 2);
    QCOMPARE(table->property("columns").toInt(), int(ListingModel::ColumnCount));

    // Directories first, then files, and the delegate's icon comes from the
    // model rather than from an icon theme.
    const QVariantMap first = m_backend->listing()->get(0);
    QCOMPARE(first.value(QStringLiteral("name")).toString(), QStringLiteral("photos"));
    QVERIFY(first.value(QStringLiteral("isDir")).toBool());
    QCOMPARE(first.value(QStringLiteral("iconName")).toString(), QStringLiteral("folder"));
    QCOMPARE(m_backend->listing()->get(1).value(QStringLiteral("name")).toString(),
             QStringLiteral("readme.txt"));

    // The window titles itself after the connection, and the status line shows
    // the remote the browser is on.
    QCOMPARE(m_backend->currentTitle(), QStringLiteral("test tree"));
    QVERIFY2(root()->property("title").toString().contains(QStringLiteral("test tree")),
             qPrintable(root()->property("title").toString()));
    QVERIFY(m_backend->currentRemote().startsWith(QStringLiteral(":local:")));

    // Local disk reports file modes, so the per-protocol default turned the
    // Permissions column on without anyone touching the View menu.
    QVERIFY(m_backend->listing()->showPermissions());
    QVERIFY2(!first.value(QStringLiteral("permissions")).toString().isEmpty(),
             "the Permissions column is on but empty");

    QObject *errorBar = findByName(QStringLiteral("listingErrorBar"));
    QVERIFY(errorBar);
    QVERIFY(!errorBar->property("visible").toBool());
}

void UiTests::navigatingDescendsAndComesBack() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("inbox"))));
    QFile inner(dir.filePath(QStringLiteral("inbox/note.txt")));
    QVERIFY(inner.open(QIODevice::WriteOnly));
    inner.write("note");
    inner.close();

    QVERIFY(openLocal(dir.path()));
    QCOMPARE(m_backend->listing()->count(), 1);

    // Descend: the navigator moves, and the listing follows it without anyone
    // in QML having to ask for a fetch.
    ListingModel *listing = m_backend->listing();
    QSignalSpy loadedSpy(listing, &ListingModel::loaded);
    m_backend->navigator()->descend(QStringLiteral("inbox"));
    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(!loadedSpy.isEmpty());

    QCOMPARE(m_backend->navigator()->path(), QStringLiteral("inbox"));
    QCOMPARE(listing->count(), 1);
    QCOMPARE(listing->get(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("note.txt"));

    // The breadcrumbs the path bar renders decompose the same path.
    const QVariantList crumbs = m_backend->navigator()->breadcrumbs();
    QCOMPARE(crumbs.size(), 2);
    QCOMPARE(crumbs.last().toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("inbox"));

    // Back is served from the cache, so it is on screen immediately.
    m_backend->navigator()->back();
    QCOMPARE(m_backend->navigator()->path(), QString());
    QCOMPARE(listing->count(), 1);
    QCOMPARE(listing->get(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("inbox"));

    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(table->property("rows").toInt(), 1);
}

void UiTests::aFailedListingReachesTheErrorBar() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    if (!m_backend->rcloneReady())
        QSKIP("the rclone daemon is not running");

    ListingModel *listing = m_backend->listing();
    QSignalSpy errorSpy(listing, &ListingModel::errorChanged);
    m_backend->navigator()->open(QStringLiteral(":nosuchbackend:"), QString(),
                                 QStringLiteral("broken"));

    QElapsedTimer timer;
    timer.start();
    while (errorSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    // rclone's own words, inline, above the table — and never a modal.
    QObject *errorBar = findByName(QStringLiteral("listingErrorBar"));
    QVERIFY2(errorBar, "the browser has no error bar");
    QVERIFY(!listing->error().isEmpty());
    QCOMPARE(errorBar->property("message").toString(), listing->error());
    QVERIFY(errorBar->property("visible").toBool());

    // Disconnecting puts the window back in its designed empty state rather
    // than leaving a stale table behind.
    m_backend->disconnectRemote();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(!m_backend->navigator()->isConnected());
    QCOMPARE(listing->count(), 0);
    QCOMPARE(m_backend->currentRemote(), QString());
}

void UiTests::theTransferPanelStaysOutOfTheWayUntilThereIsAQueue() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    if (!m_backend->rcloneReady())
        QSKIP("the rclone daemon is not running");

    QObject *panel = findByName(QStringLiteral("transferPanel"));
    QVERIFY2(panel, "the browser has no transfer panel");

    // An empty queue takes no room at all: a session that never transfers
    // anything looks exactly as it did before the panel existed.
    QCOMPARE(m_backend->transfers()->count(), 0);
    QVERIFY(!panel->property("visible").toBool());
    QCOMPARE(panel->property("implicitHeight").toDouble(), 0.0);

    QTemporaryDir tree;
    QVERIFY(tree.isValid());
    QFile note(tree.filePath(QStringLiteral("note.txt")));
    QVERIFY(note.open(QIODevice::WriteOnly));
    note.write("a file worth downloading\n");
    note.close();

    QVERIFY(openLocal(tree.path()));
    QCOMPARE(m_backend->listing()->count(), 1);

    // Through the same invokable the toolbar button calls, not through the
    // model directly: the wiring is the thing under test.
    const QString destination = tree.filePath(QStringLiteral("downloads"));
    m_backend->transfers()->setDownloadFolder(destination);
    m_backend->transfers()->setDefaultPolicy(QStringLiteral("overwrite"));
    m_backend->download(0);

    QCOMPARE(m_backend->transfers()->count(), 1);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY(panel->property("visible").toBool());

    // The panel grows into place rather than snapping, so this waits out the
    // Behavior instead of sampling in the middle of it.
    QElapsedTimer opening;
    opening.start();
    while (panel->property("implicitHeight").toDouble() <= 0 && opening.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(panel->property("implicitHeight").toDouble() > 0);

    QObject *rows = panel->findChild<QObject *>(QStringLiteral("transferRows"));
    QVERIFY2(rows, "the panel has no row list");
    QCOMPARE(rows->property("count").toInt(), 1);

    QElapsedTimer timer;
    timer.start();
    while (m_backend->transfers()->isBusy() && timer.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    QCOMPARE(m_backend->transfers()->at(0).state, transfers::Complete);
    QVERIFY(QFileInfo::exists(destination + QStringLiteral("/note.txt")));

    // A finished row stays until it is cleared, and clearing empties the panel
    // back out of the window.
    QCOMPARE(m_backend->transfers()->count(), 1);
    m_backend->transfers()->clearFinished();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY(!panel->property("visible").toBool());
}

// ── The Info drawer ─────────────────────────────────────────────────────────

void UiTests::theInfoDrawerShowsTheSelectedFile() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.filePath(QStringLiteral("subject.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(1234, 'x'));
    file.close();

    QObject *drawer = findByName(QStringLiteral("infoPanel"));
    QVERIFY2(drawer, "Browser.qml has no Info drawer");
    // Closed to begin with, and therefore holding nothing: nothing is fetched
    // per selection until somebody opens it.
    QVERIFY(!drawer->property("opened").toBool());

    QVERIFY2(openInfoFor(dir.path(), QStringLiteral("subject.txt")),
             qPrintable(m_backend->listing()->error()));
    QVERIFY(drawer->property("opened").toBool());

    // The name and the size on screen are the file's own.
    QObject *name = findByName(QStringLiteral("infoName"));
    QVERIFY2(name, "the drawer has no name label");
    QCOMPARE(name->property("text").toString(), QStringLiteral("subject.txt"));

    FileInfo *info = m_backend->fileInfo();
    QCOMPARE(info->size(), static_cast<qint64>(1234));

    QObject *size = findByName(QStringLiteral("infoSize"));
    QVERIFY2(size, "the drawer has no size field");
    const QString shown = size->property("value").toString();
    // Both renderings: the one you read and the one you check against.
    QVERIFY2(shown.contains(info->humanSize()), qPrintable(shown));
    QVERIFY2(shown.contains(QLocale().toString(static_cast<qint64>(1234))),
             qPrintable(shown));
}

void UiTests::thePermissionControlsRenderDeadWithTheirReasonShowing() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("modes.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("mode is visible\n");
    file.close();
    QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner |
                                            QFile::ReadGroup | QFile::ReadOther));

    QVERIFY2(openInfoFor(dir.path(), QStringLiteral("modes.txt")),
             qPrintable(m_backend->listing()->error()));

    // The mode is read, and shown.
    QCOMPARE(m_backend->fileInfo()->mode(), QStringLiteral("0644"));

    // rclone v1.75 has no chmod endpoint, so every control in the grid is
    // dead — asserted through the rendered objects, not merely through the
    // property they bind to.
    const QList<QQuickItem *> boxes = findItems(QStringLiteral("permissionBox"));
    QCOMPARE(boxes.size(), 9);
    for (QQuickItem *box : boxes)
        QVERIFY2(!box->isEnabled(), "a permission box is editable");

    // The grid still says what the mode *is*: owner may read and write, and
    // nobody may execute.
    QVERIFY(boxes.at(0)->property("checked").toBool());
    QVERIFY(boxes.at(1)->property("checked").toBool());
    QVERIFY(!boxes.at(2)->property("checked").toBool());
    QVERIFY(boxes.at(3)->property("checked").toBool());
    QVERIFY(!boxes.at(4)->property("checked").toBool());

    QQuickItem *modeField = findItem(QStringLiteral("modeField"));
    QVERIFY2(modeField, "the octal field is missing");
    QVERIFY(modeField->property("readOnly").toBool());
    QVERIFY(!modeField->isEnabled());
    QCOMPARE(modeField->property("text").toString(), QStringLiteral("0644"));

    // And the reason is on screen, not merely available to be asked for.
    QQuickItem *reason = findItem(QStringLiteral("permissionsReason"));
    QVERIFY2(reason, "nothing explains why the controls are dead");
    QVERIFY(reason->isVisible());
    QVERIFY2(reason->property("text").toString().contains(QStringLiteral("chmod")),
             qPrintable(reason->property("text").toString()));
}

void UiTests::editingAFolderIsRefusedRatherThanHalfDone() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("a folder"))));
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));

    const int row = m_backend->listing()->rowOfName(QStringLiteral("a folder"));
    QVERIFY(row >= 0);

    QSignalSpy messageSpy(m_backend, &Backend::transferMessage);
    m_backend->editFile(row);

    // Said plainly, and nothing staged for an edit that cannot happen.
    QCOMPARE(messageSpy.count(), 1);
    QVERIFY(messageSpy.first().first().toString().contains(QStringLiteral("Folders")));
    QVERIFY(!m_backend->fileEditor()->isActive());
}

QStringList UiTests::declaredShortcuts() const {
    QStringList sequences;
    if (!root())
        return sequences;

    // Shortcut is not a public C++ type, so it is found by class name — the
    // same way the scene graph itself sees it.
    const QList<QObject *> objects = root()->findChildren<QObject *>();
    for (QObject *object : objects) {
        if (qstrcmp(object->metaObject()->className(), "QQuickShortcut") != 0)
            continue;
        const QVariantList declared = object->property("sequences").toList();
        for (const QVariant &value : declared) {
            const QKeySequence sequence(value.toString());
            if (!sequence.isEmpty())
                sequences.append(sequence.toString(QKeySequence::PortableText));
        }
    }
    sequences.sort();
    sequences.removeDuplicates();
    return sequences;
}

void UiTests::theHelpSheetOpensAndCloses() {
    QObject *sheet = findByName(QStringLiteral("helpSheet"));
    QVERIFY(sheet);
    QVERIFY(!sheet->property("opened").toBool());

    QVERIFY(QMetaObject::invokeMethod(sheet, "open"));
    QElapsedTimer timer;
    timer.start();
    while (!sheet->property("opened").toBool() && timer.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(sheet->property("opened").toBool());

    // Escape is the only way out that matters on a desktop, and Popup's
    // closePolicy is what provides it.
    const int policy = sheet->property("closePolicy").toInt();
    QVERIFY(policy & 0x10); // Popup.CloseOnEscape

    QVERIFY(QMetaObject::invokeMethod(sheet, "close"));
    timer.restart();
    while (sheet->property("opened").toBool() && timer.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(!sheet->property("opened").toBool());
}

void UiTests::theHelpSheetDocumentsEveryShortcutThatExists() {
    QObject *sheet = findByName(QStringLiteral("helpSheet"));
    QVERIFY(sheet);

    QStringList documented;
    const QVariantList claimed = sheet->property("sequences").toList();
    for (const QVariant &value : claimed) {
        const QKeySequence sequence(value.toString());
        QVERIFY2(!sequence.isEmpty(), qPrintable(value.toString()));
        documented.append(sequence.toString(QKeySequence::PortableText));
    }

    const QStringList declared = declaredShortcuts();
    // A test that found nothing would pass silently, which is exactly the
    // failure mode this test exists to prevent.
    QVERIFY2(declared.size() >= 10,
             qPrintable(QStringLiteral("only %1 shortcuts found in the tree")
                            .arg(declared.size())));

    QStringList missing;
    for (const QString &sequence : declared) {
        if (!documented.contains(sequence))
            missing.append(sequence);
    }
    QVERIFY2(missing.isEmpty(),
             qPrintable(QStringLiteral("shortcuts with no help entry: %1")
                            .arg(missing.join(QStringLiteral(", ")))));

    // And the other way round: the sheet must not promise keys that do
    // nothing. Rows for things that are not Shortcuts carry no sequence at
    // all, so they never reach this list.
    QStringList invented;
    for (const QString &sequence : documented) {
        if (!declared.contains(sequence))
            invented.append(sequence);
    }
    QVERIFY2(invented.isEmpty(),
             qPrintable(QStringLiteral("help entries with no shortcut: %1")
                            .arg(invented.join(QStringLiteral(", ")))));
}

void UiTests::thePreferencesDialogWritesThroughToTheStore() {
    QObject *dialog = findByName(QStringLiteral("preferencesDialog"));
    QVERIFY(dialog);

    Settings *settings = m_backend->settings();
    const bool wasHidden = settings->showHidden();

    QObject *check = findByName(QStringLiteral("showHiddenCheck"));
    QVERIFY(check);
    QCOMPARE(check->property("checked").toBool(), wasHidden);

    // Clicking it is the whole path: control → Settings → settings.json →
    // ListingModel. No Apply button anywhere in it.
    QVERIFY(QMetaObject::invokeMethod(check, "click"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCOMPARE(check->property("checked").toBool(), !wasHidden);
    QCOMPARE(settings->showHidden(), !wasHidden);
    QCOMPARE(m_backend->listing()->showHidden(), !wasHidden);

    QFile file(settings->storePath());
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(settings->storePath()));
    const QJsonObject stored = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(stored.value(QStringLiteral("showHidden")).toBool(), !wasHidden);

    // Put it back, so the tests that follow see the shipped default.
    QVERIFY(QMetaObject::invokeMethod(check, "click"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCOMPARE(settings->showHidden(), wasHidden);
}

void UiTests::theAccentButtonWritesItsLabelInAColourThatCanBeRead() {
    // The bug this exists to stop: an accent-filled button whose label the
    // Material style paints white regardless of how pale the accent is. The
    // theme here is whatever the machine is running, so this holds for every
    // Omarchy theme rather than for one fixture.
    QQuickItem *button = findItem(QStringLiteral("newBookmarkButton"));
    QVERIFY2(button, "the New button is not in the tree");

    const QString accent = m_backend->theme()->accent();
    const QColor label = button->property("textColor").value<QColor>();
    QVERIFY(label.isValid());

    const double ratio = Theme::contrastRatio(label.name(), accent);
    QVERIFY2(ratio >= Theme::MinimumContrast,
             qPrintable(QStringLiteral("the New button's label is %1 on %2 — only %3:1")
                            .arg(label.name(), accent)
                            .arg(ratio)));

    // And the fill really is the accent, so the ratio above is the one the eye
    // sees rather than one measured against a colour nothing is painted in.
    QCOMPARE(QColor::fromString(m_backend->theme()->accentForeground()).name(), label.name());
}

void UiTests::anUploadIntoTheOpenFolderShowsUpWithoutAManualRefresh() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    // The remote the browser is looking at, and a separate local file to push
    // into it.
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid());
    QVERIFY(local.isValid());

    QFile source(local.filePath(QStringLiteral("uploaded.txt")));
    QVERIFY(source.open(QIODevice::WriteOnly));
    source.write("just uploaded");
    source.close();

    QVERIFY2(openLocal(remote.path()), "the local remote never listed");
    ListingModel *listing = m_backend->listing();
    QCOMPARE(listing->rowCount(), 0);

    // Overwrite rather than Ask: the conflict prompt is a dialog, and this test
    // is about what happens *after* a transfer, not about the prompt.
    m_backend->transfers()->setDefaultPolicy(QStringLiteral("overwrite"));
    m_backend->upload({source.fileName()});

    // No refresh() call anywhere in this test: the row has to arrive on its
    // own, which is the whole point.
    QTRY_VERIFY_WITH_TIMEOUT(listing->rowCount() == 1, 20000);
    QCOMPARE(listing->rowOfName(QStringLiteral("uploaded.txt")), 0);
    QVERIFY(QFileInfo::exists(remote.filePath(QStringLiteral("uploaded.txt"))));

    // An upload that lands somewhere else must not pull the listing about. The
    // browser moves into a subdirectory, and a file dropped into the parent it
    // has left stays out of view.
    QVERIFY(QDir().mkpath(remote.filePath(QStringLiteral("elsewhere"))));
    m_backend->listing()->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(listing->rowCount() == 2, 20000);
    m_backend->navigator()->descend(QStringLiteral("elsewhere"));
    QTRY_VERIFY_WITH_TIMEOUT(m_backend->navigator()->path() == QStringLiteral("elsewhere"),
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(listing->rowCount() == 0, 20000);

    QFile second(local.filePath(QStringLiteral("second.txt")));
    QVERIFY(second.open(QIODevice::WriteOnly));
    second.write("for the parent");
    second.close();

    // Queued against the parent explicitly, the way a transfer still in flight
    // when the user navigates away would be.
    QSignalSpy finished(m_backend->transfers(), &TransferModel::transferFinished);
    m_backend->transfers()->enqueueUpload(second.fileName(), m_backend->navigator()->fs(),
                                          QString());
    QVERIFY(finished.wait(20000));
    QVERIFY(QFileInfo::exists(remote.filePath(QStringLiteral("second.txt"))));

    // Long enough for the debounce to have fired had it been armed.
    QTest::qWait(600);
    QCOMPARE(listing->rowCount(), 0);

    m_backend->disconnectRemote();
}

void UiTests::theExportDialogOffersOneTwoOrAllOfTheBookmarks() {
    QObject *dialog = findByName(QStringLiteral("exportDialog"));
    QVERIFY2(dialog, "the export dialog is not in the tree");

    QStringList ids;
    for (const QString &name : {QStringLiteral("One"), QStringLiteral("Two"),
                                QStringLiteral("Three")}) {
        QVariantMap map;
        map.insert(QStringLiteral("nickname"), name);
        map.insert(QStringLiteral("type"), QStringLiteral("sftp"));
        map.insert(QStringLiteral("host"), name.toLower() + QStringLiteral(".example.com"));
        ids.append(m_backend->bookmarks()->put(map));
    }

    // Opened from the list menu: everything is offered, and everything starts
    // ticked, because exporting the lot is the common case.
    QMetaObject::invokeMethod(dialog, "openExport", Q_ARG(QVariant, QVariant(QString())));
    QCOMPARE(dialog->property("mode").toString(), QStringLiteral("export"));
    // Every bookmark in the store, not only the three this test added: earlier
    // tests leave their own behind, and the picker offers the whole list.
    const int all = m_backend->bookmarks()->count();
    QVERIFY(all >= 3);
    QCOMPARE(dialog->property("entries").toList().size(), all);
    QCOMPARE(dialog->property("checkedIds").toStringList().size(), all);

    // Untick one: the "two" of "one or two or all".
    QMetaObject::invokeMethod(dialog, "setChecked", Q_ARG(QVariant, QVariant(0)),
                              Q_ARG(QVariant, QVariant(false)));
    QCOMPARE(dialog->property("checkedIds").toStringList().size(), all - 1);

    // Opened from a row's own Export…: that bookmark alone is ticked.
    QMetaObject::invokeMethod(dialog, "openExport", Q_ARG(QVariant, QVariant(ids.at(1))));
    const QStringList checked = dialog->property("checkedIds").toStringList();
    QCOMPARE(checked, QStringList{ids.at(1)});

    // Nothing can be written until there is a password, and until it has been
    // typed the same way twice.
    QVERIFY(!dialog->property("ready").toBool());

    QObject *password = findByName(QStringLiteral("exportPasswordField"));
    QObject *confirm = findByName(QStringLiteral("exportConfirmField"));
    QVERIFY(password && confirm);
    password->setProperty("text", QStringLiteral("a passphrase"));
    QVERIFY2(!dialog->property("ready").toBool(),
             "a mistyped confirmation must not be exportable");
    confirm->setProperty("text", QStringLiteral("a passphrase"));
    QVERIFY(dialog->property("ready").toBool());

    // Import needs a password too, but no selection.
    QMetaObject::invokeMethod(dialog, "openImport");
    QCOMPARE(dialog->property("mode").toString(), QStringLiteral("import"));
    QVERIFY(!dialog->property("ready").toBool());
    password->setProperty("text", QStringLiteral("a passphrase"));
    QVERIFY(dialog->property("ready").toBool());

    QMetaObject::invokeMethod(dialog, "close");
    for (const QString &id : ids)
        m_backend->bookmarks()->remove(id);
}

namespace {
// What a possibly-translucent row fill actually looks like once it is painted
// over the pane behind it. QColor::name() drops the alpha channel, so a
// contrast ratio measured on the raw colour would score a 20% wash exactly as
// it scores a solid fill — which is the very mistake that let an invisible
// selection ship.
QColor composited(const QColor &fill, const QColor &under) {
    const float a = fill.alphaF();
    return QColor::fromRgbF(fill.redF() * a + under.redF() * (1.0F - a),
                            fill.greenF() * a + under.greenF() * (1.0F - a),
                            fill.blueF() * a + under.blueF() * (1.0F - a));
}
} // namespace

bool UiTests::clickRow(int row, Qt::KeyboardModifiers modifiers) {
    auto *window = qobject_cast<QQuickWindow *>(root());
    if (!window)
        return false;
    QQuickItem *cell = cellAt(row, 0);
    if (!cell)
        return false;
    const QPointF centre =
        cell->mapToScene(QPointF(cell->width() / 2.0, cell->height() / 2.0));
    QTest::mouseClick(window, Qt::LeftButton, modifiers, centre.toPoint());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return true;
}

QList<int> UiTests::selectedRows() const {
    QList<int> rows;
    QQuickItem *pane = findItem(QStringLiteral("remoteFilePane"));
    if (!pane)
        return rows;
    const QVariantList reported = pane->property("selectedRows").toList();
    for (const QVariant &value : reported)
        rows.append(value.toInt());
    return rows;
}

bool UiTests::closeLingeringPopups() const {
    bool clear = true;
    const QList<QObject *> everything = root()->findChildren<QObject *>();
    for (QObject *object : everything) {
        // Popups are the objects with an `opened` property; a Popup that is
        // still `visible` after being closed is mid-exit-transition and still
        // grabbing the pointer.
        if (!object->property("opened").isValid())
            continue;
        if (!object->property("visible").toBool())
            continue;
        clear = false;
        QMetaObject::invokeMethod(object, "close");
    }
    return clear;
}

QQuickItem *UiTests::cellAt(int row, int column) const {
    QObject *table = findByName(QStringLiteral("listingTable"));
    if (!table)
        return nullptr;
    QQuickItem *cell = nullptr;
    QMetaObject::invokeMethod(table, "itemAtCell", Q_RETURN_ARG(QQuickItem *, cell),
                              Q_ARG(int, column), Q_ARG(int, row));
    return cell;
}

void UiTests::theSelectedRowStandsOutFromTheRowsAroundIt() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    // The bug this exists to stop: a selection painted as a 20%-alpha wash of
    // the accent, which on a zebra-striped table is indistinguishable from
    // being one of the stripes. Clicking a file then looked like nothing
    // happened at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char *name : {"alpha.txt", "beta.txt", "gamma.txt", "delta.txt"}) {
        QFile file(dir.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));
    QCOMPARE(m_backend->listing()->count(), 4);

    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(table);
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *browser = findItem(QStringLiteral("remoteFilePane"));
    QVERIFY2(browser, "the browser is not in the tree");
    // Focus has to be on the table for the focused-selection colour to be the
    // one under test; the previous cases may have left it elsewhere.
    QVERIFY(QMetaObject::invokeMethod(table, "forceActiveFocus"));
    QVERIFY(QMetaObject::invokeMethod(browser, "selectRow", Q_ARG(QVariant, 1)));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *chosen = cellAt(1, 0);
    QVERIFY2(chosen, "the selected row has no delegate");
    QVERIFY2(chosen->property("selected").toBool(), "row 1 did not become selected");

    // Everything below is measured on the colour the eye lands on: the fill
    // composited over the pane it is painted on, so a translucent wash cannot
    // score as though it were solid.
    const QColor pane = QColor::fromString(m_backend->theme()->background());
    const QString accent = m_backend->theme()->accent();
    const QColor fill = composited(chosen->property("fillColor").value<QColor>(), pane);
    QVERIFY(fill.isValid());

    // 1. What the row is painted in really is the accent.
    QCOMPARE(fill.name(), QColor::fromString(accent).name());

    // 2. Its label is legible on that fill, under whatever theme is loaded —
    //    the same rule the accent-filled buttons are held to.
    const QColor label = chosen->property("labelColor").value<QColor>();
    QVERIFY(label.isValid());
    const double labelRatio = Theme::contrastRatio(label.name(), fill.name());
    QVERIFY2(labelRatio >= Theme::MinimumContrast,
             qPrintable(QStringLiteral("the selected row's label is %1 on %2 — only %3:1")
                            .arg(label.name(), fill.name())
                            .arg(labelRatio)));
    QCOMPARE(label.name(), QColor::fromString(m_backend->theme()->accentForeground()).name());

    // 3. The regression guard, and the whole point of this case. The old 20%
    //    wash composited to about 1.5:1 against the zebra stripe beside it,
    //    which is why nobody could tell a row had been clicked.
    QQuickItem *striped = cellAt(2, 0);
    QVERIFY(striped);
    QVERIFY(!striped->property("selected").toBool());
    const QColor stripe = composited(striped->property("fillColor").value<QColor>(), pane);
    const double apart = Theme::contrastRatio(fill.name(), stripe.name());
    QVERIFY2(apart >= 3.0,
             qPrintable(QStringLiteral("the selected row (%1) is only %2:1 apart from the "
                                       "stripe beside it (%3)")
                            .arg(fill.name())
                            .arg(apart)
                            .arg(stripe.name())));

    // 4. And the type icon is no longer painted in the colour it now sits on,
    //    which would have made it vanish.
    const QColor icon = chosen->property("iconColor").value<QColor>();
    QVERIFY(icon.isValid());
    QVERIFY2(icon.name() != fill.name(), "the icon is the same colour as its own row");
    QVERIFY(Theme::contrastRatio(icon.name(), fill.name()) >= Theme::MinimumContrast);

    // 5. Losing focus dims the selection rather than dropping it: quieter than
    //    the focused fill, still plainly not one of the stripes.
    QQuickItem *filter = findItem(QStringLiteral("listingFilterField"));
    QVERIFY2(filter, "the browser has no filter field");
    QVERIFY(QMetaObject::invokeMethod(filter, "forceActiveFocus"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const QColor dimmed = composited(chosen->property("fillColor").value<QColor>(), pane);
    QVERIFY2(dimmed != fill, "an unfocused selection is as loud as a focused one");
    QVERIFY2(Theme::contrastRatio(dimmed.name(), stripe.name()) >= 1.8,
             qPrintable(QStringLiteral("an unfocused selection (%1) is only %2:1 apart "
                                       "from the stripe beside it (%3)")
                            .arg(dimmed.name())
                            .arg(Theme::contrastRatio(dimmed.name(), stripe.name()))
                            .arg(stripe.name())));

    // 6. And the row under the pointer lights up, so a click is aimed rather
    //    than guessed. The offscreen platform has no cursor to move, so this
    //    drives the property the HoverHandler sets.
    QVERIFY(QMetaObject::invokeMethod(table, "forceActiveFocus"));
    const QColor restingRow3 = cellAt(3, 0)->property("fillColor").value<QColor>();
    browser->setProperty("hoveredRow", 3);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const QColor hovered = cellAt(3, 0)->property("fillColor").value<QColor>();
    QVERIFY2(hovered != restingRow3, "hovering a row changes nothing");
    browser->setProperty("hoveredRow", -1);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(cellAt(3, 0)->property("fillColor").value<QColor>(), restingRow3);
}

// The bug this file exists for: a click used to leave the table with a current
// index and nothing lit. TableView's own tap handling clears the selection on
// its way to moving the current index, and so does its key navigation, so the
// row the delegate painted went dark the instant it was picked. Both are off
// now and the browser drives selection itself — this drives it the way a mouse
// and a keyboard do, not through selectRow().
void UiTests::aClickedRowStaysSelectedAfterTheClick() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char *name : {"alpha.txt", "bravo.txt", "charlie.txt", "delta.txt"}) {
        QFile file(dir.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));
    QCOMPARE(m_backend->listing()->count(), 4);

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY2(QTest::qWaitForWindowExposed(window), "the window never came up");
    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(table);
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *browser = findItem(QStringLiteral("remoteFilePane"));
    QVERIFY(browser);

    // 1. A click, and the row it landed on is still lit afterwards. Before the
    //    fix this left selectedRows empty.
    QVERIFY2(clickRow(2), "row 2 has no delegate to click");
    QCOMPARE(selectedRows(), QList<int>{2});
    QCOMPARE(browser->property("currentRow").toInt(), 2);
    QQuickItem *clicked = cellAt(2, 0);
    QVERIFY(clicked);
    QVERIFY2(clicked->property("selected").toBool(),
             "the row that was clicked does not consider itself selected");

    // 2. And it is lit in the accent, not merely flagged: what the eye sees is
    //    the point of the whole exercise.
    const QColor pane = QColor::fromString(m_backend->theme()->background());
    const QColor fill = composited(clicked->property("fillColor").value<QColor>(), pane);
    QCOMPARE(fill.name(), QColor::fromString(m_backend->theme()->accent()).name());

    // 3. An arrow key moves the highlight rather than extinguishing it — the
    //    other half of the bug, and the reason keyNavigationEnabled is off.
    QTest::keyClick(window, Qt::Key_Down);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(selectedRows(), QList<int>{3});
    QVERIFY2(cellAt(3, 0)->property("selected").toBool(),
             "the arrow key moved the cursor but left nothing selected");
    QVERIFY(!cellAt(2, 0)->property("selected").toBool());

    // 4. Home and End are ours now too, since TableView is no longer steering.
    QTest::keyClick(window, Qt::Key_Home);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(selectedRows(), QList<int>{0});
    QTest::keyClick(window, Qt::Key_End);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(selectedRows(), QList<int>{3});
}

void UiTests::ctrlAndShiftClickBuildASelectionOfMoreThanOneRow() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char *name : {"one.txt", "two.txt", "three.txt", "four.txt", "five.txt"}) {
        QFile file(dir.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));
    QCOMPARE(m_backend->listing()->count(), 5);

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *browser = findItem(QStringLiteral("remoteFilePane"));
    QVERIFY(browser);

    // Ctrl adds a row without disturbing the one already picked.
    QVERIFY(clickRow(0));
    QVERIFY(clickRow(2, Qt::ControlModifier));
    QCOMPARE(selectedRows(), (QList<int>{0, 2}));
    QVERIFY(cellAt(0, 0)->property("selected").toBool());
    QVERIFY(cellAt(2, 0)->property("selected").toBool());
    QVERIFY(!cellAt(1, 0)->property("selected").toBool());

    // Ctrl on a row already in the selection takes it back out.
    QVERIFY(clickRow(0, Qt::ControlModifier));
    QCOMPARE(selectedRows(), QList<int>{2});

    // Shift runs from the anchor, which is the last row a click touched at all
    // — row 0, where the Ctrl-click that emptied it landed. So this is 0 to 4,
    // and row 0 comes back: the same thing a file manager does.
    QVERIFY(clickRow(4, Qt::ShiftModifier));
    QCOMPARE(selectedRows(), (QList<int>{0, 1, 2, 3, 4}));

    // Shift+arrow works the same range from the same anchor, so shrinking it
    // back is the same gesture as growing it rather than a different one.
    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(selectedRows(), (QList<int>{0, 1, 2, 3}));

    // A plain click collapses it all back to one row.
    QVERIFY(clickRow(1));
    QCOMPARE(selectedRows(), QList<int>{1});

    // Ctrl+A takes the lot, and the status line says so rather than leaving it
    // to be counted by eye.
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(selectedRows(), (QList<int>{0, 1, 2, 3, 4}));
    QCOMPARE(browser->property("actionRows").toList().size(), 5);

    // And the cursor stays findable inside the block: one row, and only one,
    // carries the mark that says the arrow keys will move from there.
    int marked = 0;
    for (int row = 0; row < 5; ++row) {
        if (cellAt(row, 0)->property("showsCursor").toBool())
            ++marked;
    }
    QCOMPARE(marked, 1);

    // Nothing selected at all falls back to the row under the cursor, so a
    // menu item is never dead just because the selection was emptied.
    QVERIFY(clickRow(3));
    QCOMPARE(browser->property("actionRows").toList().size(), 1);
}

void UiTests::deletingASelectionSaysHowManyRatherThanNamingOne() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("archive"))));
    for (const char *name : {"note.txt", "memo.txt"}) {
        QFile file(dir.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));
    QCOMPARE(m_backend->listing()->count(), 3);
    m_backend->settings()->setConfirmOnDelete(true);

    QObject *dialog = findByName(QStringLiteral("listingDeleteDialog"));
    QVERIFY2(dialog, "the delete confirmation is not in the tree");

    // One file: named, exactly as it always was. The labels are only in the
    // scene once the dialog has been opened, so they are looked up after.
    const int memo = m_backend->listing()->rowOfName(QStringLiteral("memo.txt"));
    QVERIFY(memo >= 0);
    const QVariantList justMemo = {memo};
    QVERIFY(QMetaObject::invokeMethod(dialog, "begin", Q_ARG(QVariant, justMemo)));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QQuickItem *prompt = findItem(QStringLiteral("listingDeletePrompt"));
    QQuickItem *warning = findItem(QStringLiteral("listingDeleteWarning"));
    QVERIFY2(prompt && warning, "the confirmation has no text on it");
    QCOMPARE(prompt->property("text").toString(), QStringLiteral("Delete \"memo.txt\"?"));
    // QVERIFY2 above returns from the test when a pointer is null; the analyser
    // cannot see through the macro, so it reads this use of `warning` as a deref
    // of the null it just ruled out.
    // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
    QVERIFY2(!warning->property("visible").toBool(),
             "a plain file was threatened with a recursive delete");
    QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
    QTRY_VERIFY(closeLingeringPopups());

    // Three at once cannot all be named, so it counts them — and because one
    // of them is a folder, it still says what that costs.
    const int archive = m_backend->listing()->rowOfName(QStringLiteral("archive"));
    const int note = m_backend->listing()->rowOfName(QStringLiteral("note.txt"));
    QVERIFY(archive >= 0 && note >= 0);
    const QVariantList allThree = {archive, note, memo};
    QVERIFY(QMetaObject::invokeMethod(dialog, "begin", Q_ARG(QVariant, allThree)));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(prompt->property("text").toString(), QStringLiteral("Delete these 3 items?"));
    QVERIFY2(warning->property("visible").toBool(),
             "a folder in the selection went unmentioned");
    QVERIFY(warning->property("text").toString().contains(QStringLiteral("One of them")));
    QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
    QTRY_VERIFY(closeLingeringPopups());
}

// The whole chain the toolbar button walks: three rows picked with the mouse,
// `actionRows` read straight off the browser, and Backend turning that into
// three queued transfers. Nothing here reaches past the API the QML uses.
void UiTests::downloadingASelectionQueuesEveryRowInIt() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir dir;
    QTemporaryDir destination;
    QVERIFY(dir.isValid() && destination.isValid());
    for (const char *name : {"first.txt", "second.txt", "third.txt", "fourth.txt"}) {
        QFile file(dir.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(name);
        file.close();
    }
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));
    QCOMPARE(m_backend->listing()->count(), 4);
    m_backend->transfers()->setDownloadFolder(destination.path());

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *browser = findItem(QStringLiteral("remoteFilePane"));
    QVERIFY(browser);

    // Three of the four, picked the way a person picks them.
    QVERIFY(clickRow(0));
    QVERIFY(clickRow(1, Qt::ControlModifier));
    QVERIFY(clickRow(3, Qt::ControlModifier));
    QCOMPARE(selectedRows(), (QList<int>{0, 1, 3}));

    const QVariantList queued = browser->property("actionRows").toList();
    QCOMPARE(queued.size(), 3);
    QStringList wanted;
    for (const QVariant &row : queued)
        wanted.append(m_backend->listing()->get(row.toInt()).value(QStringLiteral("name")).toString());

    const int before = m_backend->transfers()->count();
    m_backend->downloadRows(queued);
    QCOMPARE(m_backend->transfers()->count(), before + 3);

    // And they are the three that were lit, not the current row three times.
    QStringList named;
    for (int row = before; row < m_backend->transfers()->count(); ++row)
        named.append(m_backend->transfers()->get(row).value(QStringLiteral("name")).toString());
    named.sort();
    wanted.sort();
    QCOMPARE(named, wanted);

    // The one that was never selected stays where it is. Named off the model
    // rather than guessed: the table is sorted, so row 2 is not "the third
    // file I wrote".
    const QString skipped =
        m_backend->listing()->get(2).value(QStringLiteral("name")).toString();
    QVERIFY(!skipped.isEmpty());
    QVERIFY2(!wanted.contains(skipped),
             qPrintable(skipped + QStringLiteral(" was queued but never selected")));
    m_backend->transfers()->cancelAll();
    m_backend->transfers()->clearFinished();
}

void UiTests::theMouseSideButtonsWalkTheHistory() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("inbox"))));
    QFile inner(dir.filePath(QStringLiteral("inbox/note.txt")));
    QVERIFY(inner.open(QIODevice::WriteOnly));
    inner.write("note");
    inner.close();
    QVERIFY2(openLocal(dir.path()), qPrintable(m_backend->listing()->error()));

    Navigator *nav = m_backend->navigator();
    ListingModel *listing = m_backend->listing();

    QSignalSpy loadedSpy(listing, &ListingModel::loaded);
    nav->descend(QStringLiteral("inbox"));
    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCOMPARE(nav->path(), QStringLiteral("inbox"));
    QVERIFY(nav->canGoBack());

    QQuickWindow *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    // An earlier case may have left the Info drawer open, and a Popup eats
    // presses that land inside it — so the drawer is shut before aiming
    // through where it was.
    // Two pieces of housekeeping, both about the state earlier cases leave
    // behind rather than about the buttons themselves.
    //
    // A dialog in an earlier case took the window's activation and the
    // offscreen platform never hands it back; an inactive window is not sent
    // pointer events, so a click would land nowhere.
    window->requestActivate();
    QVERIFY(QTest::qWaitFor([window] { return window->isActive(); }, 5000));
    // And a Popup closed without waiting for its exit transition is `opened:
    // false` while still `visible: true` — covering the window and eating
    // every press. Nothing is clicked until the overlay is genuinely clear.
    QVERIFY2(QTest::qWaitFor([this] { return closeLingeringPopups(); }, 5000),
             "a popup from an earlier case is still covering the window");
    QObject *table = findByName(QStringLiteral("listingTable"));
    QVERIFY(table);
    QVERIFY(QMetaObject::invokeMethod(table, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // Somewhere over the listing — the same place a thumb press lands in real
    // use. The handler is on the window, so any point not covered by a popup
    // would do.
    QQuickItem *browser = findItem(QStringLiteral("remoteFilePane"));
    QVERIFY(browser);
    const QPoint aim = browser->mapToScene(QPointF(browser->width() / 4,
                                                   browser->height() / 2)).toPoint();

    QTest::mouseClick(window, Qt::BackButton, Qt::NoModifier, aim, 250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(nav->path(), QString());
    QVERIFY(nav->canGoForward());

    QTest::mouseClick(window, Qt::ForwardButton, Qt::NoModifier, aim, 250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(nav->path(), QStringLiteral("inbox"));

    // Past the end of the history the buttons are inert rather than an error:
    // two backs from one level down stop at the root.
    QTest::mouseClick(window, Qt::BackButton, Qt::NoModifier, aim, 250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QTest::mouseClick(window, Qt::BackButton, Qt::NoModifier, aim, 250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(nav->path(), QString());
    QVERIFY(!nav->canGoBack());

    // The handler is on the window, not on the file pane, so a thumb press
    // over the bookmark list on the far side works exactly the same.
    QQuickItem *bookmarks = findItem(QStringLiteral("bookmarkList"));
    QVERIFY2(bookmarks, "the bookmark list is not in the tree");
    const QPoint asidePoint = bookmarks->mapToScene(
        QPointF(bookmarks->width() / 2, bookmarks->height() - 20)).toPoint();
    QTest::mouseClick(window, Qt::ForwardButton, Qt::NoModifier, asidePoint, 250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(nav->path(), QStringLiteral("inbox"));
}

void UiTests::noQmlSourceHardcodesATextSize() {
    // Every size in the UI has to be a binding on the theme's type scale, or
    // `omarchy display text size` silently stops reaching that one label. The
    // help sheet is checked against reality the same way: this is the rule
    // stated as a test rather than as a comment nobody reads.
    // omaport's own sources only: Qt's modules are mounted under the same
    // resource root, and their sizes are not ours to fix.
    const QStringList sources =
        QDir(QStringLiteral(":/")).entryList(QStringList{QStringLiteral("*.qml")}, QDir::Files);
    static const QRegularExpression literal(
        QStringLiteral("font\\.pixelSize\\s*:\\s*[0-9]"));

    QStringList offenders;
    int scanned = 0;
    for (const QString &name : sources) {
        const QString path = QStringLiteral(":/") + name;
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(path));
        ++scanned;

        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i) {
            if (literal.match(lines.at(i)).hasMatch())
                offenders.append(QStringLiteral("%1:%2: %3")
                                     .arg(path).arg(i + 1).arg(lines.at(i).trimmed()));
        }
    }

    // A qrc that stopped delivering the sources would make this test pass by
    // finding nothing at all.
    QVERIFY2(scanned >= 16, qPrintable(QStringLiteral("only %1 QML sources scanned").arg(scanned)));
    QVERIFY2(offenders.isEmpty(),
             qPrintable(QStringLiteral("hardcoded text sizes, use theme.font* or "
                                       "theme.textScale:\n")
                        + offenders.join(QLatin1Char('\n'))));
}

void UiTests::withoutRcloneTheBrowserSaysSoInsteadOfSittingEmpty() {
    // rclone is a runtime dependency we do not ship. A machine without it must
    // get a window that explains itself, not a crash and not a blank table —
    // so this builds a second Backend with rclone hidden from PATH.
    const QByteArray originalPath = qgetenv("PATH");
    QTemporaryDir emptyPath;
    QVERIFY(emptyPath.isValid());
    qputenv("PATH", emptyPath.path().toUtf8());

    Backend headless;
    QVERIFY(!headless.rcloneAvailable());
    QVERIFY(!headless.rcloneMessage().isEmpty());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &headless);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    qputenv("PATH", originalPath);

    // It launches. That is half the claim.
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load without rclone");

    QList<QQuickItem *> states;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    collectItems(window->contentItem(), QStringLiteral("listingRcloneMissingState"), &states);
    QCOMPARE(states.size(), 1);
    // And it says so, where the listing would have been.
    QVERIFY(states.first()->property("visible").toBool());
    QVERIFY(states.first()->property("title").toString().contains(QStringLiteral("rclone")));
    QVERIFY(states.first()->property("detail").toString().contains(
        QStringLiteral("pacman -S rclone")));

    QList<QQuickItem *> disconnected;
    collectItems(window->contentItem(), QStringLiteral("listingNotConnectedState"), &disconnected);
    QCOMPARE(disconnected.size(), 1);
    // One state at a time: "not connected" would send someone hunting for a
    // bookmark when the real problem is a missing package.
    QVERIFY(!disconnected.first()->property("visible").toBool());
}

// ── The local pane ────────────────────────────────────────────────────────
void UiTests::theLocalPaneOpensOnCtrlLAndOnItsButton() {
    QTRY_VERIFY(closeLingeringPopups());
    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    QQuickItem *pane = findItem(QStringLiteral("localPane"));
    QVERIFY2(pane, "the local pane is not in the window at all");
    // Omaport opens in the shape it always had: one pane.
    QVERIFY(!m_backend->localPane()->isVisible());
    QVERIFY(!pane->isVisible());

    // The keyboard half of the promise.
    QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
    QTRY_VERIFY(m_backend->localPane()->isVisible());
    QTRY_VERIFY(pane->isVisible());
    QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
    QTRY_VERIFY(!m_backend->localPane()->isVisible());

    // And the pointer half: a button on the toolbar, never hidden by a narrow
    // window, that reads as pressed while the pane is open.
    QQuickItem *button = findItem(QStringLiteral("localPaneButton"));
    QVERIFY2(button, "the toolbar has no local-pane button");
    QVERIFY(button->isVisible());
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(m_backend->localPane()->isVisible());
    QTRY_VERIFY(button->property("checked").toBool());
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(!m_backend->localPane()->isVisible());
}

void UiTests::bothPanesAreRealTablesWithSelectionsOfTheirOwn() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid() && local.isValid());
    for (const char *name : {"far-one.txt", "far-two.txt"}) {
        QFile file(remote.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }
    for (const char *name : {"near-one.txt", "near-two.txt", "near-three.txt"}) {
        QFile file(local.filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }

    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    QVERIFY(openLocalPane(local.path()));

    // Two tables, two models, two sets of rows — and neither of them is the
    // other's.
    QQuickItem *remoteTable = findItem(QStringLiteral("listingTable"));
    QQuickItem *localTable = findItem(QStringLiteral("localTable"));
    QVERIFY2(remoteTable, "the remote table is missing");
    QVERIFY2(localTable, "the local table is missing");
    QVERIFY(remoteTable != localTable);
    QCOMPARE(m_backend->listing()->count(), 2);
    QCOMPARE(m_backend->localPane()->listing()->count(), 3);

    QQuickItem *remotePane = findItem(QStringLiteral("remoteFilePane"));
    QQuickItem *localPaneFiles = findItem(QStringLiteral("localFilePane"));
    QVERIFY(remotePane && localPaneFiles);

    // A selection in one pane leaves the other's alone: the bug this exists to
    // stop is one ItemSelectionModel shared by both tables.
    QVERIFY(QMetaObject::invokeMethod(remotePane, "selectRow", Q_ARG(QVariant, 1)));
    QVERIFY(QMetaObject::invokeMethod(localPaneFiles, "selectRow", Q_ARG(QVariant, 2)));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(remotePane->property("selectedRows").toList(), QVariantList{1});
    QCOMPARE(localPaneFiles->property("selectedRows").toList(), QVariantList{2});

    m_backend->localPane()->setVisible(false);
}

void UiTests::aDropFromOnePaneIntoTheOtherTransfersThatWay() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid() && local.isValid());
    QFile far(remote.filePath(QStringLiteral("far.txt")));
    QVERIFY(far.open(QIODevice::WriteOnly));
    far.write("far");
    far.close();
    QFile near(local.filePath(QStringLiteral("near.txt")));
    QVERIFY(near.open(QIODevice::WriteOnly));
    near.write("near");
    near.close();

    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    QVERIFY(openLocalPane(local.path()));

    QQuickItem *remotePane = findItem(QStringLiteral("remoteFilePane"));
    QQuickItem *localPaneFiles = findItem(QStringLiteral("localFilePane"));
    QVERIFY(remotePane && localPaneFiles);

    // The panes carry the keys that let exactly one of them accept the
    // other's rows, and neither accept its own.
    QCOMPARE(remotePane->property("dragKey").toString(), QStringLiteral("omaport/remote-rows"));
    QCOMPARE(remotePane->property("acceptKey").toString(), QStringLiteral("omaport/local-rows"));
    QCOMPARE(localPaneFiles->property("dragKey").toString(), QStringLiteral("omaport/local-rows"));
    QCOMPARE(localPaneFiles->property("acceptKey").toString(),
             QStringLiteral("omaport/remote-rows"));

    // A pointer drag cannot be delivered offscreen, so what is driven here is
    // the function the DropArea calls when one lands — the whole of what a
    // drop does, minus the gesture.
    const int before = m_backend->transfers()->count();
    QVERIFY(QMetaObject::invokeMethod(remotePane, "acceptRows",
                                      Q_ARG(QVariant, QVariantList{0})));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(m_backend->transfers()->count(), before + 1);
    QVariantMap queued = m_backend->transfers()->get(before);
    // Dropped on the remote: it went up, and it is the local pane's file.
    QCOMPARE(queued.value(QStringLiteral("name")).toString(), QStringLiteral("near.txt"));
    QVERIFY(!queued.value(QStringLiteral("isDownload")).toBool());

    QVERIFY(QMetaObject::invokeMethod(localPaneFiles, "acceptRows",
                                      Q_ARG(QVariant, QVariantList{0})));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QCOMPARE(m_backend->transfers()->count(), before + 2);
    queued = m_backend->transfers()->get(before + 1);
    // Dropped on the local pane: it came down, into the folder that pane is
    // showing rather than into the download folder.
    QCOMPARE(queued.value(QStringLiteral("name")).toString(), QStringLiteral("far.txt"));
    QVERIFY(queued.value(QStringLiteral("isDownload")).toBool());
    QCOMPARE(QDir(queued.value(QStringLiteral("destination")).toString()), QDir(local.path()));

    m_backend->transfers()->cancelAll();
    m_backend->transfers()->clearFinished();
    m_backend->localPane()->setVisible(false);
}

void UiTests::theTransferKeysFollowTheLocalPaneWhenItIsOpen() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir remote;
    QTemporaryDir local;
    QTemporaryDir downloads;
    QVERIFY(remote.isValid() && local.isValid() && downloads.isValid());
    QFile far(remote.filePath(QStringLiteral("wanted.txt")));
    QVERIFY(far.open(QIODevice::WriteOnly));
    far.write("wanted");
    far.close();
    QFile near(local.filePath(QStringLiteral("sending.txt")));
    QVERIFY(near.open(QIODevice::WriteOnly));
    near.write("sending");
    near.close();

    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    m_backend->transfers()->setDownloadFolder(downloads.path());
    QVERIFY(openLocalPane(local.path()));

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    QQuickItem *remotePane = findItem(QStringLiteral("remoteFilePane"));
    QQuickItem *localPaneFiles = findItem(QStringLiteral("localFilePane"));
    QVERIFY(remotePane && localPaneFiles);
    QVERIFY(QMetaObject::invokeMethod(remotePane, "selectRow", Q_ARG(QVariant, 0)));
    QVERIFY(QMetaObject::invokeMethod(localPaneFiles, "selectRow", Q_ARG(QVariant, 0)));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // Ctrl+Down: the remote's selection, into the folder the local pane is
    // showing rather than into the download folder.
    int before = m_backend->transfers()->count();
    QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
    QTRY_COMPARE(m_backend->transfers()->count(), before + 1);
    QVariantMap queued = m_backend->transfers()->get(before);
    QCOMPARE(queued.value(QStringLiteral("name")).toString(), QStringLiteral("wanted.txt"));
    QCOMPARE(QDir(queued.value(QStringLiteral("destination")).toString()), QDir(local.path()));

    // Ctrl+Up: the local pane's selection, up to the remote — and never the
    // file chooser, which offscreen would be a dialog nobody can answer.
    before = m_backend->transfers()->count();
    QTest::keyClick(window, Qt::Key_Up, Qt::ControlModifier);
    QTRY_COMPARE(m_backend->transfers()->count(), before + 1);
    queued = m_backend->transfers()->get(before);
    QCOMPARE(queued.value(QStringLiteral("name")).toString(), QStringLiteral("sending.txt"));
    QVERIFY(!queued.value(QStringLiteral("isDownload")).toBool());

    m_backend->transfers()->cancelAll();
    m_backend->transfers()->clearFinished();
    m_backend->localPane()->setVisible(false);
}

void UiTests::aRowDraggedFromOnePaneToTheOtherIsARealGesture() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid() && local.isValid());
    QFile near(local.filePath(QStringLiteral("dragged.txt")));
    QVERIFY(near.open(QIODevice::WriteOnly));
    near.write("dragged across\n");
    near.close();

    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    QVERIFY(openLocalPane(local.path()));

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    window->resize(1200, 760);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *localTable = findItem(QStringLiteral("localTable"));
    QQuickItem *remoteTable = findItem(QStringLiteral("listingTable"));
    QVERIFY(localTable && remoteTable);
    QVERIFY(QMetaObject::invokeMethod(localTable, "forceLayout"));
    QVERIFY(QMetaObject::invokeMethod(remoteTable, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // The row to pick up, and the table to let go of it over.
    QQuickItem *cell = nullptr;
    QMetaObject::invokeMethod(localTable, "itemAtCell", Q_RETURN_ARG(QQuickItem *, cell),
                              Q_ARG(int, 0), Q_ARG(int, 0));
    QVERIFY2(cell, "the local pane has no first row to drag");
    // QVERIFY2 above returns from the test when `cell` is null; the analyser
    // cannot see through the macro, so it reads this as a deref of the null it
    // just ruled out.
    const QPoint from =
        // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
        cell->mapToScene(QPointF(cell->width() / 2.0, cell->height() / 2.0)).toPoint();
    const QPoint to =
        remoteTable->mapToScene(QPointF(remoteTable->width() / 2.0, 40)).toPoint();

    // A press, a walk across the window and a release: the DragHandler's
    // threshold, the drag proxy's position and the DropArea's keys are all in
    // the picture, exactly as they are under a real pointer.
    const int before = m_backend->transfers()->count();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
    for (int step = 1; step <= 12; ++step) {
        const QPoint at(from.x() + (to.x() - from.x()) * step / 12,
                        from.y() + (to.y() - from.y()) * step / 12);
        QTest::mouseMove(window, at);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QTRY_COMPARE(m_backend->transfers()->count(), before + 1);
    const QVariantMap queued = m_backend->transfers()->get(before);
    QCOMPARE(queued.value(QStringLiteral("name")).toString(), QStringLiteral("dragged.txt"));
    // Dragged onto the remote pane, so it went up.
    QVERIFY(!queued.value(QStringLiteral("isDownload")).toBool());

    // And the bytes actually arrive, which is the whole point of the gesture.
    QVERIFY(QTest::qWaitFor([&remote] {
        return QFileInfo::exists(remote.filePath(QStringLiteral("dragged.txt")));
    }, 60000));
    QFile landed(remote.filePath(QStringLiteral("dragged.txt")));
    QVERIFY(landed.open(QIODevice::ReadOnly));
    QCOMPARE(landed.readAll(), QByteArray("dragged across\n"));

    // ── And back the other way, which is the direction that did not exist ──
    // A row dragged *out* of the remote pane. Under Wayland this could never
    // reach a file manager — the drag would have to hand over a URI for a file
    // nobody has downloaded yet — so the destination is a pane inside the same
    // window, and the drop is a download into the folder it is showing.
    QFile far(remote.filePath(QStringLiteral("coming-back.txt")));
    QVERIFY(far.open(QIODevice::WriteOnly));
    far.write("back down again\n");
    far.close();
    m_backend->listing()->refresh();
    QTRY_VERIFY(m_backend->listing()->rowOfName(QStringLiteral("coming-back.txt")) >= 0);

    const int backRow = m_backend->listing()->rowOfName(QStringLiteral("coming-back.txt"));
    QVERIFY(QMetaObject::invokeMethod(remoteTable, "forceLayout"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QQuickItem *remoteCell = nullptr;
    QMetaObject::invokeMethod(remoteTable, "itemAtCell", Q_RETURN_ARG(QQuickItem *, remoteCell),
                              Q_ARG(int, 0), Q_ARG(int, backRow));
    QVERIFY2(remoteCell, "the remote pane has no row to drag out");

    const QPoint outFrom = remoteCell
                               ->mapToScene(QPointF(remoteCell->width() / 2.0,
                                                    remoteCell->height() / 2.0))
                               .toPoint();
    const QPoint outTo =
        localTable->mapToScene(QPointF(localTable->width() / 2.0, 40)).toPoint();

    const int beforeDown = m_backend->transfers()->count();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, outFrom);
    for (int step = 1; step <= 12; ++step) {
        const QPoint at(outFrom.x() + (outTo.x() - outFrom.x()) * step / 12,
                        outFrom.y() + (outTo.y() - outFrom.y()) * step / 12);
        QTest::mouseMove(window, at);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, outTo);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QTRY_COMPARE(m_backend->transfers()->count(), beforeDown + 1);
    const QVariantMap down = m_backend->transfers()->get(beforeDown);
    QCOMPARE(down.value(QStringLiteral("name")).toString(),
             QStringLiteral("coming-back.txt"));
    QVERIFY(down.value(QStringLiteral("isDownload")).toBool());
    QVERIFY(QTest::qWaitFor([&local] {
        return QFileInfo::exists(local.filePath(QStringLiteral("coming-back.txt")));
    }, 60000));

    // Both panes show what just happened, without anyone pressing refresh.
    QTRY_VERIFY(m_backend->localPane()->listing()->rowOfName(
                    QStringLiteral("coming-back.txt")) >= 0);
    QTRY_VERIFY(m_backend->listing()->rowOfName(QStringLiteral("dragged.txt")) >= 0);

    m_backend->localPane()->setVisible(false);
}

void UiTests::everyTransferRowPaintsItsOwnTransfer() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    // The bug this exists to stop: the panel built each row from one
    // `queue.get(index)` call, which is a binding that depends on nothing. A
    // second batch painted the first batch's name, and no row's progress or
    // state ever changed after the moment it appeared.
    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid() && local.isValid());
    QFile far(remote.filePath(QStringLiteral("pulled.txt")));
    QVERIFY(far.open(QIODevice::WriteOnly));
    far.write("pulled");
    far.close();
    QFile near(local.filePath(QStringLiteral("pushed.txt")));
    QVERIFY(near.open(QIODevice::WriteOnly));
    near.write("pushed");
    near.close();

    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    QVERIFY(openLocalPane(local.path()));
    m_backend->transfers()->clearFinished();
    m_backend->transfers()->cancelAll();
    m_backend->transfers()->clearFinished();

    // One each way, queued one after the other rather than as one batch.
    m_backend->uploadLocalRows(QVariantList{0});
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const int pulledRow = m_backend->listing()->rowOfName(QStringLiteral("pulled.txt"));
    QVERIFY(pulledRow >= 0);
    m_backend->downloadRowsToLocal(QVariantList{pulledRow});
    QCOMPARE(m_backend->transfers()->count(), 2);

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *list = findItem(QStringLiteral("transferRows"));
    QVERIFY2(list, "the transfer panel has no rows view");
    // The panel grows into view over an animation, and a ListView with no
    // height has no delegates to inspect.
    QTRY_VERIFY(list->height() > 0);

    // What each delegate is actually painting, by the index it was given.
    const auto painted = [this] {
        QMap<int, QVariantMap> found;
        const QList<QQuickItem *> rows = findItems(QStringLiteral("transferRow"));
        for (QQuickItem *row : rows)
            found.insert(row->property("rowIndex").toInt(),
                         row->property("transfer").toMap());
        return found;
    };

    QTRY_COMPARE(painted().size(), 2);
    QCOMPARE(painted().value(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("pushed.txt"));
    QVERIFY(!painted().value(0).value(QStringLiteral("isDownload")).toBool());
    QCOMPARE(painted().value(1).value(QStringLiteral("name")).toString(),
             QStringLiteral("pulled.txt"));
    QVERIFY(painted().value(1).value(QStringLiteral("isDownload")).toBool());

    // And a row keeps up with its transfer rather than freezing at the moment
    // it was built: both of these end up saying so on their own.
    QVERIFY(QTest::qWaitFor([this] {
        return m_backend->transfers()->finishedCount() == 2;
    }, 60000));
    QTRY_VERIFY(painted().value(0).value(QStringLiteral("finished")).toBool());
    QTRY_VERIFY(painted().value(1).value(QStringLiteral("finished")).toBool());

    m_backend->transfers()->clearFinished();
    m_backend->localPane()->setVisible(false);
}

void UiTests::theServerPaneSitsLeftOfTheLocalOne() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");
    QVERIFY2(waitForDaemon(), "the rclone daemon never became ready");
    QTRY_VERIFY(closeLingeringPopups());

    QTemporaryDir remote;
    QTemporaryDir local;
    QVERIFY(remote.isValid() && local.isValid());
    QVERIFY2(openLocal(remote.path()), qPrintable(m_backend->listing()->error()));
    QVERIFY(openLocalPane(local.path()));

    auto *window = qobject_cast<QQuickWindow *>(root());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QQuickItem *remotePane = findItem(QStringLiteral("remoteFilePane"));
    QQuickItem *localPane = findItem(QStringLiteral("localPane"));
    QVERIFY(remotePane && localPane);
    QVERIFY(localPane->isVisible());

    // The window reads left to right: the bookmark list, the server those
    // bookmarks open, and then this machine. Both panes have real width, and
    // the server's ends where the local one begins. Read through QTRY,
    // because a pane that has just been shown is laid out on the next frame
    // rather than on this one.
    const auto sceneRect = [](QQuickItem *item) {
        return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    };
    QTRY_VERIFY(sceneRect(localPane).width() > 0);
    QTRY_VERIFY(sceneRect(remotePane).width() > 0);
    QTRY_VERIFY2(sceneRect(remotePane).right() <= sceneRect(localPane).left() + 1,
                 "the two panes overlap rather than sitting side by side");

    const QRectF server = sceneRect(remotePane);
    const QRectF mine = sceneRect(localPane);
    QVERIFY2(server.left() < mine.left(),
             qPrintable(QStringLiteral("the server pane starts at %1 and the local one at %2")
                            .arg(server.left()).arg(mine.left())));

    // And the bookmark list is still further left than either of them.
    QQuickItem *bookmarks = findItem(QStringLiteral("bookmarkList"));
    QVERIFY(bookmarks);
    QVERIFY(bookmarks->mapRectToScene(QRectF(0, 0, bookmarks->width(), 1)).left()
            < server.left());

    m_backend->localPane()->setVisible(false);
}

QTEST_MAIN(UiTests)

#include "ui_tests.moc"
