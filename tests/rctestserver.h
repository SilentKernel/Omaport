#pragma once

#include <QObject>
#include <QString>
#include <QTemporaryDir>

class RcClient;
class RcDaemon;

// A real `rclone rcd`, booted into a QTemporaryDir, for the tests to drive.
//
// Nothing here is a mock: the daemon is the same one Omaport ships with, and
// the assertions in rcclient_tests.cpp check the filesystem rather than
// rclone's own replies. Its config lives inside the temp dir, so the user's
// ~/.config/rclone/rclone.conf is never read, written or created.
class RcTestServer {
public:
    RcTestServer();
    ~RcTestServer();

    // False when rclone is not installed, so a suite can QSKIP honestly
    // instead of passing without having proved anything.
    static bool rcloneInstalled();

    // Boots the daemon and waits for it to answer rc/noop. Returns false with
    // `error()` set on failure.
    bool start();

    RcClient *client() const;
    RcDaemon *daemon() const { return m_daemon; }
    qint64 processId() const;
    QString error() const { return m_error; }

    // A writable directory inside the temp dir, created on demand.
    QString makeDir(const QString &name) const;
    // The rclone connection string addressing `path` through the built-in
    // local backend — the same shape bookmarks render to in phase 03.
    static QString localFs(const QString &path);

    QString root() const { return m_dir.path(); }

private:
    QTemporaryDir m_dir;
    RcDaemon *m_daemon = nullptr;
    QString m_error;
};
