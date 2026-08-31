// The bug this phase exists for, against a real SFTP server: an
// agent-authenticated bookmark opened by a process that never read a shell
// profile — which is what the Omarchy launcher starts.
//
// It is Omaport's own code doing the work: sshagent finds the socket, RcDaemon
// hands it to the child, ListingModel asks rclone for the directory. Nothing
// here sets SSH_AUTH_SOCK; agent-demo.sh deliberately runs this with the
// variable unset and the agent parked where discovery has to find it.
//
// Not part of ./bin/test — it needs Docker and a live ssh-agent.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTextStream>

#include <functional>

#include "bookmarks.h"
#include "listing.h"
#include "rcdaemon.h"
#include "sshagent.h"

namespace {

QTextStream out(stdout);

void step(const QString &message) { out << "\n── " << message << "\n" << Qt::flush; }
void say(const QString &message) { out << "   " << message << "\n" << Qt::flush; }

int fail(const QString &message) {
    out << "\nFAILED: " << message << "\n" << Qt::flush;
    return 1;
}

bool waitFor(const std::function<bool()> &done, int timeoutMs = 60000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 4) {
        out << "usage: agent_demo <host> <port> <user> [--expect-no-agent]\n";
        return 2;
    }
    const bool expectNoAgent = args.contains(QStringLiteral("--expect-no-agent"));

    step(QStringLiteral("The environment this process was started in"));
    say(QStringLiteral("SSH_AUTH_SOCK=%1")
            .arg(qEnvironmentVariableIsEmpty("SSH_AUTH_SOCK")
                     ? QStringLiteral("(not set — as under the launcher)")
                     : qEnvironmentVariable("SSH_AUTH_SOCK")));
    if (!qEnvironmentVariableIsEmpty("SSH_AUTH_SOCK"))
        return fail(QStringLiteral("SSH_AUTH_SOCK is set, so this proves nothing"));

    step(QStringLiteral("Looking for an agent"));
    const QString socket = sshagent::socketPath();
    say(socket.isEmpty() ? QStringLiteral("none found") : socket);
    if (expectNoAgent && !socket.isEmpty())
        return fail(QStringLiteral("an agent was found where there should be none"));
    if (!expectNoAgent && socket.isEmpty())
        return fail(QStringLiteral("no agent socket was found"));

    step(QStringLiteral("Starting the rclone engine"));
    RcDaemon daemon;
    daemon.start();
    if (!waitFor([&daemon] { return daemon.isReady(); }, 30000))
        return fail(QStringLiteral("rclone rcd did not come up: ") + daemon.message());
    say(QStringLiteral("rcd ready, pid %1").arg(daemon.processId()));
    say(QStringLiteral("the child was told: SSH_AUTH_SOCK=%1")
            .arg(daemon.sshAuthSock().isEmpty() ? QStringLiteral("(nothing)")
                                                : daemon.sshAuthSock()));

    // No pass, no key_file: exactly the bookmark that made rclone say
    // "SSH agent requested but SSH_AUTH_SOCK not-specified".
    Bookmark bookmark;
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = args.at(1);
    bookmark.port = args.at(2).toInt();
    bookmark.user = args.at(3);
    bookmark.path = QStringLiteral("/upload");
    bookmark.auth = Bookmark::Agent;
    bookmark.options.insert(QStringLiteral("known_hosts_file"), QString());

    const QString fs = bookmarks::connectionString(bookmark);
    say(QStringLiteral("connection string: %1").arg(fs));
    if (fs.contains(QStringLiteral("pass=")) || fs.contains(QStringLiteral("key_file")))
        return fail(QStringLiteral("this is not an agent-authenticated remote"));

    step(QStringLiteral("Connecting and listing /upload"));
    ListingModel listing;
    listing.setClient(daemon.client());
    listing.load(fs, QString());
    if (!waitFor([&listing] { return !listing.isLoading(); }, 60000))
        return fail(QStringLiteral("the listing never finished"));

    if (expectNoAgent) {
        // The other half of the phase: with no agent anywhere, the user must
        // get a sentence rather than the name of an environment variable.
        if (listing.error().isEmpty())
            return fail(QStringLiteral("the listing succeeded with no agent at all"));
        say(QStringLiteral("rclone said: %1").arg(listing.error()));
        const QString explained = sshagent::explain(listing.error(), false);
        say(QStringLiteral("Omaport says: %1").arg(explained));
        if (explained == listing.error())
            return fail(QStringLiteral("the message was not rewritten"));
        if (explained.contains(QStringLiteral("SSH_AUTH_SOCK")))
            return fail(QStringLiteral("the message still names a variable"));
        out << "\nPASSED: no agent, and a sentence that says what to do.\n" << Qt::flush;
        return 0;
    }

    if (!listing.error().isEmpty())
        return fail(QStringLiteral("listing failed: ") + listing.error());
    say(QStringLiteral("%1 entries").arg(listing.count()));
    for (int row = 0; row < listing.count(); ++row) {
        say(QStringLiteral("  %1  %2")
                .arg(listing.entry(row).isDir ? QStringLiteral("dir ")
                                              : QStringLiteral("file"),
                     listing.entry(row).name));
    }

    out << "\nPASSED: an agent-authenticated SFTP bookmark opened with no "
           "SSH_AUTH_SOCK in this process.\n"
        << Qt::flush;
    return 0;
}
