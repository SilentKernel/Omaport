#include <QSignalSpy>
#include <QTest>

#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "rcdaemon.h"
#include "sshagent.h"

// Finding the SSH agent, and handing it to the right process.
//
// Every case here runs against a QLocalServer inside a QTemporaryDir, with the
// search roots pointed at it: nothing in this file depends on the developer's
// own agent, and nothing it does can disturb one.
class SshAgentTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void aStaleSocketIsSkippedAndTheNextCandidateWins();
    void theEnvironmentIsRespectedBeforeAnythingElse();
    void the1PasswordSocketIsFoundWithoutAnEnvironmentVariable();
    void aSymlinkAFileAndADirectoryAreAllSkipped();
    void nothingAnywhereIsAnEmptyAnswerRatherThanAnError();
    void theSocketReachesTheDaemonAndNotUs();

private:
    // A live agent-shaped socket at `path`, listening until it is destroyed.
    // Returns nullptr, having already failed the test, if it cannot listen.
    QLocalServer *listenAt(const QString &path);

    // A socket file with nothing behind it: bound, never listened on, and the
    // descriptor dropped. What a dead agent leaves on disk. QLocalServer
    // cannot make one — its close() unlinks the file, which is exactly the
    // tidiness a killed agent never manages.
    static bool makeStaleSocket(const QString &path);

    QTemporaryDir m_dir;
    // The servers this test owns, torn down between cases.
    QList<QLocalServer *> m_servers;
};

void SshAgentTests::initTestCase() {
    QVERIFY(m_dir.isValid());
    // The suite must never read the developer's real agent, in any case.
    qunsetenv("SSH_AUTH_SOCK");
}

QLocalServer *SshAgentTests::listenAt(const QString &path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QLocalServer::removeServer(path);
    auto *server = new QLocalServer(this);
    if (!server->listen(path)) {
        // Unix socket paths are limited to ~108 bytes; a temporary directory
        // deep enough to break that would make every case here meaningless.
        qWarning("could not listen on %s: %s", qPrintable(path),
                 qPrintable(server->errorString()));
        delete server;
        return nullptr;
    }
    m_servers.append(server);
    return server;
}

bool SshAgentTests::makeStaleSocket(const QString &path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile::remove(path);

    const QByteArray utf8 = path.toUtf8();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (static_cast<size_t>(utf8.size()) >= sizeof(address.sun_path))
        return false;
    std::memcpy(address.sun_path, utf8.constData(), utf8.size());

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    const bool bound =
        ::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
    // No listen(). Closing the descriptor leaves the inode exactly where it
    // is, and a connect to it is refused.
    ::close(fd);
    return bound;
}

// The case this whole phase exists for. A socket file outlives the process
// that created it, so "the path is there" is not the question — "is anything
// listening" is. Handing rclone a stale path fails exactly as badly as handing
// it nothing at all.
void SshAgentTests::aStaleSocketIsSkippedAndTheNextCandidateWins() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    sshagent::Locations locations;
    locations.home = dir.filePath(QStringLiteral("home"));
    locations.runtimeDir = dir.filePath(QStringLiteral("run"));

    const QString stale = QDir(locations.home).filePath(QStringLiteral(".1password/agent.sock"));
    QVERIFY(makeStaleSocket(stale));
    // It is on disk, and it really is a socket — QFileInfo::exists() would
    // have said yes and handed rclone a path that fails just as badly as none.
    QVERIFY(QFileInfo::exists(stale));
    QVERIFY(!QFileInfo(stale).isFile());
    QVERIFY(!sshagent::isLiveSocket(stale));

    const QString live = QDir(locations.runtimeDir).filePath(QStringLiteral("ssh-agent.socket"));
    QVERIFY(listenAt(live));

    QCOMPARE(sshagent::discover(locations), live);
}

void SshAgentTests::theEnvironmentIsRespectedBeforeAnythingElse() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    sshagent::Locations locations;
    locations.envSocket = dir.filePath(QStringLiteral("chosen.sock"));
    locations.home = dir.filePath(QStringLiteral("home"));
    locations.runtimeDir = dir.filePath(QStringLiteral("run"));

    QVERIFY(listenAt(locations.envSocket));
    // Both would win if the order were wrong, so this asserts the order and
    // not merely that something was found.
    QVERIFY(listenAt(QDir(locations.home).filePath(QStringLiteral(".1password/agent.sock"))));
    QVERIFY(listenAt(QDir(locations.runtimeDir).filePath(QStringLiteral("ssh-agent.socket"))));

    QCOMPARE(sshagent::discover(locations), locations.envSocket);
}

void SshAgentTests::the1PasswordSocketIsFoundWithoutAnEnvironmentVariable() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    sshagent::Locations locations;
    locations.home = dir.filePath(QStringLiteral("home"));
    locations.runtimeDir = dir.filePath(QStringLiteral("run"));

    const QString onepassword =
        QDir(locations.home).filePath(QStringLiteral(".1password/agent.sock"));
    QVERIFY(listenAt(onepassword));

    QCOMPARE(sshagent::discover(locations), onepassword);
}

void SshAgentTests::aSymlinkAFileAndADirectoryAreAllSkipped() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    sshagent::Locations locations;
    locations.home = dir.filePath(QStringLiteral("home"));
    locations.runtimeDir = dir.filePath(QStringLiteral("run"));

    // A dangling symlink where 1Password's socket goes.
    const QString onepassword =
        QDir(locations.home).filePath(QStringLiteral(".1password/agent.sock"));
    QVERIFY(QDir().mkpath(QFileInfo(onepassword).absolutePath()));
    QVERIFY(QFile::link(dir.filePath(QStringLiteral("nowhere")), onepassword));

    // An ordinary file where systemd's goes.
    const QString systemd = QDir(locations.runtimeDir).filePath(QStringLiteral("ssh-agent.socket"));
    QVERIFY(QDir().mkpath(locations.runtimeDir));
    QFile regular(systemd);
    QVERIFY(regular.open(QIODevice::WriteOnly));
    regular.write("not a socket");
    regular.close();

    // A directory where gnome-keyring's goes.
    const QString keyring = QDir(locations.runtimeDir).filePath(QStringLiteral("keyring/ssh"));
    QVERIFY(QDir().mkpath(keyring));

    QVERIFY(!sshagent::isLiveSocket(onepassword));
    QVERIFY(!sshagent::isLiveSocket(systemd));
    QVERIFY(!sshagent::isLiveSocket(keyring));

    // gcr's is the last candidate, and the only real one.
    const QString gcr = QDir(locations.runtimeDir).filePath(QStringLiteral("gcr/ssh"));
    QVERIFY(listenAt(gcr));
    QCOMPARE(sshagent::discover(locations), gcr);
}

void SshAgentTests::nothingAnywhereIsAnEmptyAnswerRatherThanAnError() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    sshagent::Locations locations;
    locations.home = dir.filePath(QStringLiteral("home"));
    locations.runtimeDir = dir.filePath(QStringLiteral("run"));

    QCOMPARE(sshagent::discover(locations), QString());
    // And with nowhere to look at all, which is what an environment with
    // neither HOME nor XDG_RUNTIME_DIR means.
    QCOMPARE(sshagent::discover(sshagent::Locations()), QString());

    // No agent found, so the advice is the one that says to start one.
    const QString raw = QStringLiteral(
        "couldn't connect to ssh-agent: SSH agent requested but SSH_AUTH_SOCK not-specified");
    const QString explained = sshagent::explain(raw, false);
    QVERIFY(explained != raw);
    QVERIFY(explained.contains(QStringLiteral("No SSH agent")));
    QVERIFY(explained.contains(QStringLiteral("key file")));
    // With an agent in hand, a different sentence — and neither of them ever
    // mentions an environment variable.
    QVERIFY(!sshagent::explain(raw, true).contains(QStringLiteral("SSH_AUTH_SOCK")));
    // Anything else is rclone's to say, untouched.
    const QString unrelated = QStringLiteral("directory not found");
    QCOMPARE(sshagent::explain(unrelated, false), unrelated);
}

// Both halves of the promise: the daemon is told, and we are not.
void SshAgentTests::theSocketReachesTheDaemonAndNotUs() {
    if (RcDaemon::rclonePath().isEmpty())
        QSKIP("rclone is not installed");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString socket = dir.filePath(QStringLiteral("agent.sock"));
    QVERIFY(listenAt(socket));

    RcDaemon daemon;
    daemon.setConfigPath(dir.filePath(QStringLiteral("rclone.conf")));
    daemon.setSshAuthSock(socket);

    QSignalSpy ready(&daemon, &RcDaemon::ready);
    daemon.start();
    QVERIFY2(ready.wait(15000), "the rclone daemon never became ready");

    const qint64 pid = daemon.processId();
    QVERIFY(pid > 0);

    QFile environ(QStringLiteral("/proc/%1/environ").arg(pid));
    QVERIFY2(environ.open(QIODevice::ReadOnly), qPrintable(environ.errorString()));
    const QList<QByteArray> entries = environ.readAll().split('\0');
    environ.close();

    QVERIFY2(entries.contains(QStringLiteral("SSH_AUTH_SOCK=%1").arg(socket).toUtf8()),
             "the rcd child was not told where the agent is");

    // And Omaport's own environment is untouched: a qputenv() here would leak
    // the socket into the editor, xdg-open, and everything else we spawn.
    QVERIFY2(qEnvironmentVariableIsEmpty("SSH_AUTH_SOCK"),
             "the socket leaked into our own environment");
}

QTEST_MAIN(SshAgentTests)
#include "sshagent_tests.moc"
