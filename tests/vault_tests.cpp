#include <QSignalSpy>
#include <QTest>

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>

#include "bookmarkexport.h"
#include "bookmarks.h"
#include "keychain.h"
#include "vault.h"

// The password-protected export, end to end.
//
// Nothing here is mocked: the bytes are sealed by the same OpenSSL calls the
// app uses, written to a real file, and read back through a second
// BookmarkModel — which is exactly what "export on this machine, import on that
// one" is, minus the two machines.
class VaultTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    void sealAndOpenRoundTripTheBytes();
    void anEmptyPasswordIsRefusedRatherThanProducingAPlainFile();
    void theWrongPasswordOpensNothing();
    void aTamperedPayloadOpensNothing();
    void aWeakenedHeaderOpensNothing();
    void anAbsurdIterationCountIsRejectedPromptly();
    void anOversizedImportIsRefusedBeforeItIsRead();
    void somethingThatIsNotAnExportSaysSo();
    void theSealedFileLeaksNeitherPasswordNorHostname();

    void exportingASelectionCarriesItsPasswords();
    void importingAddsWithoutTouchingWhatIsAlreadyThere();
    void importingWithTheWrongPasswordChangesNothing();

private:
    // Three bookmarks with passwords, in a model of their own.
    struct Fixture {
        BookmarkModel *model;
        Keychain *keychain;
        BookmarkExport *exporter;
        QStringList ids;
    };
    Fixture makeFixture(const QString &storeName);
    // Runs an export and returns true when it reported success.
    bool exportTo(BookmarkExport *exporter, const QStringList &ids, const QString &path,
                  const QString &password, QString *message = nullptr);

    QTemporaryDir m_dir;
};

void VaultTests::initTestCase() {
    QVERIFY(m_dir.isValid());
    // Nothing here may reach the user's real config or their real keyring.
    qputenv("XDG_CONFIG_HOME", m_dir.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);
}

VaultTests::Fixture VaultTests::makeFixture(const QString &storeName) {
    Fixture fixture;
    fixture.model = new BookmarkModel(this);
    fixture.model->setStorePath(m_dir.filePath(storeName));
    fixture.model->load();

    fixture.keychain = new Keychain(this);
    // Never the user's own entries, even on a machine with a live keyring.
    fixture.keychain->setApplication(QStringLiteral("omaport-test"));
    fixture.exporter = new BookmarkExport(fixture.model, fixture.keychain, this);
    return fixture;
}

bool VaultTests::exportTo(BookmarkExport *exporter, const QStringList &ids, const QString &path,
                          const QString &password, QString *message) {
    QSignalSpy spy(exporter, &BookmarkExport::exportFinished);
    exporter->exportBookmarks(ids, path, password);
    // isEmpty() first, and only then wait. BookmarkExport finishes small files
    // synchronously, and QSignalSpy::wait() on a signal that has already landed
    // sits out its whole timeout before returning false -- written the other way
    // round this assertion passed and cost five seconds every time.
    if (spy.isEmpty() && !spy.wait(5000))
        return false;
    const QList<QVariant> arguments = spy.first();
    if (message)
        *message = arguments.at(1).toString();
    return arguments.at(0).toBool();
}

// ── The envelope ─────────────────────────────────────────────────────────────

void VaultTests::sealAndOpenRoundTripTheBytes() {
    const QByteArray plain = QByteArrayLiteral("{\"bookmarks\":[{\"host\":\"example.com\"}]}");

    QString error;
    const QByteArray sealed = vault::seal(plain, QStringLiteral("correct horse"), &error);
    QVERIFY2(!sealed.isEmpty(), qPrintable(error));
    QVERIFY(error.isEmpty());

    // The envelope is readable JSON: its parameters have to survive to the
    // machine that opens it.
    const QJsonObject envelope = QJsonDocument::fromJson(sealed).object();
    const QJsonObject header = envelope.value(QStringLiteral("header")).toObject();
    QCOMPARE(header.value(QStringLiteral("format")).toString(), vault::format());
    QCOMPARE(header.value(QStringLiteral("iterations")).toInt(), vault::iterations());
    QVERIFY(!envelope.value(QStringLiteral("payload")).toString().isEmpty());

    QCOMPARE(vault::open(sealed, QStringLiteral("correct horse"), &error), plain);
    QVERIFY(error.isEmpty());

    // Two seals of the same bytes differ: the salt and nonce are fresh each
    // time, so an eavesdropper cannot tell two exports are the same file.
    QVERIFY(vault::seal(plain, QStringLiteral("correct horse")) != sealed);
}

void VaultTests::anEmptyPasswordIsRefusedRatherThanProducingAPlainFile() {
    QString error;
    QVERIFY(vault::seal(QByteArrayLiteral("secrets"), QString(), &error).isEmpty());
    QVERIFY(!error.isEmpty());
}

void VaultTests::theWrongPasswordOpensNothing() {
    const QByteArray sealed = vault::seal(QByteArrayLiteral("secrets"),
                                          QStringLiteral("right"));
    QVERIFY(!sealed.isEmpty());

    QString error;
    QVERIFY(vault::open(sealed, QStringLiteral("wrong"), &error).isEmpty());
    QVERIFY(!error.isEmpty());
    // The message has to be about the password, not about a damaged file: the
    // user's next move depends on which it is.
    QVERIFY2(error.contains(QStringLiteral("password")), qPrintable(error));
}

void VaultTests::aTamperedPayloadOpensNothing() {
    const QByteArray sealed = vault::seal(QByteArrayLiteral("secrets"),
                                          QStringLiteral("right"));
    QJsonObject envelope = QJsonDocument::fromJson(sealed).object();

    QByteArray payload = QByteArray::fromBase64(
        envelope.value(QStringLiteral("payload")).toString().toLatin1());
    QVERIFY(!payload.isEmpty());
    payload[0] = static_cast<char>(payload.at(0) ^ 0x01); // One flipped bit is enough.
    envelope.insert(QStringLiteral("payload"), QString::fromLatin1(payload.toBase64()));

    QString error;
    QVERIFY(vault::open(QJsonDocument(envelope).toJson(), QStringLiteral("right"), &error)
                .isEmpty());
    QVERIFY(!error.isEmpty());
}

void VaultTests::aWeakenedHeaderOpensNothing() {
    const QByteArray sealed = vault::seal(QByteArrayLiteral("secrets"),
                                          QStringLiteral("right"));
    QJsonObject envelope = QJsonDocument::fromJson(sealed).object();
    QJsonObject header = envelope.value(QStringLiteral("header")).toObject();

    // The attack the AAD exists to stop: hand the file back with a work factor
    // of 1 and hope it is honoured.
    header.insert(QStringLiteral("iterations"), 1);
    envelope.insert(QStringLiteral("header"), header);

    QString error;
    QVERIFY(vault::open(QJsonDocument(envelope).toJson(), QStringLiteral("right"), &error)
                .isEmpty());
    QVERIFY(!error.isEmpty());
}

void VaultTests::anAbsurdIterationCountIsRejectedPromptly() {
    const QByteArray sealed = vault::seal(QByteArrayLiteral("secrets"),
                                          QStringLiteral("right"));
    QJsonObject envelope = QJsonDocument::fromJson(sealed).object();
    QJsonObject header = envelope.value(QStringLiteral("header")).toObject();

    // The header is the AEAD's additional data, so this cannot weaken the file
    // — but the tag can only be checked *after* the key is derived, so the work
    // happens on trust. At the measured rate this is twelve minutes of CPU that
    // twenty bytes of JSON asked for, and nothing can cancel it.
    //
    // Anything larger than an int is not representable by QJsonValue::toInt()
    // and comes back as 0, which the existing lower bound already catches, so
    // max int32 is genuinely the worst a header can express.
    header.insert(QStringLiteral("iterations"), 2147483647);
    envelope.insert(QStringLiteral("header"), header);
    const QByteArray hostile = QJsonDocument(envelope).toJson();

    QString error;
    QElapsedTimer timer;
    timer.start();
    const QByteArray opened = vault::open(hostile, QStringLiteral("right"), &error);
    const qint64 elapsed = timer.elapsed();

    QVERIFY(opened.isEmpty());
    // The timing is the assertion that matters. Without the ceiling this fails
    // too — eventually — so a test that only checked the failure would pass
    // with the bug wide open.
    QVERIFY2(elapsed < 1000,
             qPrintable(QStringLiteral("rejected only after %1 ms").arg(elapsed)));
    // An out-of-range work factor is a damaged header like any other, and says
    // so in the same words rather than describing what was wrong with it.
    QCOMPARE(error, QStringLiteral("That export is damaged and cannot be opened."));

    // The ceiling must not have been tightened into refusing real files: what
    // seal() writes still opens, at the count it writes.
    QCOMPARE(QJsonDocument::fromJson(sealed)
                 .object()
                 .value(QStringLiteral("header"))
                 .toObject()
                 .value(QStringLiteral("iterations"))
                 .toInt(),
             vault::iterations());
    QCOMPARE(vault::open(sealed, QStringLiteral("right")), QByteArrayLiteral("secrets"));
}

void VaultTests::anOversizedImportIsRefusedBeforeItIsRead() {
    Fixture target = makeFixture(QStringLiteral("oversized-target.json"));
    QCOMPARE(target.model->count(), 0);

    // Past the cap by a margin, and never read: what is in it does not matter,
    // which is the point of checking the size first.
    const QString path = m_dir.filePath(QStringLiteral("huge.omaport"));
    QFile huge(path);
    QVERIFY(huge.open(QIODevice::WriteOnly));
    QVERIFY(huge.resize(qint64{9} * 1024 * 1024));
    huge.close();

    QSignalSpy spy(target.exporter, &BookmarkExport::importFinished);
    target.exporter->importFile(path, QStringLiteral("any password"));
    QVERIFY(!spy.isEmpty() || spy.wait(5000));
    QCOMPARE(spy.first().at(0).toBool(), false);
    // This refusal names its limit: a legitimate file reaching it would be our
    // bug, not the user's mistake.
    QVERIFY2(spy.first().at(1).toString().contains(QStringLiteral("8 MB")),
             qPrintable(spy.first().at(1).toString()));
    QCOMPARE(target.model->count(), 0);

    // A character device reports size() as 0 and then hands over bytes for as
    // long as anyone keeps asking, so the cap has to be enforced by the read
    // itself. Should this regress, the symptom here is a hang rather than a
    // failure — which is exactly what the bounded read exists to prevent.
    if (QFileInfo::exists(QStringLiteral("/dev/zero"))) {
        QSignalSpy endless(target.exporter, &BookmarkExport::importFinished);
        target.exporter->importFile(QStringLiteral("/dev/zero"), QStringLiteral("any"));
        QVERIFY(!endless.isEmpty() || endless.wait(5000));
        QCOMPARE(endless.first().at(0).toBool(), false);
        QCOMPARE(target.model->count(), 0);
    }

    // And a file of an ordinary size still imports, so the cap cannot have been
    // set somewhere that catches real exports.
    Fixture source = makeFixture(QStringLiteral("oversized-source.json"));
    Bookmark bookmark;
    bookmark.nickname = QStringLiteral("Ordinary");
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = QStringLiteral("ordinary.example.com");
    const QUuid id = source.model->put(bookmark);
    const QString small = m_dir.filePath(QStringLiteral("small.omaport"));
    QVERIFY(exportTo(source.exporter, {id.toString(QUuid::WithoutBraces)}, small,
                     QStringLiteral("a password")));
    QVERIFY(QFileInfo(small).size() < qint64{8} * 1024 * 1024);

    QSignalSpy ok(target.exporter, &BookmarkExport::importFinished);
    target.exporter->importFile(small, QStringLiteral("a password"));
    QVERIFY(!ok.isEmpty() || ok.wait(5000));
    QVERIFY2(ok.first().at(0).toBool(), qPrintable(ok.first().at(1).toString()));
    QCOMPARE(target.model->count(), 1);
}

void VaultTests::somethingThatIsNotAnExportSaysSo() {
    QString error;
    QVERIFY(vault::open(QByteArrayLiteral("not json at all"), QStringLiteral("x"), &error)
                .isEmpty());
    QVERIFY2(error.contains(QStringLiteral("not an Omaport export")), qPrintable(error));

    error.clear();
    QVERIFY(vault::open(QByteArrayLiteral("{\"header\":{\"format\":\"something-else\"}}"),
                        QStringLiteral("x"), &error)
                .isEmpty());
    QVERIFY(!error.isEmpty());
}

void VaultTests::theSealedFileLeaksNeitherPasswordNorHostname() {
    const QByteArray plain =
        QByteArrayLiteral("{\"host\":\"vault.example.com\",\"secret\":\"hunter2\"}");
    const QByteArray sealed = vault::seal(plain, QStringLiteral("a passphrase"));
    QVERIFY(!sealed.isEmpty());

    QVERIFY(!sealed.contains(QByteArrayLiteral("vault.example.com")));
    QVERIFY(!sealed.contains(QByteArrayLiteral("hunter2")));
    QVERIFY(!sealed.contains(QByteArrayLiteral("a passphrase")));
    // Not even base64-encoded, which is the mistake an envelope invites.
    QVERIFY(!sealed.contains(plain.toBase64()));
}

// ── Bookmarks in and out ─────────────────────────────────────────────────────

void VaultTests::exportingASelectionCarriesItsPasswords() {
    Fixture source = makeFixture(QStringLiteral("source.json"));

    const QStringList names = {QStringLiteral("Alpha"), QStringLiteral("Beta"),
                               QStringLiteral("Gamma")};
    QStringList ids;
    for (int i = 0; i < names.size(); ++i) {
        Bookmark bookmark;
        bookmark.nickname = names.at(i);
        bookmark.type = QStringLiteral("sftp");
        bookmark.host = QStringLiteral("%1.example.com").arg(names.at(i).toLower());
        bookmark.port = 2200 + i;
        bookmark.user = QStringLiteral("me");
        bookmark.path = QStringLiteral("/srv/www");
        const QUuid id = source.model->put(bookmark);
        ids.append(id.toString(QUuid::WithoutBraces));
        source.keychain->store(id, QStringLiteral("omaport: %1").arg(names.at(i)),
                               QStringLiteral("secret-%1").arg(names.at(i).toLower()));
    }
    QCOMPARE(source.model->count(), 3);

    // Two of the three — the "one or two or all" the picker offers.
    const QString path = m_dir.filePath(QStringLiteral("two.omaport"));
    QString message;
    QVERIFY2(exportTo(source.exporter, {ids.at(0), ids.at(2)}, path,
                      QStringLiteral("file password"), &message),
             qPrintable(message));

    QFileInfo info(path);
    QVERIFY(info.exists());
    // It holds passwords: nobody else on the machine gets to read it.
    QCOMPARE(info.permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray sealed = file.readAll();
    file.close();

    // Nothing about the bookmarks is legible without the password.
    QVERIFY(!sealed.contains(QByteArrayLiteral("alpha.example.com")));
    QVERIFY(!sealed.contains(QByteArrayLiteral("secret-alpha")));

    QString error;
    const QByteArray plain = vault::open(sealed, QStringLiteral("file password"), &error);
    QVERIFY2(!plain.isEmpty(), qPrintable(error));

    const QJsonArray exported =
        QJsonDocument::fromJson(plain).object().value(QStringLiteral("bookmarks")).toArray();
    QCOMPARE(exported.size(), 2);
    QCOMPARE(exported.at(0).toObject().value(QStringLiteral("nickname")).toString(),
             QStringLiteral("Alpha"));
    QCOMPARE(exported.at(0).toObject().value(QStringLiteral("secret")).toString(),
             QStringLiteral("secret-alpha"));
    // Beta was not ticked, so Beta is not in the file.
    QCOMPARE(exported.at(1).toObject().value(QStringLiteral("nickname")).toString(),
             QStringLiteral("Gamma"));
}

void VaultTests::importingAddsWithoutTouchingWhatIsAlreadyThere() {
    Fixture source = makeFixture(QStringLiteral("import-source.json"));

    Bookmark bookmark;
    bookmark.nickname = QStringLiteral("Backup server");
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = QStringLiteral("backup.example.com");
    bookmark.port = 2222;
    bookmark.user = QStringLiteral("ludo");
    bookmark.path = QStringLiteral("/srv/backups");
    bookmark.comment = QStringLiteral("nightly");
    bookmark.options.insert(QStringLiteral("region"), QStringLiteral("eu-west-1"));
    const QUuid sourceId = source.model->put(bookmark);
    source.keychain->store(sourceId, QStringLiteral("omaport: Backup server"),
                           QStringLiteral("s3cr3t"));

    const QString path = m_dir.filePath(QStringLiteral("one.omaport"));
    QString message;
    QVERIFY2(exportTo(source.exporter, {sourceId.toString(QUuid::WithoutBraces)}, path,
                      QStringLiteral("shared password"), &message),
             qPrintable(message));

    // The other machine: its own store, with a bookmark of its own already in
    // it that the import must leave alone.
    Fixture target = makeFixture(QStringLiteral("import-target.json"));
    Bookmark existing;
    existing.nickname = QStringLiteral("Mine");
    existing.type = QStringLiteral("sftp");
    existing.host = QStringLiteral("mine.example.com");
    const QUuid existingId = target.model->put(existing);
    QCOMPARE(target.model->count(), 1);

    QSignalSpy spy(target.exporter, &BookmarkExport::importFinished);
    target.exporter->importFile(path, QStringLiteral("shared password"));
    QVERIFY(!spy.isEmpty() || spy.wait(5000));
    QVERIFY2(spy.first().at(0).toBool(), qPrintable(spy.first().at(1).toString()));
    QCOMPARE(spy.first().at(2).toInt(), 1);

    QCOMPARE(target.model->count(), 2);
    // What was already there is untouched, id and all.
    QVERIFY(target.model->byId(existingId).isValid());

    Bookmark imported;
    for (const Bookmark &candidate : target.model->all())
        if (candidate.nickname == QStringLiteral("Backup server"))
            imported = candidate;
    QVERIFY(imported.isValid());
    QCOMPARE(imported.host, QStringLiteral("backup.example.com"));
    QCOMPARE(imported.port, 2222);
    QCOMPARE(imported.user, QStringLiteral("ludo"));
    QCOMPARE(imported.path, QStringLiteral("/srv/backups"));
    QCOMPARE(imported.comment, QStringLiteral("nightly"));
    QCOMPARE(imported.options.value(QStringLiteral("region")), QStringLiteral("eu-west-1"));
    // A fresh id, so the password it carries is filed under something nothing
    // else is using.
    QVERIFY(imported.id != sourceId);

    // And the password made the trip: the keyring the import wrote into answers
    // for the new id.
    QSignalSpy found(target.keychain, &Keychain::found);
    target.keychain->lookup(imported.id);
    QVERIFY(found.wait(5000));
    QCOMPARE(found.first().at(1).toString(), QStringLiteral("s3cr3t"));

    // The store on disk holds the import too — it is not just in memory.
    BookmarkModel reloaded;
    reloaded.setStorePath(m_dir.filePath(QStringLiteral("import-target.json")));
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.count(), 2);
}

void VaultTests::importingWithTheWrongPasswordChangesNothing() {
    Fixture source = makeFixture(QStringLiteral("wrong-source.json"));
    Bookmark bookmark;
    bookmark.nickname = QStringLiteral("Somewhere");
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = QStringLiteral("somewhere.example.com");
    const QUuid id = source.model->put(bookmark);

    const QString path = m_dir.filePath(QStringLiteral("wrong.omaport"));
    QVERIFY(exportTo(source.exporter, {id.toString(QUuid::WithoutBraces)}, path,
                     QStringLiteral("the password")));

    Fixture target = makeFixture(QStringLiteral("wrong-target.json"));
    QCOMPARE(target.model->count(), 0);

    QSignalSpy spy(target.exporter, &BookmarkExport::importFinished);
    target.exporter->importFile(path, QStringLiteral("not the password"));
    QVERIFY(!spy.isEmpty() || spy.wait(5000));
    QCOMPARE(spy.first().at(0).toBool(), false);
    QVERIFY(!spy.first().at(1).toString().isEmpty());
    // Nothing half-imported: a rejected file adds no bookmarks at all.
    QCOMPARE(target.model->count(), 0);
}

QTEST_MAIN(VaultTests)
#include "vault_tests.moc"
