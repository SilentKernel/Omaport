#include <QSignalSpy>
#include <QTest>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>

#include <functional>

#include <unistd.h>

#include "fileinfo.h"
#include "listing.h"
#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"

// The Info panel's model, against a **real** `rclone rcd`. Every assertion is
// made against the file on disk — its byte count, its mtime, its mode, its
// SHA-256 computed here rather than taken from rclone's word for it.
//
// The permissions tests are where this suite earns its keep. rclone v1.75 has
// no chmod endpoint (`rc/list` carries none, and the sftp backend has no
// backend commands either), so Omaport shows the mode and refuses to pretend it
// can change it. These tests pin both halves of that: the mode it reads is
// right, and the reason it gives for not writing one is present and specific.
class FileInfoTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    void modesReduceToTheOctalAPersonWouldType();
    void backendsAreNamedFromTheConnectionString();

    void sizeAndModifiedTimeMatchTheFileOnDisk();
    void mimeTypeTellsTextFromPng();
    void checksumOnDemandMatchesTheFilesOwnSha256();
    void checksumIsNeverFetchedUntilAsked();
    void aBackendWithoutSha256FallsBackToAHashItHas();
    void permissionsReadAsSixFourFourAndSevenFiveFive();
    void permissionsAreReadOnlyAndSayWhy();
    void aBackendWithNoPermissionsSaysThatInsteadOfInventingSome();
    void directoriesReportNoSizeAndOfferNoHash();
    void aFileThatIsNoLongerThereSaysSo();

private:
    static void writeFile(const QString &path, const QByteArray &contents);
    // Points `info` at one file and waits for the stat *and* the capability
    // probe to land — permissionsReason is only true once fsinfo has answered.
    bool inspect(FileInfo *info, const QString &fs, const QString &path);
    static bool waitFor(const std::function<bool()> &done, int timeoutMs = 20000);

    QString m_root;
};

void FileInfoTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        QSKIP("rclone is not installed, so there is nothing real to test against.");
}

void FileInfoTests::writeFile(const QString &path, const QByteArray &contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(contents), static_cast<qint64>(contents.size()));
    file.close();
}

bool FileInfoTests::waitFor(const std::function<bool()> &done, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

bool FileInfoTests::inspect(FileInfo *info, const QString &fs, const QString &path) {
    QSignalSpy inspectedSpy(info, &FileInfo::inspected);
    QSignalSpy errorSpy(info, &FileInfo::errorChanged);
    info->inspect(fs, path);

    const bool arrived = waitFor([&] { return !inspectedSpy.isEmpty() || !errorSpy.isEmpty(); });
    if (!arrived)
        return false;
    // The capability probe is a second request; the reason text depends on it.
    waitFor([&] { return !info->permissionsReason().isEmpty(); }, 5000);
    return !inspectedSpy.isEmpty();
}

// ── Pure helpers ─────────────────────────────────────────────────────────────

void FileInfoTests::modesReduceToTheOctalAPersonWouldType() {
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("100644")), QStringLiteral("0644"));
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("100755")), QStringLiteral("0755"));
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("40755")), QStringLiteral("0755"));
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("100600")), QStringLiteral("0600"));
    // A mode with no permission bits at all still renders as one.
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("100000")), QStringLiteral("0000"));
    // Nothing invented out of nothing, or out of nonsense.
    QCOMPARE(fileinfo::octalFromMode(QString()), QString());
    QCOMPARE(fileinfo::octalFromMode(QStringLiteral("not-a-mode")), QString());
}

void FileInfoTests::backendsAreNamedFromTheConnectionString() {
    QCOMPARE(fileinfo::backendOf(QStringLiteral(":local:/tmp/x")), QStringLiteral("local"));
    QCOMPARE(fileinfo::backendOf(QStringLiteral(":sftp,host=example.com,user=me:/srv")),
             QStringLiteral("sftp"));
    QCOMPARE(fileinfo::backendOf(QStringLiteral(":memory:")), QStringLiteral("memory"));
    // A named remote from rclone.conf tells us nothing about its protocol.
    QCOMPARE(fileinfo::backendOf(QStringLiteral("mybox:/srv")), QString());
}

// ── General ──────────────────────────────────────────────────────────────────

void FileInfoTests::sizeAndModifiedTimeMatchTheFileOnDisk() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("general"));

    const QByteArray contents(4097, 'x');
    const QString path = root + QStringLiteral("/report.txt");
    writeFile(path, contents);

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, RcTestServer::localFs(root), QStringLiteral("report.txt")));

    QCOMPARE(info.name(), QStringLiteral("report.txt"));
    QCOMPARE(info.displayPath(), QStringLiteral("/report.txt"));
    QVERIFY(!info.isDir());
    // The exact byte count, not a rounded one.
    QCOMPARE(info.size(), static_cast<qint64>(contents.size()));
    QCOMPARE(info.humanSize(), listing::humanSize(contents.size()));
    QVERIFY(info.exactSize().contains(QStringLiteral("4")));

    const QDateTime onDisk = QFileInfo(path).lastModified();
    QVERIFY(info.modified().isValid());
    // Within a second of the real one: rclone reports in the file's own
    // timezone and to the backend's precision, not to the nanosecond.
    QVERIFY2(qAbs(info.modified().secsTo(onDisk)) <= 1,
             qPrintable(QStringLiteral("rclone said %1, the file says %2")
                            .arg(info.modified().toString(Qt::ISODate),
                                 onDisk.toString(Qt::ISODate))));
}

void FileInfoTests::mimeTypeTellsTextFromPng() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("mime"));

    writeFile(root + QStringLiteral("/notes.txt"), QByteArray("plain words\n"));
    // A real 1x1 PNG, header and all, so nothing here rests on the extension
    // alone being believed.
    const QByteArray png = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
    writeFile(root + QStringLiteral("/pixel.png"), png);

    const QString fs = RcTestServer::localFs(root);
    FileInfo info;
    info.setClient(server.client());

    QVERIFY(inspect(&info, fs, QStringLiteral("notes.txt")));
    QVERIFY2(info.mimeType().startsWith(QStringLiteral("text/")),
             qPrintable(info.mimeType()));

    QVERIFY(inspect(&info, fs, QStringLiteral("pixel.png")));
    QCOMPARE(info.mimeType().section(QLatin1Char(';'), 0, 0).trimmed(),
             QStringLiteral("image/png"));
}

void FileInfoTests::checksumOnDemandMatchesTheFilesOwnSha256() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("hash"));

    const QByteArray contents = QByteArray("omaport checksum subject\n").repeated(500);
    writeFile(root + QStringLiteral("/blob.bin"), contents);

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, RcTestServer::localFs(root), QStringLiteral("blob.bin")));

    QCOMPARE(info.hashType(), QStringLiteral("sha256"));
    QVERIFY(info.canHash());
    QVERIFY(info.checksum().isEmpty());

    QSignalSpy checksumSpy(&info, &FileInfo::checksumChanged);
    info.fetchChecksum();
    QVERIFY(waitFor([&] { return !info.checksum().isEmpty(); }));
    QVERIFY(!info.isHashing());

    const QByteArray expected =
        QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex();
    QCOMPARE(info.checksum().toLatin1(), expected);
}

void FileInfoTests::checksumIsNeverFetchedUntilAsked() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("lazyhash"));
    writeFile(root + QStringLiteral("/quiet.txt"), QByteArray("no hashing please\n"));

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, RcTestServer::localFs(root), QStringLiteral("quiet.txt")));

    // Hashing reads the whole object. Selecting a file must never do it: give
    // it every chance to misbehave, then assert that it did not.
    waitFor([] { return false; }, 300);
    QVERIFY(info.checksum().isEmpty());
    QVERIFY(!info.isHashing());
}

void FileInfoTests::aBackendWithoutSha256FallsBackToAHashItHas() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));

    // rclone's in-memory backend offers md5 and nothing else, which is exactly
    // the object-store case: the panel must still offer the hash it does have.
    const QString fs = QStringLiteral(":memory:");
    const QByteArray contents("in memory, hashed by md5\n");

    // Put something there to hash, through rclone itself.
    QFile source(server.root() + QStringLiteral("/seed.txt"));
    QVERIFY(source.open(QIODevice::WriteOnly));
    source.write(contents);
    source.close();

    RcCall *copy = server.client()->call(
        QStringLiteral("operations/copyfile"),
        {{QStringLiteral("srcFs"), RcTestServer::localFs(server.root())},
         {QStringLiteral("srcRemote"), QStringLiteral("seed.txt")},
         {QStringLiteral("dstFs"), fs},
         {QStringLiteral("dstRemote"), QStringLiteral("seed.txt")}});
    QSignalSpy copied(copy, &RcCall::finished);
    QVERIFY(waitFor([&] { return !copied.isEmpty(); }));

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, fs, QStringLiteral("seed.txt")));

    QCOMPARE(info.hashType(), QStringLiteral("md5"));
    QVERIFY(info.canHash());

    info.fetchChecksum();
    QVERIFY(waitFor([&] { return !info.checksum().isEmpty(); }));
    QCOMPARE(info.checksum().toLatin1(),
             QCryptographicHash::hash(contents, QCryptographicHash::Md5).toHex());
}

// ── Permissions ──────────────────────────────────────────────────────────────

void FileInfoTests::permissionsReadAsSixFourFourAndSevenFiveFive() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("modes"));

    const QString plain = root + QStringLiteral("/plain.txt");
    const QString script = root + QStringLiteral("/script.sh");
    writeFile(plain, QByteArray("read me\n"));
    writeFile(script, QByteArray("#!/bin/sh\necho hi\n"));

    QVERIFY(QFile::setPermissions(plain, QFile::ReadOwner | QFile::WriteOwner |
                                             QFile::ReadGroup | QFile::ReadOther));
    QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                              QFile::ExeOwner | QFile::ReadGroup |
                                              QFile::ExeGroup | QFile::ReadOther |
                                              QFile::ExeOther));

    const QString fs = RcTestServer::localFs(root);
    FileInfo info;
    info.setClient(server.client());

    QVERIFY(inspect(&info, fs, QStringLiteral("plain.txt")));
    QCOMPARE(info.mode(), QStringLiteral("0644"));
    QCOMPARE(info.permissions(), QStringLiteral("-rw-r--r--"));
    // uid and gid are what the local backend reports, and this process owns
    // the file it just wrote.
    QCOMPARE(info.owner(), QString::number(getuid()));

    QVERIFY(inspect(&info, fs, QStringLiteral("script.sh")));
    QCOMPARE(info.mode(), QStringLiteral("0755"));
    QCOMPARE(info.permissions(), QStringLiteral("-rwxr-xr-x"));
}

void FileInfoTests::permissionsAreReadOnlyAndSayWhy() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("readonlymode"));
    writeFile(root + QStringLiteral("/file.txt"), QByteArray("mode is visible\n"));

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, RcTestServer::localFs(root), QStringLiteral("file.txt")));

    // The mode is there to read…
    QCOMPARE(info.mode(), QStringLiteral("0644"));
    // …and there is no way to write it, because this rclone has no endpoint
    // that would. The panel binds `enabled:` to exactly this.
    QVERIFY(!info.permissionsWritable());
    // And it does not leave the user staring at a dead control: it says chmod
    // is what is missing.
    QVERIFY2(info.permissionsReason().contains(QStringLiteral("chmod")),
             qPrintable(info.permissionsReason()));
}

void FileInfoTests::aBackendWithNoPermissionsSaysThatInsteadOfInventingSome() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));

    QFile source(server.root() + QStringLiteral("/objectstore.txt"));
    QVERIFY(source.open(QIODevice::WriteOnly));
    source.write("no posix mode here\n");
    source.close();

    RcCall *copy = server.client()->call(
        QStringLiteral("operations/copyfile"),
        {{QStringLiteral("srcFs"), RcTestServer::localFs(server.root())},
         {QStringLiteral("srcRemote"), QStringLiteral("objectstore.txt")},
         {QStringLiteral("dstFs"), QStringLiteral(":memory:")},
         {QStringLiteral("dstRemote"), QStringLiteral("objectstore.txt")}});
    QSignalSpy copied(copy, &RcCall::finished);
    QVERIFY(waitFor([&] { return !copied.isEmpty(); }));

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, QStringLiteral(":memory:"), QStringLiteral("objectstore.txt")));

    // An object store carries no POSIX mode, so both renderings stay empty
    // rather than showing a plausible-looking 0644 nobody set.
    QVERIFY(info.mode().isEmpty());
    QVERIFY(info.permissions().isEmpty());
    QVERIFY(!info.permissionsWritable());
    // And the reason is this backend's, not the generic one.
    QVERIFY2(info.permissionsReason().contains(QStringLiteral("memory")),
             qPrintable(info.permissionsReason()));
    QVERIFY(!info.permissionsReason().contains(QStringLiteral("chmod")));
}

void FileInfoTests::directoriesReportNoSizeAndOfferNoHash() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("dirs"));
    QDir().mkpath(root + QStringLiteral("/folder"));

    FileInfo info;
    info.setClient(server.client());
    QVERIFY(inspect(&info, RcTestServer::localFs(root), QStringLiteral("folder")));

    QVERIFY(info.isDir());
    QCOMPARE(info.size(), static_cast<qint64>(-1));
    QVERIFY(info.humanSize().isEmpty());
    // A directory has no checksum, so the button has nothing to do.
    QVERIFY(!info.canHash());
    QCOMPARE(info.permissions(), QStringLiteral("drwxr-xr-x"));
}

void FileInfoTests::aFileThatIsNoLongerThereSaysSo() {
    RcTestServer server;
    QVERIFY2(server.start(), qPrintable(server.error()));
    const QString root = server.makeDir(QStringLiteral("gone"));

    FileInfo info;
    info.setClient(server.client());
    QSignalSpy errorSpy(&info, &FileInfo::errorChanged);
    info.inspect(RcTestServer::localFs(root), QStringLiteral("never-existed.txt"));

    QVERIFY(waitFor([&] { return !info.error().isEmpty(); }));
    // rclone answers a missing object with HTTP 200 and {"item": null}; the
    // panel must not read that as a zero-byte file.
    QCOMPARE(info.size(), static_cast<qint64>(-1));
}

QTEST_MAIN(FileInfoTests)
#include "fileinfo_tests.moc"
