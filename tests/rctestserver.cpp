#include "rctestserver.h"

#include <QDir>
#include <QSignalSpy>

#include "rcclient.h"
#include "rcdaemon.h"

RcTestServer::RcTestServer() = default;

RcTestServer::~RcTestServer() { delete m_daemon; }

bool RcTestServer::rcloneInstalled() { return !RcDaemon::rclonePath().isEmpty(); }

bool RcTestServer::start() {
    if (!m_dir.isValid()) {
        m_error = QStringLiteral("could not create a temporary directory");
        return false;
    }

    m_daemon = new RcDaemon;
    // Isolated config: this is what keeps the user's rclone.conf untouched.
    m_daemon->setConfigPath(m_dir.filePath(QStringLiteral("rclone.conf")));
    m_daemon->setStartupTimeout(15000);

    QSignalSpy readySpy(m_daemon, &RcDaemon::ready);
    QSignalSpy failedSpy(m_daemon, &RcDaemon::failed);
    m_daemon->start();

    // Generous: a cold rclone on a loaded machine is not a test failure.
    if (!readySpy.wait(20000)) {
        m_error = failedSpy.isEmpty()
                      ? QStringLiteral("the rclone daemon never became ready")
                      : failedSpy.first().first().toString();
        return false;
    }

    return true;
}

RcClient *RcTestServer::client() const { return m_daemon ? m_daemon->client() : nullptr; }

qint64 RcTestServer::processId() const { return m_daemon ? m_daemon->processId() : 0; }

QString RcTestServer::makeDir(const QString &name) const {
    const QString path = m_dir.filePath(name);
    QDir().mkpath(path);
    return path;
}

QString RcTestServer::localFs(const QString &path) {
    return QStringLiteral(":local:") + path;
}
