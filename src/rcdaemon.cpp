#include "rcdaemon.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTimer>

#include "rcclient.h"
#include "sshagent.h"

#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#endif

namespace {
// A port nobody else holds right now. Binding to port 0 makes the kernel pick
// a free one; we read it back and let go so rclone can take it. There is a
// microsecond window where something else could claim it, and a lost race
// simply shows up as a startup timeout carrying rclone's own bind error.
quint16 reserveLocalPort() {
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return 0;
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

// 128 bits of hex from the system CSPRNG. Regenerated on every spawn, held in
// memory only, never written anywhere.
QString randomSecret() {
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    QString out;
    out.reserve(32);
    for (const quint32 word : words)
        out += QStringLiteral("%1").arg(word, 8, 16, QLatin1Char('0'));
    return out;
}
} // namespace

RcDaemon::RcDaemon(QObject *parent)
    : QObject(parent), m_client(new RcClient(this)),
      m_pollTimer(new QTimer(this)), m_deadlineTimer(new QTimer(this)) {
    m_configPath = QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                       .filePath(QStringLiteral("rclone.conf"));

    m_pollTimer->setInterval(100);
    connect(m_pollTimer, &QTimer::timeout, this, &RcDaemon::pollForReadiness);

    m_deadlineTimer->setSingleShot(true);
    connect(m_deadlineTimer, &QTimer::timeout, this, [this] {
        if (m_ready)
            return;
        // rclone's own stderr says far more than "timed out" ever could.
        QString detail;
        if (m_process)
            detail = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
        fail(detail.isEmpty()
                 ? tr("The rclone engine did not start in time.")
                 : tr("The rclone engine did not start: %1").arg(detail));
    });
}

RcDaemon::~RcDaemon() { teardown(); }

QString RcDaemon::rclonePath() {
    return QStandardPaths::findExecutable(QStringLiteral("rclone"));
}

qint64 RcDaemon::processId() const {
    return m_process ? m_process->processId() : 0;
}

void RcDaemon::start() {
    if (m_process)
        return;

    // Where the SSH agent lives, resolved once and handed only to the child.
    // Under the Omarchy launcher SSH_AUTH_SOCK is simply not in our
    // environment: it is exported by the user's shell profile, which no
    // launcher ever reads.
    if (!m_sshAuthSockResolved) {
        m_sshAuthSock = sshagent::socketPath();
        m_sshAuthSockResolved = true;
    }

    m_rclone = rclonePath();
    if (m_rclone.isEmpty()) {
        // Not an error state to recover from — a state to render. rclone is a
        // runtime dependency the user installs, so say exactly that.
        m_available = false;
        emit availableChanged();
        fail(tr("rclone was not found on PATH. Install it with: sudo pacman -S rclone"));
        return;
    }

    if (!m_available) {
        m_available = true;
        emit availableChanged();
    }

    m_respawns = 0;
    spawn();
}

void RcDaemon::spawn() {
    m_port = reserveLocalPort();
    if (m_port == 0) {
        fail(tr("Could not reserve a local port for the rclone engine."));
        return;
    }

    // Fresh credentials for every spawn, so a respawn never reuses a secret
    // that may have been observed.
    const QString user = randomSecret();
    const QString password = randomSecret();
    m_client->setEndpoint(m_port, user, password);

    QDir().mkpath(QFileInfo(m_configPath).absolutePath());

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // Credentials go in the environment, never on argv: /proc/<pid>/cmdline is
    // world-readable, /proc/<pid>/environ is not. Never --rc-no-auth — any
    // local process could otherwise drive our daemon.
    environment.insert(QStringLiteral("RCLONE_RC_USER"), user);
    environment.insert(QStringLiteral("RCLONE_RC_PASS"), password);
    // Scoped to this child on purpose. A qputenv() here would leak the socket
    // into every other process we ever spawn — the editor, xdg-open — and the
    // daemon is the only one that talks SSH.
    if (!m_sshAuthSock.isEmpty())
        environment.insert(QStringLiteral("SSH_AUTH_SOCK"), m_sshAuthSock);

    m_process = new QProcess(this);
    m_process->setProcessEnvironment(environment);

#ifdef Q_OS_LINUX
    m_process->setChildProcessModifier([] {
        // Runs between fork() and execve(). Own session, so a Ctrl-C in the
        // terminal that launched Omaport does not reach the daemon...
        ::setsid();
        // ...and a kernel-enforced death sentence, so a crashed or SIGKILLed
        // Omaport cannot leave the daemon orphaned and holding a port.
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        // setsid() reparents us; if Omaport died in that window the signal
        // above will never arrive, so check for it directly.
        if (::getppid() == 1)
            ::_exit(1);
    });
#endif

    connect(m_process, &QProcess::finished, this, &RcDaemon::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail(tr("The rclone engine failed to start."));
    });

    const QStringList arguments = {
        QStringLiteral("rcd"),
        QStringLiteral("--rc-addr"), QStringLiteral("127.0.0.1:%1").arg(m_port),
        QStringLiteral("--rc-serve"),
        QStringLiteral("--config"), m_configPath,
    };
    m_process->start(m_rclone, arguments);

    m_probing = false;
    m_pollTimer->start();
    m_deadlineTimer->start(m_startupTimeoutMs);
}

void RcDaemon::pollForReadiness() {
    if (m_ready || m_probing || !m_process)
        return;

    m_probing = true;
    RcCall *probe = m_client->call(QStringLiteral("rc/noop"));

    connect(probe, &RcCall::finished, this, [this](const QJsonObject &) {
        m_probing = false;
        m_pollTimer->stop();
        m_deadlineTimer->stop();
        setMessage(QString());
        setReady(true);
        emit ready();
    });

    // A refused connection just means "not listening yet" — keep polling until
    // the deadline timer calls it.
    connect(probe, &RcCall::failed, this, [this](const RcError &) { m_probing = false; });
}

void RcDaemon::handleProcessFinished() {
    if (m_shuttingDown)
        return;

    m_pollTimer->stop();
    m_deadlineTimer->stop();
    const QString stderrTail = QString::fromUtf8(m_process->readAllStandardError()).trimmed();

    m_process->deleteLater();
    m_process = nullptr;
    setReady(false);
    emit lost();

    // One respawn. Looping on a daemon that refuses to live would burn CPU and
    // hide the real problem, so the second death is the user's to see.
    if (m_respawns >= 1) {
        fail(stderrTail.isEmpty()
                 ? tr("The rclone engine keeps stopping.")
                 : tr("The rclone engine keeps stopping: %1").arg(stderrTail));
        return;
    }

    ++m_respawns;
    spawn();
}

void RcDaemon::fail(const QString &message) {
    setMessage(message);
    setReady(false);
    emit failed(message);
}

void RcDaemon::setReady(bool ready) {
    if (m_ready == ready)
        return;
    m_ready = ready;
    emit readyChanged();
}

void RcDaemon::setMessage(const QString &message) {
    if (m_message == message)
        return;
    m_message = message;
    emit messageChanged();
}

void RcDaemon::teardown() {
    // Suppresses the respawn that finished() would otherwise trigger.
    m_shuttingDown = true;
    m_pollTimer->stop();
    m_deadlineTimer->stop();

    if (!m_process)
        return;

    if (m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        if (!m_process->waitForFinished(2000)) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }

    delete m_process;
    m_process = nullptr;
}
