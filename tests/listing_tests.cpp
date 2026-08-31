#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <functional>

#include <unistd.h>

#include "listing.h"
#include "navigator.h"
#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"

// The browser's model, driven against a **real** `rclone rcd` over a real
// directory tree. Nothing here is mocked: every file operation is asserted on
// disk with QDir/QFile as well as in the model, so a green run means rclone
// actually moved the bytes.
class ListingTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    void humanSizesReadTheWayRclonePrintsThem();
    void modesRenderAsPermissionStrings();
    void subpathFsAppendsAfterTheClosingColon();

    void listReturnsExactlyTheTreeOnDisk();
    void sortingCoversEveryColumnAndBothDirections();
    void directoriesFirstCanBeTurnedOff();
    void filterNarrowsAndClearingRestores();
    void hidingDotfilesHoldsThemBackWithoutLosingThem();
    void makingADirectoryShowsUpAndExistsOnDisk();
    void renamingAFileMovesItOnDisk();
    void renamingADirectoryMovesItOnDisk();
    void duplicatingAFileCopiesItByteForByte();
    void deletingAFileThenANonEmptyDirectory();
    void deletingAWholeSelectionTakesEveryRowAndReportsOnce();
    void duplicatingAWholeSelectionNamesEveryCopyWithoutACollision();
    void twoDuplicatesOfTheSameShapeDoNotLandOnOneName();
    void aFailedListingReportsTheErrorAndKeepsTheRows();
    void aFolderWeCannotReadSaysSoRatherThanLookingEmpty();
    void abortingAnInFlightListingEmitsNothing();
    void destroyingTheModelMidListingIsSafe();
    void permissionsArriveOnlyWhenAskedFor();
    void aRevisitedDirectoryComesFromTheCache();
    void tenThousandEntriesStayResponsive();

private:
    // A fresh copy of the standard tree, so no test can disturb another.
    QString seedTree(const QString &name) const;
    static void writeFile(const QString &path, const QByteArray &contents,
                          const QDateTime &modified = QDateTime());
    // Points a model at `directory` and waits for the listing to land.
    bool listDirectory(ListingModel *model, const QString &directory,
                       const QString &path = QString());
    static bool waitForLoad(ListingModel *model, int timeoutMs = 20000);
    // Runs a mutation and waits for both its result and the refresh it causes.
    // Takes the action as a callable because a rejected name reports back
    // synchronously, before any spy created afterwards could see it.
    static bool runOperation(ListingModel *model, const std::function<void()> &action,
                             QString *message = nullptr);

    RcTestServer m_server;
};

void ListingTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        QSKIP("rclone is not installed: install it to prove the browser against a real daemon");
    QVERIFY2(m_server.start(), qPrintable(m_server.error()));
}

void ListingTests::writeFile(const QString &path, const QByteArray &contents,
                             const QDateTime &modified) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(contents), static_cast<qint64>(contents.size()));
    file.close();
    if (modified.isValid()) {
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(modified, QFileDevice::FileModificationTime));
        file.close();
    }
}

QString ListingTests::seedTree(const QString &name) const {
    const QString root = m_server.makeDir(name);

    // Distinct sizes and distinct timestamps, so sorting on either column has
    // exactly one right answer. Names chosen to break naive parsers: a space,
    // a comma (rclone's own connection-string separator) and a dotfile.
    const QDateTime base = QDateTime::fromSecsSinceEpoch(1600000000);
    writeFile(root + QStringLiteral("/alpha.txt"), QByteArray(5, 'a'), base.addSecs(400));
    writeFile(root + QStringLiteral("/a file.txt"), QByteArray(11, 'b'), base.addSecs(300));
    writeFile(root + QStringLiteral("/comma,name.txt"), QByteArray(3, 'c'), base.addSecs(200));
    writeFile(root + QStringLiteral("/.dotfile"), QByteArray(2, 'd'), base.addSecs(100));

    QDir().mkpath(root + QStringLiteral("/zebra"));
    writeFile(root + QStringLiteral("/zebra/nested.bin"), QByteArray(7, 'z'));
    QDir().mkpath(root + QStringLiteral("/beta dir"));
    writeFile(root + QStringLiteral("/beta dir/inner.txt"), QByteArray(4, 'i'));

    return root;
}

bool ListingTests::waitForLoad(ListingModel *model, int timeoutMs) {
    QSignalSpy loadedSpy(model, &ListingModel::loaded);
    QSignalSpy errorSpy(model, &ListingModel::errorChanged);
    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && errorSpy.isEmpty() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return !loadedSpy.isEmpty();
}

bool ListingTests::listDirectory(ListingModel *model, const QString &directory,
                                 const QString &path) {
    QSignalSpy loadedSpy(model, &ListingModel::loaded);
    QSignalSpy errorSpy(model, &ListingModel::errorChanged);
    model->load(RcTestServer::localFs(directory), path);

    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && errorSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return !loadedSpy.isEmpty();
}

bool ListingTests::runOperation(ListingModel *model, const std::function<void()> &action,
                                QString *message) {
    QSignalSpy operationSpy(model, &ListingModel::operationFinished);
    QSignalSpy loadedSpy(model, &ListingModel::loaded);
    action();

    QElapsedTimer timer;
    timer.start();
    while (operationSpy.isEmpty() && timer.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (operationSpy.isEmpty())
        return false;

    const QList<QVariant> &arguments = operationSpy.first();
    const bool ok = arguments.at(1).toBool();
    if (message)
        *message = arguments.at(2).toString();
    if (!ok)
        return false;

    // A successful operation re-lists: waiting for that is what makes the
    // "appears in the model" half of every assertion below meaningful.
    while (loadedSpy.isEmpty() && timer.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return !loadedSpy.isEmpty();
}

void ListingTests::humanSizesReadTheWayRclonePrintsThem() {
    QCOMPARE(listing::humanSize(-1), QString());
    QCOMPARE(listing::humanSize(0), QStringLiteral("0 B"));
    QCOMPARE(listing::humanSize(999), QStringLiteral("999 B"));
    QCOMPARE(listing::humanSize(1000), QStringLiteral("1.0 kB"));
    QCOMPARE(listing::humanSize(1500), QStringLiteral("1.5 kB"));
    QCOMPARE(listing::humanSize(20000), QStringLiteral("20 kB"));
    QCOMPARE(listing::humanSize(1000000), QStringLiteral("1.0 MB"));
    QCOMPARE(listing::humanSize(5LL * 1000 * 1000 * 1000), QStringLiteral("5.0 GB"));
}

void ListingTests::modesRenderAsPermissionStrings() {
    QCOMPARE(listing::permissionsFromMode(QStringLiteral("100644")),
             QStringLiteral("-rw-r--r--"));
    QCOMPARE(listing::permissionsFromMode(QStringLiteral("40755")),
             QStringLiteral("drwxr-xr-x"));
    QCOMPARE(listing::permissionsFromMode(QStringLiteral("120777")),
             QStringLiteral("lrwxrwxrwx"));
    // A backend that reports nothing, or nonsense, gets an empty cell rather
    // than an invented permission string.
    QCOMPARE(listing::permissionsFromMode(QString()), QString());
    QCOMPARE(listing::permissionsFromMode(QStringLiteral("not-a-mode")), QString());
}

void ListingTests::subpathFsAppendsAfterTheClosingColon() {
    QCOMPARE(listing::fsWithSubpath(QStringLiteral(":local:/tmp/x"), QStringLiteral("sub")),
             QStringLiteral(":local:/tmp/x/sub"));
    QCOMPARE(listing::fsWithSubpath(QStringLiteral(":local:/tmp/x/"), QStringLiteral("/sub/")),
             QStringLiteral(":local:/tmp/x/sub"));
    // Everything after the closing colon is the path, so a comma there is data
    // and needs no quoting.
    QCOMPARE(listing::fsWithSubpath(QStringLiteral(":sftp,host=example.com:/srv"),
                                    QStringLiteral("odd,name")),
             QStringLiteral(":sftp,host=example.com:/srv/odd,name"));
    QCOMPARE(listing::fsWithSubpath(QStringLiteral(":local:/tmp"), QString()),
             QStringLiteral(":local:/tmp"));
}

void ListingTests::listReturnsExactlyTheTreeOnDisk() {
    const QString root = seedTree(QStringLiteral("basic"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    QCOMPARE(model.rowCount(), 6);
    QCOMPARE(model.columnCount(), int(ListingModel::ColumnCount));
    QVERIFY(model.error().isEmpty());
    QVERIFY(!model.isLoading());

    // Default sort: directories first, then name ascending.
    QStringList names;
    for (int row = 0; row < model.rowCount(); ++row)
        names.append(model.entry(row).name);
    QCOMPARE(names, QStringList({QStringLiteral("beta dir"), QStringLiteral("zebra"),
                                 QStringLiteral(".dotfile"), QStringLiteral("a file.txt"),
                                 QStringLiteral("alpha.txt"),
                                 QStringLiteral("comma,name.txt")}));

    const int alpha = model.rowOfName(QStringLiteral("alpha.txt"));
    QVERIFY(alpha >= 0);
    QVERIFY(!model.entry(alpha).isDir);
    QCOMPARE(model.entry(alpha).size, 5);
    QCOMPARE(model.entry(alpha).path, QStringLiteral("alpha.txt"));
    QCOMPARE(model.index(alpha, ListingModel::SizeColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("5 B"));

    const int zebra = model.rowOfName(QStringLiteral("zebra"));
    QVERIFY(model.entry(zebra).isDir);
    // A directory's byte count is backend noise, so the column stays empty.
    QCOMPARE(model.index(zebra, ListingModel::SizeColumn).data(Qt::DisplayRole).toString(),
             QString());
    QCOMPARE(model.index(zebra, ListingModel::NameColumn).data(ListingModel::IconNameRole)
                 .toString(),
             QStringLiteral("folder"));

    // The comma is data, not a separator: it survives the round trip intact.
    const int comma = model.rowOfName(QStringLiteral("comma,name.txt"));
    QCOMPARE(model.entry(comma).size, 3);

    // Descending into a subdirectory keeps paths relative to the fs root.
    QVERIFY(listDirectory(&model, root, QStringLiteral("zebra")));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.entry(0).name, QStringLiteral("nested.bin"));
    QCOMPARE(model.entry(0).path, QStringLiteral("zebra/nested.bin"));
}

void ListingTests::sortingCoversEveryColumnAndBothDirections() {
    const QString root = seedTree(QStringLiteral("sorting"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    const auto fileNames = [&model] {
        QStringList names;
        for (int row = 0; row < model.rowCount(); ++row) {
            if (!model.entry(row).isDir)
                names.append(model.entry(row).name);
        }
        return names;
    };
    const auto directoryNames = [&model] {
        QStringList names;
        for (int row = 0; row < model.rowCount(); ++row) {
            if (model.entry(row).isDir)
                names.append(model.entry(row).name);
        }
        return names;
    };
    const auto directoriesLeadTheList = [&model] {
        bool seenFile = false;
        for (int row = 0; row < model.rowCount(); ++row) {
            if (model.entry(row).isDir && seenFile)
                return false;
            seenFile = seenFile || !model.entry(row).isDir;
        }
        return true;
    };

    // Name, descending. Directories-first must survive the reversal rather
    // than scattering folders through the files.
    model.sortBy(ListingModel::NameColumn);
    QVERIFY(!model.sortAscending());
    QVERIFY(directoriesLeadTheList());
    QCOMPARE(directoryNames(),
             QStringList({QStringLiteral("zebra"), QStringLiteral("beta dir")}));
    QCOMPARE(fileNames(), QStringList({QStringLiteral("comma,name.txt"),
                                       QStringLiteral("alpha.txt"),
                                       QStringLiteral("a file.txt"),
                                       QStringLiteral(".dotfile")}));

    // Clicking the same header again returns to ascending.
    model.sortBy(ListingModel::NameColumn);
    QVERIFY(model.sortAscending());
    QCOMPARE(fileNames(), QStringList({QStringLiteral(".dotfile"),
                                       QStringLiteral("a file.txt"),
                                       QStringLiteral("alpha.txt"),
                                       QStringLiteral("comma,name.txt")}));

    model.setSort(ListingModel::SizeColumn, true);
    QVERIFY(directoriesLeadTheList());
    QCOMPARE(fileNames(), QStringList({QStringLiteral(".dotfile"),
                                       QStringLiteral("comma,name.txt"),
                                       QStringLiteral("alpha.txt"),
                                       QStringLiteral("a file.txt")}));

    model.setSort(ListingModel::SizeColumn, false);
    QCOMPARE(fileNames(), QStringList({QStringLiteral("a file.txt"),
                                       QStringLiteral("alpha.txt"),
                                       QStringLiteral("comma,name.txt"),
                                       QStringLiteral(".dotfile")}));

    // Modified: seeded with distinct timestamps, oldest first.
    model.setSort(ListingModel::ModifiedColumn, true);
    QCOMPARE(fileNames(), QStringList({QStringLiteral(".dotfile"),
                                       QStringLiteral("comma,name.txt"),
                                       QStringLiteral("a file.txt"),
                                       QStringLiteral("alpha.txt")}));

    model.setSort(ListingModel::ModifiedColumn, false);
    QCOMPARE(fileNames(), QStringList({QStringLiteral("alpha.txt"),
                                       QStringLiteral("a file.txt"),
                                       QStringLiteral("comma,name.txt"),
                                       QStringLiteral(".dotfile")}));

    // The sort survives navigating elsewhere and back: it is a session
    // preference, not a property of one directory.
    QVERIFY(listDirectory(&model, root, QStringLiteral("zebra")));
    QCOMPARE(model.sortColumn(), int(ListingModel::ModifiedColumn));
    QVERIFY(!model.sortAscending());
}

void ListingTests::directoriesFirstCanBeTurnedOff() {
    const QString root = seedTree(QStringLiteral("dirsfirst"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    model.setDirectoriesFirst(false);
    QStringList names;
    for (int row = 0; row < model.rowCount(); ++row)
        names.append(model.entry(row).name);
    // Purely alphabetical now, folders interleaved with files.
    QCOMPARE(names, QStringList({QStringLiteral(".dotfile"), QStringLiteral("a file.txt"),
                                 QStringLiteral("alpha.txt"), QStringLiteral("beta dir"),
                                 QStringLiteral("comma,name.txt"), QStringLiteral("zebra")}));

    model.setDirectoriesFirst(true);
    QVERIFY(model.entry(0).isDir);
}

void ListingTests::filterNarrowsAndClearingRestores() {
    const QString root = seedTree(QStringLiteral("filtering"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    QCOMPARE(model.totalCount(), 6);

    // Case-insensitive substring, applied in the model: no request goes out.
    QSignalSpy loadedSpy(&model, &ListingModel::loaded);
    model.setFilter(QStringLiteral("TXT"));
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.totalCount(), 6);
    QCOMPARE(loadedSpy.count(), 0);

    model.setFilter(QStringLiteral("comma"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.entry(0).name, QStringLiteral("comma,name.txt"));

    model.setFilter(QStringLiteral("beta"));
    QCOMPARE(model.rowCount(), 1);
    QVERIFY(model.entry(0).isDir);

    model.setFilter(QStringLiteral("no such thing"));
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(model.isEmpty());

    model.setFilter(QString());
    QCOMPARE(model.rowCount(), 6);
    QCOMPARE(loadedSpy.count(), 0);
}

void ListingTests::hidingDotfilesHoldsThemBackWithoutLosingThem() {
    const QString root = seedTree(QStringLiteral("hidden"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    // The model shows everything until told otherwise; the preference is what
    // turns hiding on, and Backend is what applies it.
    QVERIFY(model.showHidden());
    QCOMPARE(model.hiddenCount(), 0);
    const int total = model.rowCount();
    QVERIFY(model.rowOfName(QStringLiteral(".dotfile")) >= 0);

    model.setShowHidden(false);
    QCOMPARE(model.rowCount(), total - 1);
    QCOMPARE(model.rowOfName(QStringLiteral(".dotfile")), -1);
    // Held back, not lost: the row is still there to be counted, which is what
    // lets the status line say how many are out of sight.
    QCOMPARE(model.hiddenCount(), 1);
    QCOMPARE(model.totalCount(), total);

    // Hidden outranks the filter: typing the name of a dotfile must not
    // conjure it back.
    model.setFilter(QStringLiteral("dotfile"));
    QCOMPARE(model.rowCount(), 0);
    model.setFilter(QStringLiteral("alpha"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.entry(0).name, QStringLiteral("alpha.txt"));
    model.setFilter(QString());

    // No refetch to show one again — the rows never left memory.
    QSignalSpy loadedSpy(&model, &ListingModel::loaded);
    model.setShowHidden(true);
    QCOMPARE(loadedSpy.count(), 0);
    QCOMPARE(model.rowCount(), total);
    QCOMPARE(model.hiddenCount(), 0);
}

void ListingTests::makingADirectoryShowsUpAndExistsOnDisk() {
    const QString root = seedTree(QStringLiteral("mkdir"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    QVERIFY(runOperation(&model, [&] { model.makeDirectory(QStringLiteral("new folder")); }));

    QVERIFY2(QDir(root + QStringLiteral("/new folder")).exists(), "rclone did not create it");
    QVERIFY(model.rowOfName(QStringLiteral("new folder")) >= 0);
    QVERIFY(model.entry(model.rowOfName(QStringLiteral("new folder"))).isDir);
    QCOMPARE(model.rowCount(), 7);

    // A name with a slash in it is a path, not a folder name, and is refused
    // before it ever reaches rclone.
    QString message;
    QVERIFY(!runOperation(
        &model, [&] { model.makeDirectory(QStringLiteral("a/b")); }, &message));
    QVERIFY(!message.isEmpty());
    QVERIFY(!QDir(root + QStringLiteral("/a")).exists());
}

void ListingTests::renamingAFileMovesItOnDisk() {
    const QString root = seedTree(QStringLiteral("rename-file"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    QVERIFY(runOperation(&model, [&] {
        model.rename(model.rowOfName(QStringLiteral("alpha.txt")),
                     QStringLiteral("renamed file.txt"));
    }));

    QVERIFY(!QFile::exists(root + QStringLiteral("/alpha.txt")));
    QVERIFY(QFile::exists(root + QStringLiteral("/renamed file.txt")));
    QCOMPARE(QFileInfo(root + QStringLiteral("/renamed file.txt")).size(), 5);

    QCOMPARE(model.rowOfName(QStringLiteral("alpha.txt")), -1);
    QVERIFY(model.rowOfName(QStringLiteral("renamed file.txt")) >= 0);
    QCOMPARE(model.rowCount(), 6);
}

void ListingTests::renamingADirectoryMovesItOnDisk() {
    const QString root = seedTree(QStringLiteral("rename-dir"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    // operations/movefile refuses a directory outright, so this is the
    // sync/move path — the one that would silently do nothing if the
    // subpath connection strings were built wrong.
    QVERIFY(runOperation(&model, [&] {
        model.rename(model.rowOfName(QStringLiteral("zebra")), QStringLiteral("moved,dir"));
    }));

    QVERIFY(!QDir(root + QStringLiteral("/zebra")).exists());
    QVERIFY(QDir(root + QStringLiteral("/moved,dir")).exists());
    QVERIFY(QFile::exists(root + QStringLiteral("/moved,dir/nested.bin")));
    QCOMPARE(QFileInfo(root + QStringLiteral("/moved,dir/nested.bin")).size(), 7);

    QCOMPARE(model.rowOfName(QStringLiteral("zebra")), -1);
    QVERIFY(model.rowOfName(QStringLiteral("moved,dir")) >= 0);
}

void ListingTests::duplicatingAFileCopiesItByteForByte() {
    const QString root = seedTree(QStringLiteral("duplicate"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    QVERIFY(runOperation(
        &model, [&] { model.duplicate(model.rowOfName(QStringLiteral("a file.txt"))); }));

    const QString original = root + QStringLiteral("/a file.txt");
    const QString copy = root + QStringLiteral("/a file (copy).txt");
    QVERIFY(QFile::exists(original));
    QVERIFY2(QFile::exists(copy), "the duplicate is not on disk");

    QFile source(original);
    QFile destination(copy);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QVERIFY(destination.open(QIODevice::ReadOnly));
    QCOMPARE(destination.readAll(), source.readAll());

    QVERIFY(model.rowOfName(QStringLiteral("a file (copy).txt")) >= 0);
    QCOMPARE(model.rowCount(), 7);

    // Duplicating again must not overwrite the first copy.
    QVERIFY(runOperation(
        &model, [&] { model.duplicate(model.rowOfName(QStringLiteral("a file.txt"))); }));
    QVERIFY(QFile::exists(copy));
    QVERIFY(QFile::exists(root + QStringLiteral("/a file (copy) (copy).txt")));
}

void ListingTests::deletingAFileThenANonEmptyDirectory() {
    const QString root = seedTree(QStringLiteral("deleting"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    QVERIFY(runOperation(
        &model, [&] { model.remove(model.rowOfName(QStringLiteral("comma,name.txt"))); }));
    QVERIFY2(!QFile::exists(root + QStringLiteral("/comma,name.txt")),
             "the file is still on disk");
    QCOMPARE(model.rowOfName(QStringLiteral("comma,name.txt")), -1);
    QCOMPARE(model.rowCount(), 5);

    // "beta dir" holds a file, so this is the recursive path the confirmation
    // dialog has to warn about.
    QVERIFY(QFile::exists(root + QStringLiteral("/beta dir/inner.txt")));
    QVERIFY(runOperation(
        &model, [&] { model.remove(model.rowOfName(QStringLiteral("beta dir"))); }));

    QVERIFY2(!QDir(root + QStringLiteral("/beta dir")).exists(),
             "the directory is still on disk");
    QVERIFY(!QFile::exists(root + QStringLiteral("/beta dir/inner.txt")));
    QCOMPARE(model.rowOfName(QStringLiteral("beta dir")), -1);
    QCOMPARE(model.rowCount(), 4);
}

// Several rows at once, which is what a selection asks for. The batch has to
// resolve every row to an entry before the first request goes out: the view
// renumbers itself under the rows that come after each deletion, so indices
// captured lazily would send the second request at the wrong file.
void ListingTests::deletingAWholeSelectionTakesEveryRowAndReportsOnce() {
    const QString root = seedTree(QStringLiteral("deleting-many"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    model.setShowHidden(false);
    QCOMPARE(model.rowCount(), 5);

    // Three of the five visible rows, one of them a directory with a file in
    // it, and deliberately not in view order: the model sorts them itself.
    const QVariantList rows = {model.rowOfName(QStringLiteral("zebra")),
                               model.rowOfName(QStringLiteral("alpha.txt")),
                               model.rowOfName(QStringLiteral("comma,name.txt"))};
    for (const QVariant &row : rows)
        QVERIFY(row.toInt() >= 0);

    QSignalSpy operationSpy(&model, &ListingModel::operationFinished);
    QVERIFY(runOperation(&model, [&] { model.removeMany(rows); }));

    // One report for the batch, not one per file: the UI shows a single
    // outcome and refreshes once.
    QCOMPARE(operationSpy.count(), 1);
    QCOMPARE(operationSpy.first().at(0).toString(), QStringLiteral("delete"));
    QVERIFY(operationSpy.first().at(1).toBool());

    // Gone from disk, all three, recursively where it had to be.
    QVERIFY2(!QFile::exists(root + QStringLiteral("/alpha.txt")), "alpha.txt survived");
    QVERIFY2(!QFile::exists(root + QStringLiteral("/comma,name.txt")),
             "comma,name.txt survived");
    QVERIFY2(!QDir(root + QStringLiteral("/zebra")).exists(), "the folder survived");
    QVERIFY(!QFile::exists(root + QStringLiteral("/zebra/nested.bin")));

    // And the survivor is still there, untouched — the point of resolving the
    // rows up front.
    QVERIFY2(QFile::exists(root + QStringLiteral("/a file.txt")),
             "a row that was never selected was deleted anyway");
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(model.rowOfName(QStringLiteral("a file.txt")) >= 0);
    QVERIFY(model.rowOfName(QStringLiteral("beta dir")) >= 0);
}

void ListingTests::duplicatingAWholeSelectionNamesEveryCopyWithoutACollision() {
    const QString root = seedTree(QStringLiteral("duplicating-many"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    model.setShowHidden(false);

    const QVariantList rows = {model.rowOfName(QStringLiteral("alpha.txt")),
                               model.rowOfName(QStringLiteral("a file.txt")),
                               model.rowOfName(QStringLiteral("beta dir"))};
    for (const QVariant &row : rows)
        QVERIFY(row.toInt() >= 0);

    QSignalSpy operationSpy(&model, &ListingModel::operationFinished);
    QVERIFY(runOperation(&model, [&] { model.duplicateMany(rows); }));
    QCOMPARE(operationSpy.count(), 1);
    QCOMPARE(operationSpy.first().at(0).toString(), QStringLiteral("duplicate"));

    // Each copy keeps its extension, and the folder's copy brought its
    // contents with it.
    QVERIFY2(QFile::exists(root + QStringLiteral("/alpha (copy).txt")), "no copy of alpha.txt");
    QVERIFY2(QFile::exists(root + QStringLiteral("/a file (copy).txt")),
             "no copy of a file.txt");
    QVERIFY2(QFile::exists(root + QStringLiteral("/beta dir (copy)/inner.txt")),
             "the folder's copy is empty");
    QCOMPARE(QFileInfo(root + QStringLiteral("/alpha (copy).txt")).size(), 5);

    // Six visible rows now: the three originals, the three copies, and the
    // untouched rest.
    QCOMPARE(model.rowOfName(QStringLiteral("alpha.txt")) >= 0, true);
    QCOMPARE(model.rowCount(), 8);
}

// Two rows whose duplicates would land on the same name. A batch resolves its
// names against what it has already claimed as well as against the directory,
// or the second copy would silently overwrite the first.
void ListingTests::twoDuplicatesOfTheSameShapeDoNotLandOnOneName() {
    const QString root = m_server.makeDir(QStringLiteral("duplicate-collision"));
    writeFile(root + QStringLiteral("/report.txt"), QByteArray(3, 'r'));
    writeFile(root + QStringLiteral("/report (copy).txt"), QByteArray(9, 'c'));

    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    QCOMPARE(model.rowCount(), 2);

    const QVariantList both = {0, 1};
    QVERIFY(runOperation(&model, [&] { model.duplicateMany(both); }));

    // "report.txt" cannot take "report (copy).txt" — that exists — so it goes
    // one further, and the other copy must not land on the same name.
    QCOMPARE(model.rowCount(), 4);
    QVERIFY2(QFile::exists(root + QStringLiteral("/report (copy) (copy).txt")),
             "the first duplicate did not step past the name already there");
    QVERIFY2(QFile::exists(root + QStringLiteral("/report (copy) (copy) (copy).txt")),
             "the second duplicate landed on the first one's name");
    // And neither original was touched on the way past.
    QCOMPARE(QFileInfo(root + QStringLiteral("/report.txt")).size(), 3);
    QCOMPARE(QFileInfo(root + QStringLiteral("/report (copy).txt")).size(), 9);
}

void ListingTests::aFailedListingReportsTheErrorAndKeepsTheRows() {
    const QString root = seedTree(QStringLiteral("failing"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    QCOMPARE(model.rowCount(), 6);

    QSignalSpy errorSpy(&model, &ListingModel::errorChanged);
    model.load(RcTestServer::localFs(root), QStringLiteral("nowhere"));

    QElapsedTimer timer;
    timer.start();
    while (errorSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    QVERIFY2(!model.error().isEmpty(), "a failed listing reported nothing at all");
    // rclone's own words, verbatim, on their way to the error bar.
    QVERIFY2(model.error().contains(QStringLiteral("directory not found")),
             qPrintable(model.error()));
    QVERIFY(!model.isLoading());
    // And the table still shows the directory the user was looking at.
    QCOMPARE(model.rowCount(), 6);

    model.clearError();
    QVERIFY(model.error().isEmpty());
}

void ListingTests::aFolderWeCannotReadSaysSoRatherThanLookingEmpty() {
    if (::geteuid() == 0)
        QSKIP("running as root: no directory is unreadable");

    const QString root = m_server.makeDir(QStringLiteral("denied"));
    const QString locked = root + QStringLiteral("/locked");
    QVERIFY(QDir().mkpath(locked));
    writeFile(locked + QStringLiteral("/secret.txt"), QByteArray("hidden"));
    QVERIFY(QFile::setPermissions(locked, QFileDevice::Permissions()));

    ListingModel model;
    model.setClient(m_server.client());

    // rclone answers an unreadable directory with HTTP 200 and an empty list,
    // logging the reason only to its own stats. Without the group probe the
    // browser would cheerfully report "this folder is empty", which is the one
    // thing it must never say about a folder it simply cannot read.
    QSignalSpy errorSpy(&model, &ListingModel::errorChanged);
    QVERIFY(listDirectory(&model, root, QStringLiteral("locked")));
    QCOMPARE(model.rowCount(), 0);

    QElapsedTimer timer;
    timer.start();
    while (model.error().isEmpty() && timer.elapsed() < 15000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    QVERIFY2(!model.error().isEmpty(), "an unreadable folder reported nothing");
    QVERIFY2(model.error().contains(QStringLiteral("permission denied")),
             qPrintable(model.error()));

    // Restored so QTemporaryDir can clean up after itself.
    QVERIFY(QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                              | QFileDevice::ExeOwner));

    // And a readable directory that really is empty still reports no error at
    // all — the probe must not cry wolf.
    const QString emptyDir = m_server.makeDir(QStringLiteral("denied/plain-empty"));
    Q_UNUSED(emptyDir)
    ListingModel clean;
    clean.setClient(m_server.client());
    QVERIFY(listDirectory(&clean, root, QStringLiteral("plain-empty")));
    QCOMPARE(clean.rowCount(), 0);
    timer.restart();
    while (timer.elapsed() < 1200)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY2(clean.error().isEmpty(), qPrintable(clean.error()));
}

void ListingTests::abortingAnInFlightListingEmitsNothing() {
    const QString root = seedTree(QStringLiteral("aborting"));
    ListingModel model;
    model.setClient(m_server.client());

    QSignalSpy loadedSpy(&model, &ListingModel::loaded);
    // Navigate into a directory and straight back out again, before the first
    // listing can possibly have answered.
    model.load(RcTestServer::localFs(root), QStringLiteral("zebra"));
    model.load(RcTestServer::localFs(root), QString());
    QVERIFY(waitForLoad(&model));

    // Let anything still in flight arrive and be ignored.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 1500)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    // The abandoned listing delivered nothing: only the root ever arrived,
    // and it arrived once.
    for (const QList<QVariant> &emission : loadedSpy)
        QCOMPARE(emission.first().toString(), QString());
    QCOMPARE(loadedSpy.count(), 1);
    QCOMPARE(model.path(), QString());
    QCOMPARE(model.rowCount(), 6);
}

void ListingTests::destroyingTheModelMidListingIsSafe() {
    const QString root = seedTree(QStringLiteral("teardown"));
    auto *model = new ListingModel;
    model->setClient(m_server.client());
    model->load(RcTestServer::localFs(root), QString());

    // The browser closing while a listing is in flight: the reply must not
    // land on a dead model.
    delete model;

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 1500)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(true); // reaching here without a crash is the assertion
}

void ListingTests::permissionsArriveOnlyWhenAskedFor() {
    const QString root = seedTree(QStringLiteral("permissions"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));

    // Off by default: rclone is not asked for metadata, so no row has any.
    QVERIFY(!model.showPermissions());
    for (int row = 0; row < model.rowCount(); ++row)
        QVERIFY(model.entry(row).permissions.isEmpty());

    // Turning it on re-fetches, because the flag is part of the request.
    QSignalSpy loadedSpy(&model, &ListingModel::loaded);
    model.setShowPermissions(true);
    QElapsedTimer timer;
    timer.start();
    while (loadedSpy.isEmpty() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(!loadedSpy.isEmpty());

    const int alpha = model.rowOfName(QStringLiteral("alpha.txt"));
    QVERIFY(alpha >= 0);
    const QString permissions = model.entry(alpha).permissions;
    QCOMPARE(permissions.size(), 10);
    QVERIFY2(permissions.startsWith(QLatin1Char('-')), qPrintable(permissions));
    QVERIFY2(permissions.at(1) == QLatin1Char('r'), qPrintable(permissions));

    const int zebra = model.rowOfName(QStringLiteral("zebra"));
    QVERIFY(model.entry(zebra).permissions.startsWith(QLatin1Char('d')));
    QCOMPARE(model.index(zebra, ListingModel::PermissionsColumn).data(Qt::DisplayRole)
                 .toString(),
             model.entry(zebra).permissions);
}

void ListingTests::aRevisitedDirectoryComesFromTheCache() {
    const QString root = seedTree(QStringLiteral("caching"));
    ListingModel model;
    model.setClient(m_server.client());
    QVERIFY(listDirectory(&model, root));
    QVERIFY(listDirectory(&model, root, QStringLiteral("zebra")));

    // Going back: served from memory, so it is on screen before any event
    // loop turn at all.
    QSignalSpy loadedSpy(&model, &ListingModel::loaded);
    model.load(RcTestServer::localFs(root), QString());
    QCOMPARE(loadedSpy.count(), 1);
    QCOMPARE(model.rowCount(), 6);
    QVERIFY(!model.isLoading());

    // A mutation drops the cache, so nothing stale can be served afterwards.
    QVERIFY(runOperation(&model, [&] { model.makeDirectory(QStringLiteral("fresh")); }));
    QCOMPARE(model.rowCount(), 7);

    QSignalSpy revisitSpy(&model, &ListingModel::loaded);
    model.load(RcTestServer::localFs(root), QStringLiteral("zebra"));
    // Not instant this time: the cache was invalidated, so this is a request.
    QCOMPARE(revisitSpy.count(), 0);
    QVERIFY(waitForLoad(&model));
}

void ListingTests::tenThousandEntriesStayResponsive() {
    const QString root = m_server.makeDir(QStringLiteral("big"));
    constexpr int total = 10000;
    for (int i = 0; i < total; ++i) {
        QFile file(root + QStringLiteral("/entry-%1.dat").arg(i, 5, 10, QLatin1Char('0')));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(i % 97, 'x'));
        file.close();
    }

    ListingModel model;
    model.setClient(m_server.client());

    QElapsedTimer timer;
    timer.start();
    QVERIFY2(listDirectory(&model, root), qPrintable(model.error()));
    const qint64 listMs = timer.elapsed();
    QCOMPARE(model.rowCount(), total);

    // Sorting and filtering must be index work on data already in memory, not
    // another round trip — that is what keeps a big bucket from freezing the
    // UI on every header click.
    timer.restart();
    model.setSort(ListingModel::SizeColumn, false);
    const qint64 sortMs = timer.elapsed();
    timer.restart();
    model.setFilter(QStringLiteral("entry-004"));
    const qint64 filterMs = timer.elapsed();
    QCOMPARE(model.rowCount(), 100);
    model.setFilter(QString());

    qInfo("10k entries: list %lldms, sort %lldms, filter %lldms", listMs, sortMs, filterMs);
    // Generous bounds: this is a "no UI freeze" assertion, not a benchmark.
    QVERIFY2(sortMs < 2000, qPrintable(QStringLiteral("sort took %1ms").arg(sortMs)));
    QVERIFY2(filterMs < 2000, qPrintable(QStringLiteral("filter took %1ms").arg(filterMs)));
}

QTEST_MAIN(ListingTests)

#include "listing_tests.moc"
