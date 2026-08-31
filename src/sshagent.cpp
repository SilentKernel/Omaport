#include "sshagent.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QStringList>

namespace {

// Long enough for a local socket on a loaded machine, short enough that five
// dead candidates cannot delay startup noticeably. A path with nothing behind
// it fails immediately with ENOENT or ECONNREFUSED and never waits at all.
constexpr int kProbeTimeoutMs = 150;

QStringList candidates(const sshagent::Locations &locations) {
    QStringList paths;

    if (!locations.envSocket.isEmpty())
        paths.append(locations.envSocket);

    if (!locations.home.isEmpty())
        paths.append(QDir(locations.home).filePath(QStringLiteral(".1password/agent.sock")));

    if (!locations.runtimeDir.isEmpty()) {
        const QDir runtime(locations.runtimeDir);
        // systemd's own ssh-agent.service...
        paths.append(runtime.filePath(QStringLiteral("ssh-agent.socket")));
        // ...gnome-keyring's...
        paths.append(runtime.filePath(QStringLiteral("keyring/ssh")));
        // ...and gcr's, which took it over on newer installs.
        paths.append(runtime.filePath(QStringLiteral("gcr/ssh")));
    }

    return paths;
}

} // namespace

sshagent::Locations sshagent::Locations::fromEnvironment() {
    Locations locations;
    locations.envSocket = qEnvironmentVariable("SSH_AUTH_SOCK");
    locations.home = QDir::homePath();
    locations.runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return locations;
}

bool sshagent::isLiveSocket(const QString &path) {
    if (path.isEmpty())
        return false;

    // symLinkTarget resolution is what QFileInfo does by default, so a
    // dangling symlink reports as absent here rather than as a socket.
    const QFileInfo info(path);
    if (!info.exists() || info.isDir() || info.isFile())
        return false;

    // The file-type check above is a cheap filter, not the answer: a socket
    // file outlives the process that made it. Only a successful connect
    // distinguishes a live agent from a stale inode.
    QLocalSocket socket;
    socket.connectToServer(path);
    const bool live = socket.waitForConnected(kProbeTimeoutMs);
    socket.abort();
    return live;
}

QString sshagent::discover(const Locations &locations) {
    const QStringList paths = candidates(locations);
    for (const QString &path : paths) {
        if (isLiveSocket(path))
            return path;
    }
    return {};
}

QString sshagent::socketPath() {
    // Resolved once: the session's agent cannot appear or vanish under us
    // without the session itself restarting, and the probe is not free.
    static const QString path = discover(Locations::fromEnvironment());
    return path;
}

QString sshagent::explain(const QString &rcloneMessage, bool agentFound) {
    // rclone's text, verbatim from the sftp backend:
    //   couldn't connect to ssh-agent: SSH agent requested but
    //   SSH_AUTH_SOCK not-specified
    // Match on the two halves that identify it rather than the whole
    // sentence, which rclone is free to reword.
    const bool aboutTheAgent =
        rcloneMessage.contains(QStringLiteral("ssh-agent"), Qt::CaseInsensitive)
        || rcloneMessage.contains(QStringLiteral("SSH agent"), Qt::CaseInsensitive)
        || rcloneMessage.contains(QStringLiteral("SSH_AUTH_SOCK"));
    if (!aboutTheAgent)
        return rcloneMessage;

    if (agentFound) {
        // We handed rclone a live socket and it still could not authenticate,
        // so the agent is running and simply holds nothing this server wants.
        return QCoreApplication::translate(
            "sshagent",
            "The SSH agent had no key this server accepts. Add one with "
            "`ssh-add`, or edit the bookmark and point it at a key file.");
    }

    return QCoreApplication::translate(
        "sshagent",
        "No SSH agent is running, so there was no key to offer this server. "
        "Start one — ssh-agent, gnome-keyring or 1Password — or edit the "
        "bookmark and point it at a key file.");
}
