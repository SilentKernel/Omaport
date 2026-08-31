#pragma once

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;
class QTimer;
class TransferModel;

// Cyberduck's "Edit" — a remote file opened in the editor you already use, and
// re-uploaded every time you save it.
//
// The round trip is: download to a private temp directory (keeping the original
// file name so the editor picks the right syntax highlighting), launch $EDITOR
// on it, watch the file, and re-upload whenever its contents actually change.
// Both legs go through the transfer queue, so an edit of a large file shows the
// same progress row as any other transfer.
//
// Two details are what make this reliable rather than nearly-working:
//
//  * The watcher watches the **directory** as well as the file, and re-arms
//    after every event, because vim (and every editor that saves by writing a
//    temp file and renaming it over the target) destroys the inode a naive
//    file watch is holding — the same re-arm the theme watcher does.
//  * An upload is decided by the file's **content hash**, not by the watcher
//    firing. A watcher event that changed nothing uploads nothing, an editor
//    that exits without saving uploads nothing, and an editor that writes and
//    exits inside the debounce window still uploads, because the hash is
//    checked one last time when the editor quits.
class FileEditor : public QObject {
    Q_OBJECT
    // True from the moment a download starts until the temp directory is gone.
    Q_PROPERTY(bool active READ isActive NOTIFY activeChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY activeChanged)
    Q_PROPERTY(QString localPath READ localPath NOTIFY activeChanged)
    // One line for the status bar: "Opening report.txt…", "Uploading report.txt…".
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    explicit FileEditor(QObject *parent = nullptr);
    ~FileEditor() override;

    // The queue both legs are run through. Not owned.
    void setTransfers(TransferModel *transfers);

    bool isActive() const { return m_active; }
    QString fileName() const { return m_fileName; }
    QString localPath() const { return m_localPath; }
    QString status() const { return m_status; }

    // Where edits are staged: $XDG_RUNTIME_DIR/omaport/edit, falling back to
    // the temp directory when the runtime dir is not set. Public so a session
    // can be checked to have left nothing behind.
    static QString editRoot();

    // The command line to open `file` with, resolved the way a terminal user
    // expects: $VISUAL, then $EDITOR, then the desktop default. A terminal
    // editor is wrapped in a terminal, because a bare `nvim` started from a GUI
    // process has no tty to draw on. Pure, and reads only the environment, so
    // it is testable without launching anything.
    static QStringList resolveEditorCommand(const QString &file);
    static bool isTerminalEditor(const QString &program);
    // $TERMINAL, else the first terminal Omarchy ships that is on PATH. Empty
    // when none is found, in which case the editor is run directly and gets
    // whatever tty it inherits.
    static QStringList terminalCommand();

    // Downloads `remotePath` and opens it. One file at a time: a second call
    // while an edit is live is refused rather than silently replacing it.
    Q_INVOKABLE void open(const QString &fs, const QString &remotePath);
    // Stops watching, waits for nothing, and cleans up. Called when the browser
    // disconnects; the editor process is left alone to be closed by its owner.
    Q_INVOKABLE void close();

    // How long a save waits for another one before it becomes an upload. The
    // setter exists so tests can prove the debounce rather than sleep through
    // the real one.
    int debounceInterval() const;
    void setDebounceInterval(int milliseconds);

signals:
    void activeChanged();
    void statusChanged();
    // The file is on disk and the editor has been launched.
    void opened(const QString &localPath);
    void uploadStarted();
    void uploadFinished(bool ok, const QString &error);
    // The edit could not be completed. `keptPath` is where the user's work
    // still is — empty only when there was nothing to keep.
    void failed(const QString &message, const QString &keptPath);
    // The session is over and the temp directory is gone.
    void closed();

private:
    void beginDownload();
    void onDownloaded();
    void launchEditor();
    void rearmWatcher();
    void onFileEvent();
    // Hashes the file and uploads only if that hash is new. The single place
    // that decides whether a save is a transfer.
    void maybeUpload();
    void onTransferFinished(const QString &id, int state, const QString &error);
    void onEditorExited();
    void finish();
    void setStatus(const QString &status);
    void fail(const QString &message);

    QByteArray fingerprint() const;

    TransferModel *m_transfers = nullptr;
    QFileSystemWatcher m_watcher;
    QTimer *m_debounce = nullptr;
    QProcess *m_editor = nullptr;

    QString m_fs;
    QString m_remotePath;
    QString m_remoteDir;
    QString m_fileName;
    QString m_tempDir;
    QString m_localPath;
    QString m_status;
    bool m_active = false;

    // The transfer we are waiting on, and which leg it is.
    QString m_downloadId;
    QString m_uploadId;
    // The hash of what the remote is known to hold, and the hash the upload in
    // flight will make that true of.
    QByteArray m_uploadedHash;
    QByteArray m_inFlightHash;

    // A save that arrived while an upload was already running.
    bool m_savePending = false;
    bool m_editorExited = false;
    // Set by any failure: the temp directory then survives so the user's work
    // does too.
    bool m_keepTemp = false;
};
