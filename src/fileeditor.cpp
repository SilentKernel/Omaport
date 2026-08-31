#include "fileeditor.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

#include "navigator.h"
#include "transfers.h"

namespace {

// Long enough that a save-save is one upload, short enough that a save feels
// like it took effect immediately.
constexpr int kDefaultDebounceMs = 300;

// Editors that draw on a tty. Launched from a GUI process they need a terminal
// wrapped round them; launched from anywhere they must not be run detached and
// forgotten.
bool matchesTerminalEditor(const QString &name) {
    static const QStringList known = {
        QStringLiteral("nvim"),  QStringLiteral("vim"),   QStringLiteral("vi"),
        QStringLiteral("nano"),  QStringLiteral("hx"),    QStringLiteral("helix"),
        QStringLiteral("micro"), QStringLiteral("kak"),   QStringLiteral("emacs"),
        QStringLiteral("ed"),    QStringLiteral("joe"),   QStringLiteral("pico"),
    };
    return known.contains(name);
}

// How a terminal wants the command it should run. There is no single
// convention: xdg-terminal-exec takes it straight after `--`, kitty and foot
// take it with no separator at all, wezterm wants a subcommand first, and the
// rest take `-e`. Getting this wrong means a terminal that opens empty, or one
// that never opens.
QStringList terminalCommandSeparator(const QString &program) {
    const QString name = QFileInfo(program).fileName();
    if (name == QLatin1String("xdg-terminal-exec"))
        return {QStringLiteral("--")};
    if (name == QLatin1String("kitty") || name == QLatin1String("foot"))
        return {};
    if (name == QLatin1String("wezterm"))
        return {QStringLiteral("start"), QStringLiteral("--")};
    // alacritty, ghostty, xterm, konsole, gnome-terminal and most others.
    return {QStringLiteral("-e")};
}

} // namespace

FileEditor::FileEditor(QObject *parent) : QObject(parent) {
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(kDefaultDebounceMs);
    connect(m_debounce, &QTimer::timeout, this, &FileEditor::maybeUpload);

    // A single write can fire both signals, and an editor that saves by
    // renaming fires only the directory one. Both land in the same place.
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
            &FileEditor::onFileEvent);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            &FileEditor::onFileEvent);
}

FileEditor::~FileEditor() {
    // The user's work outlives us: a temp directory is only ever removed by
    // finish(), which has already checked that the remote has the bytes.
    if (m_editor)
        m_editor->disconnect(this);
}

void FileEditor::setTransfers(TransferModel *transfers) {
    if (m_transfers)
        disconnect(m_transfers, nullptr, this, nullptr);
    m_transfers = transfers;
    if (m_transfers)
        connect(m_transfers, &TransferModel::transferFinished, this,
                &FileEditor::onTransferFinished);
}

int FileEditor::debounceInterval() const { return m_debounce->interval(); }

void FileEditor::setDebounceInterval(int milliseconds) {
    m_debounce->setInterval(qMax(0, milliseconds));
}

QString FileEditor::editRoot() {
    QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    return QDir(base).filePath(QStringLiteral("omaport/edit"));
}

bool FileEditor::isTerminalEditor(const QString &program) {
    return matchesTerminalEditor(QFileInfo(program).fileName());
}

QStringList FileEditor::terminalCommand() {
    const QString configured = qEnvironmentVariable("TERMINAL");
    if (!configured.isEmpty())
        return QProcess::splitCommand(configured);

    // Omarchy's own, then the rest of the usual suspects.
    for (const QString &candidate :
         {QStringLiteral("alacritty"), QStringLiteral("ghostty"), QStringLiteral("kitty"),
          QStringLiteral("foot"), QStringLiteral("wezterm"), QStringLiteral("xterm")}) {
        if (!QStandardPaths::findExecutable(candidate).isEmpty())
            return {candidate};
    }
    return {};
}

QStringList FileEditor::resolveEditorCommand(const QString &file) {
    QString configured = qEnvironmentVariable("VISUAL");
    if (configured.trimmed().isEmpty())
        configured = qEnvironmentVariable("EDITOR");

    if (configured.trimmed().isEmpty()) {
        // No preference expressed: whatever the desktop opens this type with.
        return {QStringLiteral("xdg-open"), file};
    }

    // `EDITOR="emacs -nw"` is a command line, not a program name.
    QStringList command = QProcess::splitCommand(configured);
    if (command.isEmpty())
        return {QStringLiteral("xdg-open"), file};

    if (isTerminalEditor(command.first())) {
        const QStringList terminal = terminalCommand();
        if (!terminal.isEmpty()) {
            QStringList wrapped = terminal;
            wrapped.append(terminalCommandSeparator(terminal.first()));
            wrapped.append(command);
            wrapped.append(file);
            return wrapped;
        }
    }

    command.append(file);
    return command;
}

void FileEditor::open(const QString &fs, const QString &remotePath) {
    if (m_active) {
        emit failed(tr("An edit of %1 is already open.").arg(m_fileName), m_localPath);
        return;
    }
    if (!m_transfers) {
        emit failed(tr("The transfer queue is not available."), QString());
        return;
    }

    const QString path = navigator::normalize(remotePath);
    const QString name = path.section(QLatin1Char('/'), -1);
    if (fs.isEmpty() || name.isEmpty()) {
        emit failed(tr("There is nothing there to edit."), QString());
        return;
    }

    // One directory per edit, so two files of the same name from two different
    // remotes cannot collide, and so cleaning up is one removal.
    const QString unique =
        QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    const QString directory = QDir(editRoot()).filePath(unique);
    if (!QDir().mkpath(directory)) {
        emit failed(tr("Could not create a working directory in %1.").arg(editRoot()),
                    QString());
        return;
    }

    m_fs = fs;
    m_remotePath = path;
    m_remoteDir = navigator::parent(path);
    m_fileName = name;
    m_tempDir = directory;
    m_localPath = QDir(directory).filePath(name);
    m_uploadedHash.clear();
    m_inFlightHash.clear();
    m_savePending = false;
    m_editorExited = false;
    m_keepTemp = false;
    m_active = true;
    emit activeChanged();

    setStatus(tr("Opening %1…").arg(name));
    beginDownload();
}

void FileEditor::beginDownload() {
    const QString batch = m_transfers->enqueueDownload(m_fs, m_remotePath, m_fileName,
                                                       false, m_tempDir);
    if (batch.isEmpty()) {
        fail(tr("Could not queue %1 for editing.").arg(m_fileName));
        return;
    }
    // An edit is an overwrite by definition — of the temp copy on the way down,
    // and of the original on the way back up. Neither should ever stop to ask.
    m_transfers->resolveBatch(batch, QStringLiteral("overwrite"));
    const QStringList ids = m_transfers->batchIds(batch);
    if (ids.isEmpty()) {
        fail(tr("Could not queue %1 for editing.").arg(m_fileName));
        return;
    }
    m_downloadId = ids.first();
}

void FileEditor::onDownloaded() {
    if (!QFileInfo::exists(m_localPath)) {
        fail(tr("%1 did not arrive in the working directory.").arg(m_fileName));
        return;
    }

    // What the remote holds right now. Every later upload is decided against
    // this, so an editor that changes nothing costs nothing.
    m_uploadedHash = fingerprint();
    rearmWatcher();
    launchEditor();
}

void FileEditor::launchEditor() {
    const QStringList command = resolveEditorCommand(m_localPath);
    m_editor = new QProcess(this);
    connect(m_editor, &QProcess::finished, this, &FileEditor::onEditorExited);
    connect(m_editor, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        // Never started, or died before it could: the file is still here and
        // the user is told where.
        if (m_active && !m_editorExited)
            fail(tr("Could not start the editor (%1).").arg(m_editor->errorString()));
    });

    setStatus(tr("Editing %1").arg(m_fileName));
    emit opened(m_localPath);
    m_editor->start(command.first(), command.mid(1));
}

void FileEditor::rearmWatcher() {
    // Re-added rather than assumed still watched: an editor that saves by
    // renaming leaves the watch pointing at an inode nobody will ever write to
    // again. The directory is watched for exactly that case.
    const QStringList watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);
    if (m_tempDir.isEmpty())
        return;
    m_watcher.addPath(m_tempDir);
    if (QFileInfo::exists(m_localPath))
        m_watcher.addPath(m_localPath);
}

void FileEditor::onFileEvent() {
    if (!m_active)
        return;
    rearmWatcher();
    // A burst of writes — and a rename is at least two events — is one upload.
    m_debounce->start();
}

QByteArray FileEditor::fingerprint() const {
    QFile file(m_localPath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return hash.result();
}

void FileEditor::maybeUpload() {
    if (!m_active || !m_transfers)
        return;
    if (!m_uploadId.isEmpty()) {
        // Already uploading: whatever this save contains will be picked up when
        // that one lands, and the last save always wins.
        m_savePending = true;
        return;
    }

    const QByteArray current = fingerprint();
    if (current.isEmpty()) {
        // Mid-rename, or gone: there is nothing to upload yet. The next event
        // brings us back here.
        return;
    }
    if (current == m_uploadedHash)
        return;

    const QString batch = m_transfers->enqueueUpload(m_localPath, m_fs, m_remoteDir);
    if (batch.isEmpty()) {
        fail(tr("Could not queue the edit of %1 for upload.").arg(m_fileName));
        return;
    }
    m_transfers->resolveBatch(batch, QStringLiteral("overwrite"));
    const QStringList ids = m_transfers->batchIds(batch);
    if (ids.isEmpty()) {
        fail(tr("Could not queue the edit of %1 for upload.").arg(m_fileName));
        return;
    }

    m_uploadId = ids.first();
    m_inFlightHash = current;
    m_savePending = false;
    setStatus(tr("Uploading %1…").arg(m_fileName));
    emit uploadStarted();
}

void FileEditor::onTransferFinished(const QString &id, int state, const QString &error) {
    if (!m_active)
        return;
    const bool ok = state == transfers::Complete;

    if (id == m_downloadId) {
        m_downloadId.clear();
        if (!ok) {
            fail(error.isEmpty() ? tr("Could not download %1 for editing.").arg(m_fileName)
                                 : error);
            return;
        }
        onDownloaded();
        return;
    }

    if (id != m_uploadId)
        return;
    m_uploadId.clear();

    if (ok) {
        m_uploadedHash = m_inFlightHash;
        setStatus(tr("Editing %1").arg(m_fileName));
        emit uploadFinished(true, QString());
    } else {
        // The remote does not have this edit, so the temp file is the only copy
        // of it there is. It stays, and the message says where.
        m_keepTemp = true;
        emit uploadFinished(false, error);
        emit failed(error.isEmpty()
                        ? tr("Could not upload the edit of %1.").arg(m_fileName)
                        : error,
                    m_localPath);
        setStatus(tr("The edit of %1 is still at %2").arg(m_fileName, m_localPath));
    }
    m_inFlightHash.clear();

    if (m_savePending) {
        m_savePending = false;
        maybeUpload();
        return;
    }
    if (m_editorExited && m_uploadId.isEmpty())
        finish();
}

void FileEditor::onEditorExited() {
    m_editorExited = true;
    // An editor can write the file and exit well inside the debounce window.
    // Checking the hash once more here is what makes that edit arrive rather
    // than be thrown away with the temp directory.
    m_debounce->stop();
    maybeUpload();
    if (m_uploadId.isEmpty())
        finish();
}

void FileEditor::finish() {
    if (!m_active)
        return;

    m_debounce->stop();
    const QStringList watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);

    const QString kept = m_localPath;
    const bool keep = m_keepTemp;
    if (!keep && !m_tempDir.isEmpty())
        QDir(m_tempDir).removeRecursively();

    if (m_editor) {
        m_editor->disconnect(this);
        m_editor->deleteLater();
        m_editor = nullptr;
    }

    m_active = false;
    m_downloadId.clear();
    m_uploadId.clear();
    m_savePending = false;
    if (!keep) {
        m_localPath.clear();
        m_tempDir.clear();
        setStatus(QString());
    } else {
        setStatus(tr("The edit of %1 is still at %2").arg(m_fileName, kept));
    }
    emit activeChanged();
    emit closed();
}

void FileEditor::close() {
    if (!m_active)
        return;
    m_editorExited = true;
    finish();
}

void FileEditor::fail(const QString &message) {
    m_keepTemp = QFileInfo::exists(m_localPath);
    emit failed(message, m_keepTemp ? m_localPath : QString());
    m_editorExited = true;
    finish();
}

void FileEditor::setStatus(const QString &status) {
    if (m_status == status)
        return;
    m_status = status;
    emit statusChanged();
}
