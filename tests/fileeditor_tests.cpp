#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <functional>

#include <unistd.h>

#include "fileeditor.h"
#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"
#include "transfers.h"

// The edit-in-$EDITOR round trip, driven by a **scripted editor**: a real shell
// script on $EDITOR that saves the way a real editor saves, launched as a real
// process, against a real `rclone rcd`. Nothing is stubbed — when a test says
// the remote file changed, it read the file back off the disk rclone wrote it
// to.
//
// The two hard cases are the ones that break naive implementations: an editor
// that saves by renaming a temp file over the target (vim's default, which
// destroys the inode a file watch is holding), and an editor that writes and
// exits before any debounce could fire.
class FileEditorTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void theEditorIsResolvedTheWayATerminalUserExpects();
    void terminalEditorsAreWrappedInATerminal();

    void aFullRoundTripChangesTheRemoteFile();
    void aRenameStyleSaveIsStillDetected();
    void twoQuickSavesAreOneUploadAndTheLastOneWins();
    void anEditorThatSavesNothingUploadsNothing();
    void aFailedUploadKeepsTheFileAndSaysWhereItIs();
    void aCleanSessionLeavesNothingBehind();
    void aSecondEditWhileOneIsOpenIsRefused();

private:
    // Writes an executable shell script and points $EDITOR at it. `body` runs
    // with "$1" set to the file being edited.
    QString scriptedEditor(const QString &name, const QString &body);
    static bool waitFor(const std::function<bool()> &done, int timeoutMs = 30000);
    static QByteArray readAll(const QString &path);

    QTemporaryDir m_runtime;
    QString m_scriptDir;
};

void FileEditorTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        QSKIP("rclone is not installed, so there is nothing real to test against.");

    // Edits are staged under $XDG_RUNTIME_DIR; pinning it here keeps this suite
    // out of the real one and lets the cleanup test assert emptiness.
    QVERIFY(m_runtime.isValid());
    qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
    m_scriptDir = m_runtime.filePath(QStringLiteral("editors"));
    QVERIFY(QDir().mkpath(m_scriptDir));
}

void FileEditorTests::init() {
    // Every test states its own editor; none inherits the developer's.
    qunsetenv("VISUAL");
    qunsetenv("EDITOR");
    qunsetenv("TERMINAL");
}

QString FileEditorTests::scriptedEditor(const QString &name, const QString &body) {
    QString path = QDir(m_scriptDir).filePath(name);
    QFile script(path);
    if (!script.open(QIODevice::WriteOnly))
        return {};
    script.write("#!/bin/sh\nset -e\n");
    script.write(body.toUtf8());
    script.write("\n");
    script.close();
    script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    qputenv("EDITOR", path.toUtf8());
    return path;
}

bool FileEditorTests::waitFor(const std::function<bool()> &done, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

QByteArray FileEditorTests::readAll(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

// ── Resolving the editor ─────────────────────────────────────────────────────

void FileEditorTests::theEditorIsResolvedTheWayATerminalUserExpects() {
    const QString file = QStringLiteral("/tmp/subject.txt");

    // Nothing set: the desktop's own idea of how to open this file.
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("xdg-open"), file}));

    // $EDITOR alone.
    qputenv("EDITOR", "gedit");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("gedit"), file}));

    // $VISUAL wins, as it does everywhere else in Unix.
    qputenv("VISUAL", "gvim-gui");
    QCOMPARE(FileEditor::resolveEditorCommand(file).constFirst(),
             QStringLiteral("gvim-gui"));

    // A command line, not just a program name.
    qputenv("VISUAL", "code --wait");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("code"), QStringLiteral("--wait"), file}));

    qunsetenv("VISUAL");
    qunsetenv("EDITOR");
}

void FileEditorTests::terminalEditorsAreWrappedInATerminal() {
    const QString file = QStringLiteral("/tmp/subject.txt");

    QVERIFY(FileEditor::isTerminalEditor(QStringLiteral("nvim")));
    QVERIFY(FileEditor::isTerminalEditor(QStringLiteral("/usr/bin/vim")));
    QVERIFY(FileEditor::isTerminalEditor(QStringLiteral("hx")));
    QVERIFY(!FileEditor::isTerminalEditor(QStringLiteral("gedit")));
    QVERIFY(!FileEditor::isTerminalEditor(QStringLiteral("code")));

    // A terminal editor started from a GUI process has no tty to draw on, so
    // it gets one.
    qputenv("TERMINAL", "alacritty");
    qputenv("EDITOR", "nvim");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("alacritty"), QStringLiteral("-e"),
                          QStringLiteral("nvim"), file}));

    // Not every terminal takes `-e`. Omarchy's default launcher takes the
    // command straight after `--`, and passing it `-e` would open an empty
    // terminal with the file unedited.
    qputenv("TERMINAL", "xdg-terminal-exec");
    qputenv("EDITOR", "nvim");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("xdg-terminal-exec"), QStringLiteral("--"),
                          QStringLiteral("nvim"), file}));

    // kitty and foot take it with no separator at all.
    qputenv("TERMINAL", "kitty");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("kitty"), QStringLiteral("nvim"), file}));

    // A GUI editor is left exactly alone.
    qputenv("TERMINAL", "alacritty");
    qputenv("EDITOR", "gedit");
    QCOMPARE(FileEditor::resolveEditorCommand(file),
             QStringList({QStringLiteral("gedit"), file}));

    qunsetenv("TERMINAL");
    qunsetenv("EDITOR");
}

// ── The round trip ───────────────────────────────────────────────────────────

void FileEditorTests::aFullRoundTripChangesTheRemoteFile() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("roundtrip"));
    const QString remoteFile = root + QStringLiteral("/config.ini");
    QFile seed(remoteFile);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("original = yes\n");
    seed.close();

    // Writes and exits immediately — well inside the debounce window, which is
    // exactly the case a watcher alone would lose.
    QVERIFY(!scriptedEditor(QStringLiteral("append.sh"),
                            QStringLiteral("printf 'edited = true\\n' >> \"$1\""))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    QSignalSpy openedSpy(&editor, &FileEditor::opened);
    QSignalSpy uploadStartedSpy(&editor, &FileEditor::uploadStarted);
    QSignalSpy uploadFinishedSpy(&editor, &FileEditor::uploadFinished);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);
    QSignalSpy failedSpy(&editor, &FileEditor::failed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("config.ini"));

    QVERIFY(waitFor([&] { return !openedSpy.isEmpty(); }));
    // The name survives the trip, so the editor gets its syntax highlighting.
    QCOMPARE(QFileInfo(editor.localPath()).fileName(), QStringLiteral("config.ini"));

    QVERIFY2(waitFor([&] { return !closedSpy.isEmpty(); }), "the edit never finished");
    QVERIFY2(failedSpy.isEmpty(), "the edit reported a failure");

    QCOMPARE(uploadStartedSpy.count(), 1);
    QCOMPARE(uploadFinishedSpy.count(), 1);
    QVERIFY(uploadFinishedSpy.first().first().toBool());

    // The proof: the file rclone owns, read back off the disk.
    QCOMPARE(readAll(remoteFile), QByteArray("original = yes\nedited = true\n"));
}

void FileEditorTests::aRenameStyleSaveIsStillDetected() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("renamesave"));
    const QString remoteFile = root + QStringLiteral("/notes.md");
    QFile seed(remoteFile);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("# notes\n");
    seed.close();

    // How vim actually saves: write a new file, rename it over the target. The
    // inode a naive file watch is holding is gone by the end of this line.
    QVERIFY(!scriptedEditor(
                 QStringLiteral("rename.sh"),
                 QStringLiteral("cp \"$1\" \"$1.swp\"\n"
                                "printf 'saved by rename\\n' >> \"$1.swp\"\n"
                                "mv \"$1.swp\" \"$1\"\n"
                                "sleep 1"))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    QSignalSpy uploadStartedSpy(&editor, &FileEditor::uploadStarted);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);
    QSignalSpy failedSpy(&editor, &FileEditor::failed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("notes.md"));
    QVERIFY2(waitFor([&] { return !closedSpy.isEmpty(); }), "the edit never finished");
    QVERIFY(failedSpy.isEmpty());

    QCOMPARE(uploadStartedSpy.count(), 1);
    QCOMPARE(readAll(remoteFile), QByteArray("# notes\nsaved by rename\n"));
}

void FileEditorTests::twoQuickSavesAreOneUploadAndTheLastOneWins() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("debounce"));
    const QString remoteFile = root + QStringLiteral("/draft.txt");
    QFile seed(remoteFile);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("draft\n");
    seed.close();

    // Two saves 50 ms apart — inside the 300 ms debounce — then a pause long
    // enough that the upload happens while the editor is still open, so the
    // exit-time check has nothing left to do.
    QVERIFY(!scriptedEditor(QStringLiteral("twosaves.sh"),
                            QStringLiteral("printf 'first save\\n' >> \"$1\"\n"
                                           "sleep 0.05\n"
                                           "printf 'second save\\n' >> \"$1\"\n"
                                           "sleep 2"))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);
    QCOMPARE(editor.debounceInterval(), 300);

    QSignalSpy uploadStartedSpy(&editor, &FileEditor::uploadStarted);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);
    QSignalSpy failedSpy(&editor, &FileEditor::failed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("draft.txt"));
    QVERIFY2(waitFor([&] { return !closedSpy.isEmpty(); }), "the edit never finished");
    QVERIFY(failedSpy.isEmpty());

    // Two saves, one upload: the debounce coalesced them.
    QCOMPARE(uploadStartedSpy.count(), 1);
    // And it is the *last* save that reached the remote, not the first.
    QCOMPARE(readAll(remoteFile), QByteArray("draft\nfirst save\nsecond save\n"));
}

void FileEditorTests::anEditorThatSavesNothingUploadsNothing() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("nosave"));
    const QString remoteFile = root + QStringLiteral("/untouched.txt");
    const QByteArray original("do not change me\n");
    QFile seed(remoteFile);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write(original);
    seed.close();
    const QDateTime originalTime = QFileInfo(remoteFile).lastModified();

    // Opens, looks, quits. Some editors touch the file's atime doing even that.
    QVERIFY(!scriptedEditor(QStringLiteral("quit.sh"),
                            QStringLiteral("cat \"$1\" > /dev/null\nsleep 0.5"))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    QSignalSpy uploadStartedSpy(&editor, &FileEditor::uploadStarted);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("untouched.txt"));
    QVERIFY2(waitFor([&] { return !closedSpy.isEmpty(); }), "the edit never finished");

    QCOMPARE(uploadStartedSpy.count(), 0);
    QCOMPARE(readAll(remoteFile), original);
    // Untouched means untouched: no upload means no new modification time.
    QCOMPARE(QFileInfo(remoteFile).lastModified(), originalTime);
}

void FileEditorTests::aFailedUploadKeepsTheFileAndSaysWhereItIs() {
    if (getuid() == 0)
        QSKIP("running as root, which can write into a directory with no write bit.");

    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("failedupload"));
    const QString remoteFile = root + QStringLiteral("/precious.txt");
    const QByteArray original("the only copy\n");
    QFile seed(remoteFile);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write(original);
    seed.close();

    QVERIFY(!scriptedEditor(QStringLiteral("slowsave.sh"),
                            QStringLiteral("sleep 0.6\n"
                                           "printf 'work worth keeping\\n' >> \"$1\"\n"
                                           "sleep 1"))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    QSignalSpy openedSpy(&editor, &FileEditor::opened);
    QSignalSpy uploadFinishedSpy(&editor, &FileEditor::uploadFinished);
    QSignalSpy failedSpy(&editor, &FileEditor::failed);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("precious.txt"));
    QVERIFY(waitFor([&] { return !openedSpy.isEmpty(); }));
    const QString kept = editor.localPath();
    QVERIFY(QFileInfo::exists(kept));

    // The remote goes read-only after the download and before the save: the
    // upload will fail with the file already edited, which is the only moment
    // this can actually lose someone's work.
    QVERIFY(QFile::setPermissions(root, QFile::ReadOwner | QFile::ExeOwner));

    QVERIFY2(waitFor([&] { return !failedSpy.isEmpty(); }), "the failure was never reported");
    QVERIFY(!uploadFinishedSpy.isEmpty());
    QVERIFY2(!uploadFinishedSpy.first().first().toBool(), "the upload claimed success");

    // The message carries the path, and the path still has the work at it.
    const QString reportedPath = failedSpy.first().at(1).toString();
    QCOMPARE(reportedPath, kept);
    QVERIFY2(QFileInfo::exists(kept), "the edit was thrown away");
    QCOMPARE(readAll(kept), QByteArray("the only copy\nwork worth keeping\n"));

    // Let the harness clean up after itself.
    QVERIFY(QFile::setPermissions(root, QFile::ReadOwner | QFile::WriteOwner |
                                            QFile::ExeOwner));
    // And the remote is exactly as it was — a failed upload changes nothing.
    QCOMPARE(readAll(remoteFile), original);

    // The session ends on its own once the editor quits; the kept file is not
    // swept up with it.
    QVERIFY(waitFor([&] { return !closedSpy.isEmpty(); }));
    QVERIFY2(QFileInfo::exists(kept), "the kept edit was cleaned up after all");
}

void FileEditorTests::aCleanSessionLeavesNothingBehind() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("cleanup"));
    QFile seed(root + QStringLiteral("/tidy.txt"));
    QVERIFY(seed.open(QIODevice::WriteOnly));
    seed.write("tidy\n");
    seed.close();

    QVERIFY(!scriptedEditor(QStringLiteral("tidy.sh"),
                            QStringLiteral("printf 'and tidied\\n' >> \"$1\""))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    // What is already staged — including the deliberately kept edit from the
    // failed-upload test, which must survive this one untouched.
    const QDir staging(FileEditor::editRoot());
    const QStringList before = staging.entryList(QDir::NoDotAndDotDot | QDir::AllEntries);

    QSignalSpy closedSpy(&editor, &FileEditor::closed);
    QSignalSpy openedSpy(&editor, &FileEditor::opened);
    editor.open(RcTestServer::localFs(root), QStringLiteral("tidy.txt"));
    QVERIFY(waitFor([&] { return !openedSpy.isEmpty(); }));
    const QString workingDir = QFileInfo(editor.localPath()).absolutePath();
    QVERIFY(QFileInfo::exists(workingDir));

    QVERIFY(waitFor([&] { return !closedSpy.isEmpty(); }));

    QVERIFY(!editor.isActive());
    // This session's working directory is gone — an edit is not a way to fill
    // $XDG_RUNTIME_DIR one file at a time…
    QVERIFY2(!QFileInfo::exists(workingDir), qPrintable(workingDir));
    // …and it took nothing else with it.
    QCOMPARE(staging.entryList(QDir::NoDotAndDotDot | QDir::AllEntries), before);
}

void FileEditorTests::aSecondEditWhileOneIsOpenIsRefused() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("onlyone"));
    for (const QString &name : {QStringLiteral("one.txt"), QStringLiteral("two.txt")}) {
        QFile seed(root + QLatin1Char('/') + name);
        QVERIFY(seed.open(QIODevice::WriteOnly));
        seed.write("x\n");
        seed.close();
    }

    QVERIFY(!scriptedEditor(QStringLiteral("linger.sh"), QStringLiteral("sleep 1"))
                 .isEmpty());

    TransferModel transfers;
    transfers.setClient(server.client());
    FileEditor editor;
    editor.setTransfers(&transfers);

    QSignalSpy openedSpy(&editor, &FileEditor::opened);
    QSignalSpy failedSpy(&editor, &FileEditor::failed);
    QSignalSpy closedSpy(&editor, &FileEditor::closed);

    editor.open(RcTestServer::localFs(root), QStringLiteral("one.txt"));
    QVERIFY(waitFor([&] { return !openedSpy.isEmpty(); }));

    // A second Edit while one is live must not silently replace it — the first
    // file's temp copy is still the only place its unsaved work lives.
    editor.open(RcTestServer::localFs(root), QStringLiteral("two.txt"));
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(editor.fileName(), QStringLiteral("one.txt"));

    QVERIFY(waitFor([&] { return !closedSpy.isEmpty(); }));
}

QTEST_MAIN(FileEditorTests)
#include "fileeditor_tests.moc"
