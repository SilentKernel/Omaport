#pragma once

#include <QString>

// Finding the SSH agent when the session did not hand us one.
//
// `SSH_AUTH_SOCK` is exported by the user's shell profile, so a terminal-
// started Omaport inherits it and a launcher-started one does not. rclone's
// sftp backend contacts an agent by itself when a remote names no `pass`,
// `key_file`, `key_pem` or `ask_password` — it simply needs to be told where
// the socket is. So this is not authentication code: it is the search.
namespace sshagent {

// The roots the search runs against. A struct rather than five getenv() calls
// so a test can point the whole search at a QTemporaryDir and never depend on
// the developer's own agent.
struct Locations {
    // $SSH_AUTH_SOCK. Respected first when set: the user chose it.
    QString envSocket;
    // $HOME, for 1Password's agent.
    QString home;
    // $XDG_RUNTIME_DIR, where systemd, gnome-keyring and gcr put theirs.
    QString runtimeDir;

    static Locations fromEnvironment();
};

// Connectable, not merely present. A stale socket file left behind by a dead
// agent is the exact failure this unit exists to avoid: handing rclone such a
// path fails as badly as handing it nothing. A dangling symlink, a regular
// file and a directory all answer false rather than crash.
//
// Connecting is proof enough — we never speak the agent protocol, and never
// write a byte, so no agent that asks for approval is disturbed.
bool isLiveSocket(const QString &path);

// The first live agent socket among the candidates, or an empty string.
// Order: $SSH_AUTH_SOCK, 1Password, systemd's ssh-agent.service,
// gnome-keyring, gcr. Never throws.
QString discover(const Locations &locations);

// discover() against the real environment, resolved once per process. The
// answer cannot change without the session restarting, and the search is not
// free.
QString socketPath();

// rclone's ssh-agent complaint, in the app's own voice. The raw text names a
// variable and no remedy; this names the remedy. Any other message comes back
// untouched — rclone's words about a path or a permission are better than
// anything we would write over them.
QString explain(const QString &rcloneMessage, bool agentFound);

} // namespace sshagent
