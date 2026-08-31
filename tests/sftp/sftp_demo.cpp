// The end-to-end demo, against a real SFTP server: connect → browse → upload
// → download → edit → verify.
//
// This is Omaport's own code doing the work — the same RcDaemon, ListingModel,
// TransferModel and FileEditor the window drives — rather than a shell script
// calling rclone. Running rclone directly would prove rclone works, which was
// never in doubt.
//
// Driven by tests/sftp/demo.sh, which brings the server up around it. Not part
// of ./bin/test: that suite must stay runnable with no Docker.

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTextStream>

#include <functional>

#include "bookmarks.h"
#include "fileeditor.h"
#include "listing.h"
#include "rcdaemon.h"
#include "transfers.h"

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

QByteArray sha256(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return hash.result().toHex();
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 5) {
        out << "usage: sftp_demo <host> <port> <user> <key-file>\n";
        return 2;
    }

    Bookmark bookmark;
    bookmark.type = QStringLiteral("sftp");
    bookmark.host = args.at(1);
    bookmark.port = args.at(2).toInt();
    bookmark.user = args.at(3);
    bookmark.path = QStringLiteral("/upload");
    // Key-based auth: no password anywhere in this demo, and the key file is a
    // setting rather than a secret, so it travels in options like any other.
    bookmark.options.insert(QStringLiteral("key_file"), args.at(4));
    bookmark.options.insert(QStringLiteral("known_hosts_file"), QString());

    step(QStringLiteral("Starting the rclone engine"));
    RcDaemon daemon;
    daemon.start();
    if (!waitFor([&daemon] { return daemon.isReady(); }, 30000))
        return fail(QStringLiteral("rclone rcd did not come up: ") + daemon.message());
    say(QStringLiteral("rcd ready"));

    const QString fs = bookmarks::connectionString(bookmark);
    if (fs.isEmpty())
        return fail(QStringLiteral("no connection string for this bookmark"));
    say(QStringLiteral("connection string: %1").arg(fs));

    // ── Connect and browse ──────────────────────────────────────────────
    step(QStringLiteral("Connecting and listing /upload"));
    ListingModel listing;
    listing.setClient(daemon.client());
    listing.load(fs, QString());
    if (!waitFor([&listing] { return !listing.isLoading(); }, 60000))
        return fail(QStringLiteral("the listing never finished"));
    if (!listing.error().isEmpty())
        return fail(QStringLiteral("listing failed: ") + listing.error());
    say(QStringLiteral("%1 entries").arg(listing.count()));
    for (int row = 0; row < listing.count(); ++row) {
        say(QStringLiteral("  %1  %2")
                .arg(listing.entry(row).isDir ? QStringLiteral("dir ")
                                              : QStringLiteral("file"),
                     listing.entry(row).name));
    }

    // ── Upload ──────────────────────────────────────────────────────────
    step(QStringLiteral("Uploading a file"));
    QTemporaryDir workspace;
    if (!workspace.isValid())
        return fail(QStringLiteral("no temp directory"));

    const QString localPath = workspace.filePath(QStringLiteral("omaport-demo.txt"));
    {
        QFile file(localPath);
        if (!file.open(QIODevice::WriteOnly))
            return fail(QStringLiteral("could not write the local file"));
        file.write("uploaded by omaport\n");
    }
    const QByteArray uploadedDigest = sha256(localPath);

    TransferModel transfers;
    transfers.setClient(daemon.client());
    transfers.setDefaultPolicy(QStringLiteral("overwrite"));
    const QString uploadBatch = transfers.enqueueUpload(localPath, fs, QString());
    if (uploadBatch.isEmpty())
        return fail(QStringLiteral("the upload was not queued"));
    if (!waitFor([&transfers] { return !transfers.isBusy() && transfers.count() > 0; }))
        return fail(QStringLiteral("the upload never finished"));
    if (transfers.at(0).state != transfers::Complete)
        return fail(QStringLiteral("upload failed: ") + transfers.at(0).error);
    say(QStringLiteral("uploaded %1").arg(QFileInfo(localPath).fileName()));

    listing.refresh();
    if (!waitFor([&listing] { return !listing.isLoading(); }))
        return fail(QStringLiteral("the refresh never finished"));
    if (listing.rowOfName(QStringLiteral("omaport-demo.txt")) < 0)
        return fail(QStringLiteral("the uploaded file is not in the listing"));
    say(QStringLiteral("it is in the listing"));

    // ── Download ────────────────────────────────────────────────────────
    step(QStringLiteral("Downloading it back"));
    const QString downloadDir = workspace.filePath(QStringLiteral("down"));
    QDir().mkpath(downloadDir);
    transfers.clearFinished();
    transfers.enqueueDownload(fs, QStringLiteral("omaport-demo.txt"),
                              QStringLiteral("omaport-demo.txt"), false, downloadDir);
    if (!waitFor([&transfers] { return !transfers.isBusy() && transfers.count() > 0; }))
        return fail(QStringLiteral("the download never finished"));
    if (transfers.at(0).state != transfers::Complete)
        return fail(QStringLiteral("download failed: ") + transfers.at(0).error);

    const QString roundTripped =
        QDir(downloadDir).filePath(QStringLiteral("omaport-demo.txt"));
    if (sha256(roundTripped) != uploadedDigest)
        return fail(QStringLiteral("the round trip changed the bytes"));
    say(QStringLiteral("byte-for-byte identical (sha256 %1…)")
            .arg(QString::fromLatin1(uploadedDigest.left(16))));

    // ── Edit ────────────────────────────────────────────────────────────
    step(QStringLiteral("Editing it in $EDITOR and saving"));
    FileEditor editor;
    editor.setTransfers(&transfers);
    bool uploadOk = false;
    bool uploadDone = false;
    QString uploadError;
    QObject::connect(&editor, &FileEditor::uploadFinished,
                     [&](bool ok, const QString &error) {
                         uploadOk = ok;
                         uploadError = error;
                         uploadDone = true;
                     });
    QObject::connect(&editor, &FileEditor::failed,
                     [&](const QString &message, const QString &) {
                         uploadError = message;
                         uploadDone = true;
                     });

    editor.open(fs, QStringLiteral("omaport-demo.txt"));
    if (!waitFor([&uploadDone] { return uploadDone; }, 90000))
        return fail(QStringLiteral("the edit never came back"));
    if (!uploadOk)
        return fail(QStringLiteral("the edit failed: ") + uploadError);
    say(QStringLiteral("saved and uploaded"));
    editor.close();

    // ── Verify ──────────────────────────────────────────────────────────
    step(QStringLiteral("Reading the remote file back"));
    const QString verifyDir = workspace.filePath(QStringLiteral("verify"));
    QDir().mkpath(verifyDir);
    transfers.clearFinished();
    transfers.enqueueDownload(fs, QStringLiteral("omaport-demo.txt"),
                              QStringLiteral("omaport-demo.txt"), false, verifyDir);
    if (!waitFor([&transfers] { return !transfers.isBusy() && transfers.count() > 0; }))
        return fail(QStringLiteral("the verification download never finished"));
    if (transfers.at(0).state != transfers::Complete)
        return fail(QStringLiteral("verification download failed: ")
                    + transfers.at(0).error);

    QFile verified(QDir(verifyDir).filePath(QStringLiteral("omaport-demo.txt")));
    if (!verified.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("could not read the verified copy"));
    const QByteArray contents = verified.readAll();
    out << "   remote now holds:\n";
    for (const QByteArray &line : contents.split('\n')) {
        if (!line.isEmpty())
            out << "     | " << line << "\n";
    }
    if (!contents.contains("edited on the remote"))
        return fail(QStringLiteral("the edit did not reach the server"));

    out << "\nOK — connect, browse, upload, download, edit and verify all "
           "against real SFTP.\n"
        << Qt::flush;
    return 0;
}
