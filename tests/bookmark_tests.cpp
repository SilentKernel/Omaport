#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <unistd.h>

#include "bookmarks.h"
#include "keychain.h"
#include "protocols.h"
#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"

namespace {

// The outcome of one rc call, resolved by spinning the event loop — the same
// shape rcclient_tests.cpp uses, for the same reason: straight lines read
// better than nested lambdas, and every wait is bounded.
struct CallResult {
    bool settled = false;
    bool ok = false;
    QJsonObject result;
    RcError error;
};

bool await(RcCall *call, CallResult *out, int timeoutMs = 15000) {
    QObject::connect(call, &RcCall::finished, [out](const QJsonObject &result) {
        out->settled = true;
        out->ok = true;
        out->result = result;
    });
    QObject::connect(call, &RcCall::failed, [out](const RcError &error) {
        out->settled = true;
        out->ok = false;
        out->error = error;
    });

    QElapsedTimer clock;
    clock.start();
    while (!out->settled && clock.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return out->settled;
}

bool listContains(const QJsonObject &listing, const QString &name) {
    const QJsonArray entries = listing.value(QStringLiteral("list")).toArray();
    for (const auto &value : entries) {
        if (value.toObject().value(QStringLiteral("Name")).toString() == name)
            return true;
    }
    return false;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(contents) == contents.size();
}

// A port nothing is listening on, taken by binding and letting go — the same
// trick rcdaemon uses to pick the daemon's own port.
quint16 freePort() {
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return 0;
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

// Waits until something answers on `port`, so the test never races the server.
bool waitForPort(quint16 port, int timeoutMs = 10000) {
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeoutMs) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (socket.waitForConnected(200))
            return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return false;
}

Bookmark sftpBookmark() {
    Bookmark bookmark;
    bookmark.id = QUuid::createUuid();
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = QStringLiteral("example.com");
    bookmark.port = 2222;
    bookmark.user = QStringLiteral("me");
    bookmark.path = QStringLiteral("/srv/www");
    return bookmark;
}

} // namespace

// Bookmarks, connection strings and the store. The escaping tests are not
// string comparisons dressed up as proof: they hand the generated string to a
// real `rclone rcd` and check the file comes back.
class BookmarkTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void roundTripPreservesEveryField();
    void theStoreNeverHoldsASecret();
    void connectionStringsMatchExactly();
    void theSftpAuthModeDecidesWhatTheStringCarries();
    void optionalFieldsAreOmittedEntirely();
    void unconnectableProtocolsProduceNothing();
    void escapedValuesAreAcceptedByRclone_data();
    void escapedValuesAreAcceptedByRclone();
    void aUrlBecomesAnAdHocBookmark_data();
    void aUrlBecomesAnAdHocBookmark();
    void aUrlPasswordNeverReachesTheNameOnScreen();
    void aCorruptStoreLoadsEmptyAndSurvives();
    void aFailedWriteLeavesThePreviousFileIntact();
    void theConnectorObscuresThePassword();
    void aLiveBookmarkConnectsWithItsKeyringPassword();

private:
    RcTestServer m_server;
    bool m_serverUp = false;
};

void BookmarkTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        return;
    m_serverUp = m_server.start();
    if (!m_serverUp)
        qWarning("rclone daemon did not start: %s", qPrintable(m_server.error()));
}

void BookmarkTests::roundTripPreservesEveryField() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Bookmark bookmark = sftpBookmark();
    bookmark.nickname = QStringLiteral("Backup box");
    bookmark.comment = QStringLiteral("the one in the cupboard");
    bookmark.lastUsed = QDateTime::fromString(QStringLiteral("2026-08-24T10:11:12Z"),
                                              Qt::ISODate);
    bookmark.options.insert(QStringLiteral("region"), QStringLiteral("eu-west-3"));
    bookmark.options.insert(QStringLiteral("endpoint"),
                            QStringLiteral("https://s3.example.com"));

    {
        BookmarkModel model;
        model.setStorePath(dir.filePath(QStringLiteral("bookmarks.json")));
        QCOMPARE(model.put(bookmark), bookmark.id);
        QCOMPARE(model.count(), 1);
        QVERIFY2(model.error().isEmpty(), qPrintable(model.error()));
    }

    BookmarkModel reloaded;
    reloaded.setStorePath(dir.filePath(QStringLiteral("bookmarks.json")));
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.count(), 1);

    const Bookmark got = reloaded.byId(bookmark.id);
    QCOMPARE(got.id, bookmark.id);
    QCOMPARE(got.nickname, bookmark.nickname);
    QCOMPARE(got.type, bookmark.type);
    QCOMPARE(got.host, bookmark.host);
    QCOMPARE(got.port, bookmark.port);
    QCOMPARE(got.user, bookmark.user);
    QCOMPARE(got.path, bookmark.path);
    QCOMPARE(got.comment, bookmark.comment);
    QCOMPARE(got.lastUsed.toUTC(), bookmark.lastUsed.toUTC());
    QCOMPARE(got.options, bookmark.options);
}

void BookmarkTests::theStoreNeverHoldsASecret() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("bookmarks.json"));
    const QByteArray secret = "hunter2-do-not-write-me";

    Bookmark bookmark = sftpBookmark();
    bookmark.nickname = QStringLiteral("Secret holder");

    BookmarkModel model;
    model.setStorePath(path);
    model.put(bookmark);

    // The connection string carries the secret; the file must not, and there
    // is no code path that could put it there.
    const QString fs = bookmarks::connectionString(bookmark, QString::fromUtf8(secret));
    QVERIFY(fs.contains(QString::fromUtf8(secret)));

    const QByteArray written = readFile(path);
    QVERIFY(!written.isEmpty());
    QVERIFY2(!written.contains(secret), "the bookmarks file contains the password");
    QVERIFY(!written.contains("pass"));

    // Not a secret, but it is a map of where the user's data lives: nobody
    // else on the machine needs to read it.
    const QFile::Permissions permissions = QFile::permissions(path);
    QVERIFY(permissions.testFlag(QFile::ReadOwner));
    QVERIFY(!permissions.testFlag(QFile::ReadGroup));
    QVERIFY(!permissions.testFlag(QFile::ReadOther));
}

void BookmarkTests::connectionStringsMatchExactly() {
    const Bookmark sftp = sftpBookmark();
    QCOMPARE(bookmarks::connectionString(sftp, QStringLiteral("OBSCURED")),
             QStringLiteral(":sftp,host=example.com,port=2222,user=me,pass=OBSCURED:"
                            "/srv/www"));

    Bookmark s3;
    s3.id = QUuid::createUuid();
    s3.type = QStringLiteral("s3");
    s3.user = QStringLiteral("AKIAEXAMPLE");
    s3.path = QStringLiteral("bucket/backups");
    s3.options.insert(QStringLiteral("region"), QStringLiteral("eu-west-3"));
    // An S3 secret key is *not* obscured — rclone stores it verbatim.
    QVERIFY(!protocols::byId(QStringLiteral("s3")).obscurePass);
    QCOMPARE(bookmarks::connectionString(s3, QStringLiteral("SECRETKEY")),
             QStringLiteral(":s3,access_key_id=AKIAEXAMPLE,secret_access_key=SECRETKEY,"
                            "region=eu-west-3:bucket/backups"));

    // WebDAV addresses a URL, which always contains a colon, so it always has
    // to come back quoted. Nextcloud adds its vendor option on top.
    Bookmark nextcloud;
    nextcloud.id = QUuid::createUuid();
    nextcloud.type = QStringLiteral("nextcloud");
    nextcloud.host = QStringLiteral("https://cloud.example.com/remote.php/dav/files/me");
    nextcloud.user = QStringLiteral("me");
    nextcloud.path = QStringLiteral("Documents");
    QCOMPARE(bookmarks::connectionString(nextcloud, QStringLiteral("OBSCURED")),
             QStringLiteral(":webdav,url=\"https://cloud.example.com/remote.php/dav/"
                            "files/me\",user=me,pass=OBSCURED,vendor=nextcloud:Documents"));
}

// SFTP's three ways in, as rclone reads them: it contacts an ssh-agent only
// when the remote names none of pass, key_file, key_pem or ask_password, so
// what is *absent* from the string is the whole meaning of Agent.
void BookmarkTests::theSftpAuthModeDecidesWhatTheStringCarries() {
    Bookmark bookmark = sftpBookmark();
    bookmark.options.insert(QStringLiteral("key_file"),
                            QStringLiteral("~/.ssh/id_ed25519"));

    bookmark.auth = Bookmark::KeyFile;
    const QString keyed = bookmarks::connectionString(bookmark, QStringLiteral("OBSCURED"));
    QCOMPARE(keyed, QStringLiteral(":sftp,host=example.com,port=2222,user=me,"
                                   "key_file=~/.ssh/id_ed25519:/srv/www"));
    QVERIFY(!keyed.contains(QStringLiteral("pass=")));

    bookmark.auth = Bookmark::Agent;
    const QString agent = bookmarks::connectionString(bookmark, QStringLiteral("OBSCURED"));
    QCOMPARE(agent, QStringLiteral(":sftp,host=example.com,port=2222,user=me:/srv/www"));
    QVERIFY(!agent.contains(QStringLiteral("pass=")));
    // A key file left over from a previous choice must not travel: naming one
    // is exactly what stops rclone asking the agent.
    QVERIFY(!agent.contains(QStringLiteral("key_file")));
    // And no key_use_agent either — rclone needs no telling.
    QVERIFY(!agent.contains(QStringLiteral("key_use_agent")));

    bookmark.auth = Bookmark::Password;
    const QString password = bookmarks::connectionString(bookmark, QStringLiteral("OBSCURED"));
    QVERIFY(password.contains(QStringLiteral("pass=OBSCURED")));
    QVERIFY(!password.contains(QStringLiteral("key_file")));

    // Absent from the store means Default, which is what every bookmark
    // written before the selector existed says: the backend's ordinary way.
    Bookmark saved = Bookmark::fromJson(bookmark.toJson());
    QCOMPARE(saved.auth, Bookmark::Password);
    saved.auth = Bookmark::Agent;
    QCOMPARE(Bookmark::fromJson(saved.toJson()).auth, Bookmark::Agent);
    QCOMPARE(Bookmark::fromVariantMap(saved.toVariantMap()).auth, Bookmark::Agent);

    QJsonObject old = saved.toJson();
    old.remove(QStringLiteral("auth"));
    QCOMPARE(Bookmark::fromJson(old).auth, Bookmark::Default);
    QVERIFY(bookmarks::connectionString(Bookmark::fromJson(old), QStringLiteral("OBSCURED"))
                .contains(QStringLiteral("pass=OBSCURED")));
}

void BookmarkTests::optionalFieldsAreOmittedEntirely() {
    Bookmark bookmark;
    bookmark.id = QUuid::createUuid();
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = QStringLiteral("example.com");
    // No user, no password, and the backend's own default port.
    bookmark.port = 22;

    const QString fs = bookmarks::connectionString(bookmark);
    QCOMPARE(fs, QStringLiteral(":sftp,host=example.com:"));
    QVERIFY(!fs.contains(QStringLiteral("user=")));
    QVERIFY(!fs.contains(QStringLiteral("pass=")));
    QVERIFY(!fs.contains(QStringLiteral("port=")));

    // An override path wins over the bookmark's own.
    QCOMPARE(bookmarks::connectionString(bookmark, QString(), QStringLiteral("/tmp")),
             QStringLiteral(":sftp,host=example.com:/tmp"));
}

void BookmarkTests::unconnectableProtocolsProduceNothing() {
    Bookmark drive;
    drive.id = QUuid::createUuid();
    drive.type = QStringLiteral("drive");
    // Listed in the catalogue, deliberately not connectable yet, and it says
    // so rather than emitting a string that would fail confusingly.
    QVERIFY(protocols::byId(QStringLiteral("drive")).isValid());
    QVERIFY(!protocols::byId(QStringLiteral("drive")).isConnectable());
    QVERIFY(!protocols::byId(QStringLiteral("drive")).note.isEmpty());
    QVERIFY(bookmarks::connectionString(drive).isEmpty());

    Bookmark unknown;
    unknown.id = QUuid::createUuid();
    unknown.type = QStringLiteral("no-such-backend");
    QVERIFY(bookmarks::connectionString(unknown).isEmpty());
}

void BookmarkTests::escapedValuesAreAcceptedByRclone_data() {
    QTest::addColumn<QString>("marker");

    // Every character rclone's connection-string parser treats specially, one
    // test row each, exactly as the phase plan demands.
    QTest::newRow("comma") << QStringLiteral("a,b");
    QTest::newRow("space") << QStringLiteral("a b");
    QTest::newRow("colon") << QStringLiteral("a:b");
    QTest::newRow("quote") << QStringLiteral("a\"b");
    QTest::newRow("backslash") << QStringLiteral("a\\b");
    QTest::newRow("all-at-once") << QStringLiteral("a,b c:d\"e\\f");
}

void BookmarkTests::escapedValuesAreAcceptedByRclone() {
    if (!m_serverUp)
        QSKIP("rclone is not installed, or its daemon did not start");

    QFETCH(QString, marker);

    // The character under test appears twice: in an option value, where it
    // must be quoted, and in the remote path, which rclone reads verbatim.
    const QString directory = m_server.makeDir(QStringLiteral("dir-") + marker);
    QVERIFY(QDir(directory).exists());
    QVERIFY(writeFile(directory + QStringLiteral("/hello.txt"), "hi"));

    Bookmark bookmark;
    bookmark.id = QUuid::createUuid();
    bookmark.type = QStringLiteral("local");
    bookmark.path = directory;
    bookmark.options.insert(QStringLiteral("description"), marker);

    const QString fs = bookmarks::connectionString(bookmark);
    QVERIFY2(fs.endsWith(QLatin1Char(':') + directory), qPrintable(fs));

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("operations/list"),
                                          {{QStringLiteral("fs"), fs},
                                           {QStringLiteral("remote"), QString()}}),
                  &call));
    QVERIFY2(call.ok, qPrintable(call.error.message + QStringLiteral(" — fs was ") + fs));
    QVERIFY2(listContains(call.result, QStringLiteral("hello.txt")), qPrintable(fs));
}

void BookmarkTests::aUrlBecomesAnAdHocBookmark_data() {
    QTest::addColumn<QString>("url");
    QTest::addColumn<QString>("type");
    QTest::addColumn<QString>("host");
    QTest::addColumn<int>("port");
    QTest::addColumn<QString>("user");
    QTest::addColumn<QString>("path");
    QTest::addColumn<QString>("secret");

    QTest::newRow("sftp with everything")
        << QStringLiteral("sftp://me@example.com:2222/srv/www") << QStringLiteral("sftp")
        << QStringLiteral("example.com") << 2222 << QStringLiteral("me")
        << QStringLiteral("/srv/www") << QString();
    // No port means the protocol's own default, which connectionString()
    // already knows; the bookmark simply does not pin one.
    QTest::newRow("sftp without a port")
        << QStringLiteral("sftp://me@example.com/srv") << QStringLiteral("sftp")
        << QStringLiteral("example.com") << 0 << QStringLiteral("me")
        << QStringLiteral("/srv") << QString();
    QTest::newRow("ftp without a user")
        << QStringLiteral("ftp://ftp.example.com/pub") << QStringLiteral("ftp")
        << QStringLiteral("ftp.example.com") << 0 << QString() << QStringLiteral("/pub")
        << QString();
    QTest::newRow("ftps")
        << QStringLiteral("ftps://me@example.com/") << QStringLiteral("ftps")
        << QStringLiteral("example.com") << 0 << QStringLiteral("me")
        << QStringLiteral("/") << QString();
    QTest::newRow("smb")
        << QStringLiteral("smb://me@nas.local/share") << QStringLiteral("smb")
        << QStringLiteral("nas.local") << 0 << QStringLiteral("me")
        << QStringLiteral("/share") << QString();
    // WebDAV addresses a server URL rather than a host and a path: there is no
    // way to tell where the server ends and the folder begins.
    QTest::newRow("webdav is a url")
        << QStringLiteral("webdav://me@dav.example.com/remote.php/dav")
        << QStringLiteral("webdav")
        << QStringLiteral("https://dav.example.com/remote.php/dav") << 0
        << QStringLiteral("me") << QString() << QString();
    QTest::newRow("dav is plain http")
        << QStringLiteral("dav://dav.example.com/files") << QStringLiteral("webdav")
        << QStringLiteral("http://dav.example.com/files") << 0 << QString() << QString()
        << QString();
    // A password in a URL is percent-encoded, and comes back decoded — and
    // separately from the bookmark, which never holds one.
    QTest::newRow("percent-encoded password")
        << QStringLiteral("sftp://me:p%40ss%3Aword@example.com/srv") << QStringLiteral("sftp")
        << QStringLiteral("example.com") << 0 << QStringLiteral("me")
        << QStringLiteral("/srv") << QStringLiteral("p@ss:word");
}

void BookmarkTests::aUrlBecomesAnAdHocBookmark() {
    QFETCH(QString, url);
    QFETCH(QString, type);
    QFETCH(QString, host);
    QFETCH(int, port);
    QFETCH(QString, user);
    QFETCH(QString, path);
    QFETCH(QString, secret);

    QString parsedSecret;
    const Bookmark bookmark = bookmarks::fromUrl(QUrl(url), &parsedSecret);
    // Ad hoc: no id, so isValid() is false by design and nothing can mistake
    // it for a saved bookmark. A type and a host are what make it connectable.
    QVERIFY(bookmark.id.isNull());
    QVERIFY(!bookmark.type.isEmpty());
    QCOMPARE(bookmark.type, type);
    QCOMPARE(bookmark.host, host);
    QCOMPARE(bookmark.port, port);
    QCOMPARE(bookmark.user, user);
    QCOMPARE(bookmark.path, path);
    QCOMPARE(parsedSecret, secret);

    // And the whole point: it produces a connection string rclone accepts.
    const QString fs = bookmarks::connectionString(bookmark, parsedSecret);
    QVERIFY(!fs.isEmpty());
    QVERIFY(fs.startsWith(QLatin1Char(':')));
}

void BookmarkTests::aUrlPasswordNeverReachesTheNameOnScreen() {
    const QUrl url(QStringLiteral("sftp://me:hunter2@example.com:2222/srv/www"));
    QString secret;
    const Bookmark bookmark = bookmarks::fromUrl(url, &secret);
    QCOMPARE(secret, QStringLiteral("hunter2"));

    // The window title comes from here, not from the connection string, which
    // carries pass=… . A title bar is the last place a password should appear.
    const QString name = bookmarks::displayNameForUrl(url);
    QCOMPARE(name, QStringLiteral("me@example.com:2222/srv/www"));
    QVERIFY(!name.contains(QStringLiteral("hunter2")));
    QVERIFY(bookmarks::connectionString(bookmark, secret).contains(QStringLiteral("pass=")));

    // Schemes we cannot serve are refused rather than guessed at.
    for (const QString &bogus : {QStringLiteral("https://example.com/x"),
                                 QStringLiteral("mailto:me@example.com"),
                                 QStringLiteral("sftp://"), QStringLiteral("nonsense")}) {
        QVERIFY2(bookmarks::fromUrl(QUrl(bogus)).type.isEmpty(), qPrintable(bogus));
    }
}

void BookmarkTests::aCorruptStoreLoadsEmptyAndSurvives() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("bookmarks.json"));

    const QByteArray truncated = "{\"version\": 1, \"bookmarks\": [{\"nickname\": \"half";
    QVERIFY(writeFile(path, truncated));

    BookmarkModel model;
    model.setStorePath(path);
    QSignalSpy errorSpy(&model, &BookmarkModel::errorChanged);

    QVERIFY(!model.load());
    QCOMPARE(model.count(), 0);
    QCOMPARE(errorSpy.count(), 1);
    QVERIFY(model.loadFailed());
    QVERIFY(!model.error().isEmpty());

    // The file is the user's. We could not read it, which is no reason at all
    // to overwrite or delete it.
    QCOMPARE(readFile(path), truncated);

    // And saving stays latched off, so the damaged file cannot be clobbered by
    // some later, unrelated edit.
    QVERIFY(!model.persist());
    QCOMPARE(readFile(path), truncated);

    // Once the file is readable again, everything unlatches.
    QVERIFY(writeFile(path, "{\"version\": 1, \"bookmarks\": []}"));
    QVERIFY(model.load());
    QVERIFY(!model.loadFailed());
    QVERIFY(model.error().isEmpty());
    QVERIFY(model.persist());
}

void BookmarkTests::aFailedWriteLeavesThePreviousFileIntact() {
    if (geteuid() == 0)
        QSKIP("running as root: an unwritable directory would not stay unwritable");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString home = dir.filePath(QStringLiteral("config"));
    QVERIFY(QDir().mkpath(home));
    const QString path = home + QStringLiteral("/bookmarks.json");

    BookmarkModel model;
    model.setStorePath(path);
    Bookmark first = sftpBookmark();
    first.nickname = QStringLiteral("The one that must survive");
    model.put(first);

    const QByteArray before = readFile(path);
    QVERIFY(!before.isEmpty());
    QVERIFY(before.contains("The one that must survive"));

    // Read-only directory: the temp file cannot be created, so the rename
    // never happens and the previous file is all there is.
    QVERIFY(QFile::setPermissions(home, QFile::ReadOwner | QFile::ExeOwner));

    Bookmark second = sftpBookmark();
    second.nickname = QStringLiteral("Never written");
    QVERIFY(!model.persist() || readFile(path) == before);
    model.put(second);

    QCOMPARE(readFile(path), before);
    QVERIFY(!model.error().isEmpty());
    QVERIFY(!QFile::exists(path + QStringLiteral(".tmp")));

    QVERIFY(QFile::setPermissions(home, QFile::ReadOwner | QFile::WriteOwner
                                            | QFile::ExeOwner));
}

void BookmarkTests::theConnectorObscuresThePassword() {
    if (!m_serverUp)
        QSKIP("rclone is not installed, or its daemon did not start");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    BookmarkModel model;
    model.setStorePath(dir.filePath(QStringLiteral("bookmarks.json")));

    Bookmark bookmark;
    bookmark.id = QUuid::createUuid();
    bookmark.type = QStringLiteral("sftp");
    // Unreachable on purpose, and fast about it: what is under test is
    // whether rclone accepts the password, not whether it can log in.
    bookmark.host = QStringLiteral("127.0.0.1");
    bookmark.port = 1;
    bookmark.user = QStringLiteral("me");
    model.put(bookmark);

    // No keychain: the secret comes straight from the caller, exactly as the
    // Connect button in an unsaved dialog hands it over.
    Connector connector(&model, nullptr, m_server.daemon());

    QSignalSpy resolvedSpy(&connector, &Connector::resolved);
    QSignalSpy failedSpy(&connector, &Connector::failed);

    const QString plaintext = QStringLiteral("s3cr3t p@ss,word");
    connector.resolveWith(bookmark, plaintext, QStringLiteral("/"));
    QVERIFY(resolvedSpy.wait(15000));
    QVERIFY2(failedSpy.isEmpty(),
             qPrintable(failedSpy.isEmpty() ? QString()
                                            : failedSpy.first().at(1).toString()));

    const QString fs = resolvedSpy.first().at(1).toString();
    QVERIFY2(!fs.contains(plaintext), "the plaintext password reached the connection "
                                      "string");
    QVERIFY(fs.startsWith(QStringLiteral(":sftp,host=127.0.0.1,port=1,user=me,pass=")));

    // The decisive check: rclone rejects a password it cannot reveal with
    // "input too short when revealing password". Getting past that to a dial
    // error is proof the obscured value is genuinely obscured.
    //
    // The dial is meant to fail, so rclone's default ten low-level retries are
    // ten backoffs spent proving nothing: they cost eleven seconds here and
    // change no part of the error. _config scopes the override to this call.
    CallResult call;
    QVERIFY(await(m_server.client()->call(
                      QStringLiteral("operations/list"),
                      {{QStringLiteral("fs"), fs},
                       {QStringLiteral("remote"), QString()},
                       {QStringLiteral("_config"),
                        QJsonObject{{QStringLiteral("LowLevelRetries"), 1}}}}),
                  &call));
    QVERIFY(!call.ok);
    QVERIFY2(!call.error.message.contains(QStringLiteral("revealing password")),
             qPrintable(call.error.message));
    QVERIFY2(call.error.message.contains(QStringLiteral("connect")),
             qPrintable(call.error.message));

    // Obscuring is cached for the session, so the same password is never sent
    // to the daemon twice.
    connector.resolveWith(bookmark, plaintext, QStringLiteral("/"));
    // A cache hit resolves inside the call itself, with no round-trip to wait
    // on. Asserting the count directly is what actually proves the caching;
    // a QSignalSpy::wait() here would only ever block until it timed out.
    QCOMPARE(resolvedSpy.count(), 2);
    QCOMPARE(resolvedSpy.at(1).at(1).toString(), fs);
}

// The whole phase, end to end, against a password-protected server that is
// really there: a bookmark, a password put in the keyring and read back out of
// it by a Connector that never saw it stored, and a directory listing at the
// other end. `rclone serve webdav` is a real WebDAV server, and the password
// reaches it over HTTP Basic auth exactly as a remote one would.
void BookmarkTests::aLiveBookmarkConnectsWithItsKeyringPassword() {
    if (!m_serverUp)
        QSKIP("rclone is not installed, or its daemon did not start");

    Keychain keychain;
    keychain.setApplication(QStringLiteral("omaport-test"));
    if (!keychain.isAvailable())
        QSKIP("no Secret Service is running on this session bus");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString served = dir.filePath(QStringLiteral("served"));
    QVERIFY(QDir().mkpath(served));
    QVERIFY(writeFile(served + QStringLiteral("/hello.txt"), "hi"));

    const quint16 port = freePort();
    QVERIFY(port != 0);
    const QString password = QStringLiteral("p@ss,word: with \"specials\"");

    // The credentials go to the server in its environment, never on its
    // command line — the same rule the app itself lives by.
    QProcess server;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("RCLONE_USER"), QStringLiteral("tester"));
    environment.insert(QStringLiteral("RCLONE_PASS"), password);
    server.setProcessEnvironment(environment);
    server.start(RcDaemon::rclonePath(),
                 {QStringLiteral("serve"), QStringLiteral("webdav"),
                  QStringLiteral("--addr"),
                  QStringLiteral("127.0.0.1:%1").arg(port), served});
    QVERIFY(server.waitForStarted(5000));
    QVERIFY2(waitForPort(port), "the WebDAV server never started listening");

    Bookmark bookmark;
    bookmark.id = QUuid::createUuid();
    bookmark.nickname = QStringLiteral("Live WebDAV");
    bookmark.type = QStringLiteral("webdav");
    bookmark.host = QStringLiteral("http://127.0.0.1:%1").arg(port);
    bookmark.user = QStringLiteral("tester");

    BookmarkModel model;
    model.setStorePath(dir.filePath(QStringLiteral("bookmarks.json")));
    model.put(bookmark);

    QSignalSpy storedSpy(&keychain, &Keychain::stored);
    keychain.store(bookmark.id, QStringLiteral("omaport-test: live"), password);
    QVERIFY(storedSpy.wait(10000));
    QVERIFY(storedSpy.first().at(1).toBool());

    // Nothing below has ever seen the plaintext: this is the relaunch path.
    Connector connector(&model, &keychain, m_server.daemon());
    QSignalSpy resolvedSpy(&connector, &Connector::resolved);
    QSignalSpy failedSpy(&connector, &Connector::failed);
    connector.resolve(bookmark.id.toString(QUuid::WithoutBraces));
    QVERIFY(resolvedSpy.wait(15000));
    QVERIFY2(failedSpy.isEmpty(),
             qPrintable(failedSpy.isEmpty() ? QString()
                                            : failedSpy.first().at(1).toString()));

    const QString fs = resolvedSpy.first().at(1).toString();
    QVERIFY2(!fs.contains(password), "the plaintext password reached the connection "
                                     "string");

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("operations/list"),
                                          {{QStringLiteral("fs"), fs},
                                           {QStringLiteral("remote"), QString()}}),
                  &call));
    QVERIFY2(call.ok, qPrintable(call.error.message + QStringLiteral(" — fs was ") + fs));
    QVERIFY(listContains(call.result, QStringLiteral("hello.txt")));

    // The bookmark is now in the recents list, because connecting touched it.
    QCOMPARE(model.recent(5).size(), 1);

    QSignalSpy erasedSpy(&keychain, &Keychain::erased);
    keychain.erase(bookmark.id);
    QVERIFY(erasedSpy.wait(10000));

    server.terminate();
    QVERIFY(server.waitForFinished(5000) || (server.kill(), true));
}

QTEST_GUILESS_MAIN(BookmarkTests)

#include "bookmark_tests.moc"
