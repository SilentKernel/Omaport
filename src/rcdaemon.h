#pragma once

#include <QObject>
#include <QString>

class QProcess;
class QTimer;
class RcClient;

// The `rclone rcd` child process: one per Omaport run, spawned at startup,
// supervised, and guaranteed to die with us.
//
// rclone is a runtime dependency we do not control. Every failure mode here is
// a state the UI renders rather than a crash: absent binary, failed spawn,
// daemon lost mid-session. Nothing downstream may assume `ready`.
class RcDaemon : public QObject {
    Q_OBJECT

public:
    explicit RcDaemon(QObject *parent = nullptr);
    ~RcDaemon() override;

    // False when `rclone` is not on PATH. The UI shows `message` as an
    // "install rclone" state and disables everything that would call out.
    bool isAvailable() const { return m_available; }
    // True once the daemon has answered rc/noop. Only then is client() usable.
    bool isReady() const { return m_ready; }
    // The last thing that went wrong, ready to show a user. Empty when happy.
    QString message() const { return m_message; }
    quint16 port() const { return m_port; }

    // The client, pointed at this daemon. Owned by us and valid for our
    // lifetime, but only meaningful once ready() has fired.
    RcClient *client() const { return m_client; }

    // The rclone config file to hand the daemon. Defaults to our own
    // ~/.config/omaport/rclone.conf — never the user's ~/.config/rclone/
    // one, which Omaport neither reads nor writes. Tests point this at a
    // temporary directory. Must be set before start().
    void setConfigPath(const QString &path) { m_configPath = path; }
    QString configPath() const { return m_configPath; }

    // How long to wait for the daemon to answer rc/noop before giving up.
    void setStartupTimeout(int ms) { m_startupTimeoutMs = ms; }

    // The SSH agent socket the daemon is told about, in its own environment
    // and nowhere else. Resolved by sshagent::socketPath() at start() unless
    // set here first — which is how the test suite injects one. Empty when no
    // live agent was found; rclone then fails an agent-auth SFTP connection,
    // and the UI says what to do about it.
    void setSshAuthSock(const QString &path) {
        m_sshAuthSock = path;
        m_sshAuthSockResolved = true;
    }
    QString sshAuthSock() const { return m_sshAuthSock; }

    // The child's pid, or 0 when nothing is running. Exposed so the test suite
    // can prove the process is gone after we are destroyed.
    qint64 processId() const;

    // The path rclone was resolved to, or empty when it is not installed.
    static QString rclonePath();

public slots:
    // Idempotent: calling start() on a running daemon does nothing.
    void start();

signals:
    void availableChanged();
    void readyChanged();
    void messageChanged();
    // The daemon answered rc/noop and is usable.
    void ready();
    // Terminal failure. `message` explains it in words a user can act on.
    void failed(const QString &message);
    // The daemon died unexpectedly. One automatic respawn follows; a second
    // death surfaces as failed() instead.
    void lost();

private:
    void spawn();
    void pollForReadiness();
    void handleProcessFinished();
    void fail(const QString &message);
    void setReady(bool ready);
    void setMessage(const QString &message);
    void teardown();

    QProcess *m_process = nullptr;
    RcClient *m_client = nullptr;
    QTimer *m_pollTimer = nullptr;
    QTimer *m_deadlineTimer = nullptr;

    QString m_rclone;
    QString m_configPath;
    QString m_sshAuthSock;
    // Whether the socket above has been resolved yet. Distinct from an empty
    // path, which is a real answer meaning "there is no agent".
    bool m_sshAuthSockResolved = false;
    QString m_message;
    quint16 m_port = 0;
    int m_startupTimeoutMs = 5000;
    int m_respawns = 0;
    bool m_available = false;
    bool m_ready = false;
    bool m_shuttingDown = false;
    // One readiness probe at a time: a slow answer must not queue behind itself.
    bool m_probing = false;
};
