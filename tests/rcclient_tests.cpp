// clazy:excludeall=lambda-in-connect
//
// Every connect() below captures a local by reference and then blocks in the
// same scope until the signal has arrived -- QTRY_VERIFY, or waitFor(). The
// lambda cannot outlive what it captured, but clazy cannot see the wait, so it
// warns on all of them. Capturing a pointer by value instead would silence it
// while changing nothing about the lifetime, which is worse than saying so
// here. Only this check is switched off, and only in this file.
#include <QSignalSpy>
#include <QTest>

#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>

#include <cerrno>
#include <csignal>

#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"

namespace {
// The outcome of one rc call, resolved by spinning the event loop. Tests read
// far better as straight lines than as nests of lambdas, and every wait here
// is bounded so a hung daemon fails the test rather than the run.
struct CallResult {
    bool settled = false;
    bool ok = false;
    QJsonObject result;
    RcError error;
};

// Runs `call` to completion. Returns false if it never settled in time.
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

// The one entry named `name` in an operations/list reply, or an empty object.
QJsonObject entryNamed(const QJsonObject &listing, const QString &name) {
    const QJsonArray entries = listing.value(QStringLiteral("list")).toArray();
    for (const auto &value : entries) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("Name")).toString() == name)
            return entry;
    }
    return {};
}

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

// The user's own rclone config, which Omaport must never touch.
QString userRcloneConfig() {
    return QDir::homePath() + QStringLiteral("/.config/rclone/rclone.conf");
}

// A stand-in for `rclone rcd` that can be told to drop a connection, so the
// retry can be proven without waiting for a real daemon to do it by chance.
//
// It is not a mock of the rc protocol — the suite above already proves that
// against the real thing. It exists to reproduce one transport event exactly:
// a connection that carries a request and then closes with no reply at all.
class StubDaemon : public QTcpServer {
public:
    // Requests to read in full and then close on, answering nothing. This is
    // what a pooled connection the server is closing looks like to the client.
    int silentDrops = 0;
    // Requests to answer with a status line and a deliberately short body. The
    // opposite case: the server did answer, so nothing may be sent twice.
    int truncatedReplies = 0;
    // How many requests reached it, retries included.
    int requests = 0;

protected:
    void incomingConnection(qintptr handle) override {
        auto *socket = new QTcpSocket(this);
        socket->setSocketDescriptor(handle);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }

private:
    void serve(QTcpSocket *socket) {
        m_buffered[socket] += socket->readAll();
        const QByteArray &request = m_buffered[socket];
        // Wait for the whole request: headers, then the Content-Length body.
        const int headerEnd = request.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        const int length = contentLength(request.left(headerEnd));
        if (request.size() < headerEnd + 4 + length)
            return;

        ++requests;
        m_buffered.remove(socket);

        if (silentDrops > 0) {
            --silentDrops;
            // The request was read and nothing goes back. rclone cannot have
            // run it, which is the whole basis for retrying.
            socket->abort();
            return;
        }

        const QByteArray body = truncatedReplies > 0
                                    ? QByteArray("{\"stub\"")   // deliberately short
                                    : QByteArray("{\"stub\":true}");
        if (truncatedReplies > 0)
            --truncatedReplies;

        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Content-Length: 13\r\n\r\n");
        socket->write(body);
        socket->flush();
        if (body.size() < 13)
            socket->abort();   // closed mid-body, after answering
    }

    static int contentLength(const QByteArray &headers) {
        const QList<QByteArray> lines = headers.split('\n');
        for (const QByteArray &line : lines) {
            const QByteArray trimmed = line.trimmed().toLower();
            if (trimmed.startsWith("content-length:"))
                return trimmed.mid(trimmed.indexOf(':') + 1).trimmed().toInt();
        }
        return 0;
    }

    QHash<QTcpSocket *, QByteArray> m_buffered;
};
} // namespace

// The rclone bridge, proven against a real `rclone rcd`. Every filesystem
// claim is checked with QDir/QFile rather than with rclone's own reply, so a
// passing run means bytes actually moved.
class RcClientTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void noopRoundTripsItsPayload();
    void mkdirCreatesADirectoryOnDisk();
    void listReturnsTheEntriesOnDisk();
    void deletefileRemovesTheFile();
    void errorsCarryRcloneMessage();
    void asyncCopyRunsAndCopiesBytes();
    void aConnectionClosedWithNoReplyIsSentAgain();
    void aReplyCutShortIsAFailureAndIsNotSentAgain();
    void abortedCallStaysSilent();
    void destroyingTheClientMidCallIsSafe();
    void wrongPasswordIsRejected();
    void daemonLeavesNoChildBehind();
    void noUserRcloneConfigTouched();

private:
    // One daemon for the whole suite; the per-test fixtures are directories
    // inside its temp root, so tests stay independent without paying for a
    // fresh process each time.
    RcTestServer m_server;
    bool m_userConfigExisted = false;
    QDateTime m_userConfigModified;
};

void RcClientTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        QSKIP("rclone is not installed - skipping the rclone bridge suite");

    qRegisterMetaType<RcError>("RcError");

    const QFileInfo config(userRcloneConfig());
    m_userConfigExisted = config.exists();
    m_userConfigModified = config.lastModified();

    QVERIFY2(m_server.start(), qPrintable(m_server.error()));
}

void RcClientTests::cleanupTestCase() {
    if (!RcTestServer::rcloneInstalled())
        return;

    // Bookmarks are rendered into connection strings at call time and passed in
    // POST bodies, so nothing we do may ever reach the user's rclone config.
    const QFileInfo config(userRcloneConfig());
    QCOMPARE(config.exists(), m_userConfigExisted);
    if (m_userConfigExisted)
        QCOMPARE(config.lastModified(), m_userConfigModified);
}

void RcClientTests::noopRoundTripsItsPayload() {
    const QJsonObject payload{
        {QStringLiteral("potato"), 2},
        {QStringLiteral("sausage"), QStringLiteral("yes")},
        {QStringLiteral("nested"), QJsonObject{{QStringLiteral("duck"), true}}},
    };

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("rc/noop"), payload), &call));
    QVERIFY2(call.ok, qPrintable(call.error.message));
    QCOMPARE(call.result, payload);
}

void RcClientTests::mkdirCreatesADirectoryOnDisk() {
    const QString root = m_server.makeDir(QStringLiteral("mkdir"));

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("operations/mkdir"),
                                          {{QStringLiteral("fs"), RcTestServer::localFs(root)},
                                           {QStringLiteral("remote"), QStringLiteral("fresh")}}),
                  &call));
    QVERIFY2(call.ok, qPrintable(call.error.message));

    // The filesystem is the witness, not rclone's reply.
    QVERIFY(QDir(root + QStringLiteral("/fresh")).exists());
}

void RcClientTests::listReturnsTheEntriesOnDisk() {
    const QString root = m_server.makeDir(QStringLiteral("list"));
    QVERIFY(writeFile(root + QStringLiteral("/hello.txt"), QByteArray("hello omaport")));
    QVERIFY(QDir().mkpath(root + QStringLiteral("/subdir")));

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("operations/list"),
                                          {{QStringLiteral("fs"), RcTestServer::localFs(root)},
                                           {QStringLiteral("remote"), QString()}}),
                  &call));
    QVERIFY2(call.ok, qPrintable(call.error.message));
    QCOMPARE(call.result.value(QStringLiteral("list")).toArray().size(), 2);

    const QJsonObject file = entryNamed(call.result, QStringLiteral("hello.txt"));
    QCOMPARE(file.value(QStringLiteral("Name")).toString(), QStringLiteral("hello.txt"));
    QCOMPARE(file.value(QStringLiteral("Size")).toInteger(), 13);
    QCOMPARE(file.value(QStringLiteral("IsDir")).toBool(), false);

    const QJsonObject dir = entryNamed(call.result, QStringLiteral("subdir"));
    QCOMPARE(dir.value(QStringLiteral("Name")).toString(), QStringLiteral("subdir"));
    QCOMPARE(dir.value(QStringLiteral("IsDir")).toBool(), true);
}

void RcClientTests::deletefileRemovesTheFile() {
    const QString root = m_server.makeDir(QStringLiteral("delete"));
    const QString victim = root + QStringLiteral("/doomed.txt");
    QVERIFY(writeFile(victim, QByteArray("delete me")));
    QVERIFY(QFile::exists(victim));

    CallResult call;
    QVERIFY(await(m_server.client()->call(QStringLiteral("operations/deletefile"),
                                          {{QStringLiteral("fs"), RcTestServer::localFs(root)},
                                           {QStringLiteral("remote"), QStringLiteral("doomed.txt")}}),
                  &call));
    QVERIFY2(call.ok, qPrintable(call.error.message));

    QVERIFY(!QFile::exists(victim));
}

void RcClientTests::errorsCarryRcloneMessage() {
    CallResult call;
    QVERIFY(await(m_server.client()->call(
                      QStringLiteral("operations/list"),
                      {{QStringLiteral("fs"), QStringLiteral(":nosuchbackend:")},
                       {QStringLiteral("remote"), QString()}}),
                  &call));

    QVERIFY2(!call.ok, "listing a nonexistent backend should not succeed");
    // The browser's error bar shows this verbatim, so it must be rclone's own
    // words and never a silent empty failure.
    QVERIFY(!call.error.message.isEmpty());
    QVERIFY2(call.error.message.contains(QStringLiteral("nosuchbackend")),
             qPrintable(call.error.message));
    QCOMPARE(call.error.status, 500);
    QCOMPARE(call.error.path, QStringLiteral("operations/list"));
}

void RcClientTests::asyncCopyRunsAndCopiesBytes() {
    const QString source = m_server.makeDir(QStringLiteral("copy-src"));
    const QString destination = m_server.makeDir(QStringLiteral("copy-dst"));

    // Big enough that the copy is a real transfer rather than a rounding error.
    const QByteArray payload = QByteArray("omaport transfers real bytes\n").repeated(4096);
    QVERIFY(writeFile(source + QStringLiteral("/payload.bin"), payload));

    const QString group = QStringLiteral("omaport-test-copy");

    CallResult started;
    QVERIFY(await(m_server.client()->callAsync(
                      QStringLiteral("sync/copy"),
                      {{QStringLiteral("srcFs"), RcTestServer::localFs(source)},
                       {QStringLiteral("dstFs"), RcTestServer::localFs(destination)}},
                      group),
                  &started));
    QVERIFY2(started.ok, qPrintable(started.error.message));

    // _async means rclone hands back a job id at once instead of blocking.
    const qint64 jobId = started.result.value(QStringLiteral("jobid")).toInteger();
    QVERIFY2(jobId > 0, "sync/copy with _async should return a jobid");

    QJsonObject settled;
    bool jobFinished = false;
    RcJobWatcher *watcher = m_server.client()->pollJob(jobId, 100);
    connect(watcher, &RcJobWatcher::finished, this, [&](const QJsonObject &status) {
        settled = status;
        jobFinished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(jobFinished, 20000);

    QCOMPARE(settled.value(QStringLiteral("finished")).toBool(), true);
    QCOMPARE(settled.value(QStringLiteral("success")).toBool(), true);
    QCOMPARE(settled.value(QStringLiteral("error")).toString(), QString());

    // The whole point of the exercise: the bytes are actually there.
    QCOMPARE(readFile(destination + QStringLiteral("/payload.bin")), payload);

    // _group is what lets a transfer row show its own progress rather than the
    // daemon's global totals.
    CallResult stats;
    QVERIFY(await(m_server.client()->call(QStringLiteral("core/stats"),
                                          {{QStringLiteral("group"), group}}),
                  &stats));
    QVERIFY2(stats.ok, qPrintable(stats.error.message));
    QCOMPARE(stats.result.value(QStringLiteral("bytes")).toInteger(), payload.size());
    QCOMPARE(stats.result.value(QStringLiteral("totalTransfers")).toInteger(), 1);
    QCOMPARE(stats.result.value(QStringLiteral("errors")).toInteger(), 0);
}

// QNetworkAccessManager keeps connections to the daemon alive and reuses them,
// and a reused connection can be one the server is closing at that same moment:
// the request goes out, the connection dies, and no status line and no body ever
// come back. Qt reports that as an error and does not retry.
//
// Left alone it reached the user as "Connection closed" over a directory that
// was on screen a moment ago, and it is what made three suites flake once the
// runner started putting real load on the machine.
void RcClientTests::aConnectionClosedWithNoReplyIsSentAgain() {
    StubDaemon daemon;
    QVERIFY2(daemon.listen(QHostAddress::LocalHost), qPrintable(daemon.errorString()));
    daemon.silentDrops = 1;

    RcClient client;
    client.setEndpoint(daemon.serverPort(), QStringLiteral("user"), QStringLiteral("pass"));

    CallResult outcome;
    QVERIFY(await(client.call(QStringLiteral("operations/list"), {}), &outcome));

    // The caller never learns any of this happened, which is the point.
    QVERIFY2(outcome.ok, qPrintable(outcome.error.message));
    QCOMPARE(outcome.result.value(QStringLiteral("stub")).toBool(), true);
    // Twice: the dropped one, and the one that was answered.
    QCOMPARE(daemon.requests, 2);
}

// The other side of the same rule. Once the server has begun answering, the
// request has run — so a connection that dies mid-body is a failure to report,
// never a request to send again. An `operations/deletefile` retried here would
// delete a second file.
void RcClientTests::aReplyCutShortIsAFailureAndIsNotSentAgain() {
    StubDaemon daemon;
    QVERIFY2(daemon.listen(QHostAddress::LocalHost), qPrintable(daemon.errorString()));
    daemon.truncatedReplies = 2;   // enough to answer a retry, if one were made

    RcClient client;
    client.setEndpoint(daemon.serverPort(), QStringLiteral("user"), QStringLiteral("pass"));

    CallResult outcome;
    QVERIFY(await(client.call(QStringLiteral("operations/deletefile"), {}), &outcome));

    QVERIFY(!outcome.ok);
    QVERIFY(!outcome.error.message.isEmpty());
    QCOMPARE(daemon.requests, 1);
}

void RcClientTests::abortedCallStaysSilent() {
    // A listing must die the moment the user navigates away: no late reply may
    // land on a browser that has already moved on.
    const QString root = m_server.makeDir(QStringLiteral("abort"));

    RcCall *call = m_server.client()->call(QStringLiteral("operations/list"),
                                           {{QStringLiteral("fs"), RcTestServer::localFs(root)},
                                            {QStringLiteral("remote"), QString()}});
    bool spoke = false;
    connect(call, &RcCall::finished, this, [&spoke] { spoke = true; });
    connect(call, &RcCall::failed, this, [&spoke] { spoke = true; });

    call->abort();

    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 1000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    QVERIFY2(!spoke, "an aborted call must not emit finished() or failed()");
}

void RcClientTests::destroyingTheClientMidCallIsSafe() {
    // A client going away with a call still in flight is the ordinary case at
    // shutdown, and used to crash: QObject deletes its children in list order,
    // so the network manager could go before the replies that belonged to it,
    // and ~RcCall would then abort a reply with no manager left.
    auto *client = new RcClient;
    client->setEndpoint(m_server.client()->port(), QStringLiteral("wrong"),
                        QStringLiteral("wrong"));
    client->call(QStringLiteral("rc/noop"), {{QStringLiteral("hello"), 1}});
    client->call(QStringLiteral("operations/list"),
                 {{QStringLiteral("fs"), QStringLiteral(":local:/")}});
    delete client;

    // Give anything that survived a chance to land on freed memory.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 500)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY(true);
}

void RcClientTests::wrongPasswordIsRejected() {
    // Proof we are not running an open daemon that any local process could
    // drive. This is why we never pass --rc-no-auth.
    RcClient impostor;
    impostor.setEndpoint(m_server.daemon()->port(), QStringLiteral("omaport"),
                         QStringLiteral("definitely-not-the-password"));

    CallResult call;
    QVERIFY(await(impostor.call(QStringLiteral("rc/noop")), &call));

    QVERIFY2(!call.ok, "the daemon accepted a wrong password");
    QCOMPARE(call.error.status, 401);
    QVERIFY(!call.error.message.isEmpty());
}

void RcClientTests::daemonLeavesNoChildBehind() {
    qint64 pid = 0;
    {
        RcTestServer server;
        QVERIFY2(server.start(), qPrintable(server.error()));
        pid = server.processId();
        QVERIFY2(pid > 0, "the daemon reported no process id");
        QCOMPARE(::kill(static_cast<pid_t>(pid), 0), 0);
    }

    // The destructor ran. Nothing may survive it: an orphaned rcd would hold a
    // port and outlive the app that spawned it.
    QVERIFY2(::kill(static_cast<pid_t>(pid), 0) != 0, "the rclone daemon outlived its owner");
    QCOMPARE(errno, ESRCH);
}

void RcClientTests::noUserRcloneConfigTouched() {
    // The real assertion lives in cleanupTestCase, which compares against the
    // state recorded before the daemon ever ran. This names the guarantee so
    // it shows up in the test output.
    const QFileInfo config(userRcloneConfig());
    QCOMPARE(config.exists(), m_userConfigExisted);
}

QTEST_MAIN(RcClientTests)
#include "rcclient_tests.moc"
