#include "backend.h"

#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QTimer>

#include "rcclient.h"
#include "rcdaemon.h"
#include "sshagent.h"

namespace {

QVariantMap protocolToMap(const Protocol &protocol) {
    QVariantMap map;
    map.insert(QStringLiteral("id"), protocol.id);
    map.insert(QStringLiteral("type"), protocol.type);
    map.insert(QStringLiteral("name"), protocol.name);
    map.insert(QStringLiteral("defaultPort"), protocol.defaultPort);
    map.insert(QStringLiteral("connectable"), protocol.isConnectable());
    map.insert(QStringLiteral("note"), protocol.note);
    map.insert(QStringLiteral("hostLabel"), protocol.hostLabel);
    map.insert(QStringLiteral("userLabel"), protocol.userLabel);
    map.insert(QStringLiteral("passLabel"), protocol.passLabel);

    // One boolean per field, so a QML binding reads as `protocol.hasHost`
    // rather than as bit arithmetic.
    map.insert(QStringLiteral("hasHost"), protocol.has(Protocol::Host));
    map.insert(QStringLiteral("hasPort"), protocol.has(Protocol::Port));
    map.insert(QStringLiteral("hasUser"), protocol.has(Protocol::User));
    map.insert(QStringLiteral("hasPassword"), protocol.has(Protocol::Password));
    map.insert(QStringLiteral("hasPath"), protocol.has(Protocol::Path));
    map.insert(QStringLiteral("hasRegion"), protocol.has(Protocol::Region));
    map.insert(QStringLiteral("hasEndpoint"), protocol.has(Protocol::Endpoint));
    map.insert(QStringLiteral("hasProvider"), protocol.has(Protocol::Provider));
    map.insert(QStringLiteral("hasServiceAccount"), protocol.has(Protocol::ServiceAccount));
    map.insert(QStringLiteral("hasKeyFile"), protocol.has(Protocol::KeyFile));
    return map;
}

// How long an upload's refresh waits for its neighbours. Long enough that a
// multi-file drop finishing in a burst is one listing, short enough that the
// file appears while the eye is still on the queue.
constexpr int UploadRefreshDelayMs = 250;

} // namespace

Backend::Backend(QObject *parent)
    : QObject(parent), m_theme(new Theme(this)), m_settings(new Settings(this)),
      m_rclone(new RcDaemon(this)),
      m_keychain(new Keychain(this)), m_bookmarks(new BookmarkModel(this)),
      m_connector(new Connector(m_bookmarks, m_keychain, m_rclone, this)),
      m_bookmarkExport(new BookmarkExport(m_bookmarks, m_keychain, this)),
      m_navigator(new Navigator(this)), m_listing(new ListingModel(this)),
      m_localPane(new LocalPane(this)),
      m_transfers(new TransferModel(this)), m_fileInfo(new FileInfo(this)),
      m_fileEditor(new FileEditor(this)), m_folderPicker(new FolderPicker(this)) {
    // Menus, tooltips and anything else Qt builds outside the window's item
    // tree read the application font rather than inheriting ours, so the
    // omarchy text size has to reach QGuiApplication too — and again whenever
    // `omarchy display text size` moves it.
    const auto applyFontSize = [this] {
        QFont font = QGuiApplication::font();
        font.setPixelSize(m_theme->baseFontSize());
        QGuiApplication::setFont(font);
    };
    connect(m_theme, &Theme::typographyChanged, this, applyFontSize);
    applyFontSize();

    // One signal drives the whole engine strip in QML, so every state change
    // the user can see funnels through it.
    connect(m_rclone, &RcDaemon::availableChanged, this, &Backend::rcloneChanged);
    connect(m_rclone, &RcDaemon::readyChanged, this, &Backend::rcloneChanged);
    connect(m_rclone, &RcDaemon::messageChanged, this, &Backend::rcloneChanged);

    // The client outlives every respawn — RcDaemon re-points it at the new
    // port rather than replacing it — so this is handed over exactly once.
    m_listing->setClient(m_rclone->client());
    m_localPane->setClient(m_rclone->client());
    m_transfers->setClient(m_rclone->client());
    m_fileInfo->setClient(m_rclone->client());
    // Both legs of an edit are ordinary transfers, so an edit of a 200 MB file
    // gets the same progress row as any other download.
    m_fileEditor->setTransfers(m_transfers);

    // "Download to…": the chooser answers once, the download it was opened for
    // goes there, and the choice becomes the default for the rest of the
    // session — picking the same folder twice in a row is not a feature.
    connect(m_folderPicker, &FolderPicker::folderChosen, this, [this](const QString &path) {
        const QVariantList rows = m_pendingDownloadRows;
        const bool forPreference = m_choosingDefaultFolder;
        const bool forLocalPane = m_choosingLocalFolder;
        m_pendingDownloadRows.clear();
        m_choosingDefaultFolder = false;
        m_choosingLocalFolder = false;
        // The local pane's own chooser answers to the pane and to nothing
        // else: it is where you are looking, not where downloads go.
        if (forLocalPane) {
            m_localPane->openFolder(path);
            return;
        }
        // Opened from Preferences: the choice is written down. Opened from
        // "Download to…": it is this session's default and nothing more.
        if (forPreference)
            m_settings->setDownloadFolder(path);
        m_transfers->setDownloadFolder(path);
        if (!rows.isEmpty())
            downloadRows(rows);
    });
    connect(m_folderPicker, &FolderPicker::cancelled, this, [this] {
        m_pendingDownloadRows.clear();
        m_choosingDefaultFolder = false;
        m_choosingLocalFolder = false;
    });
    connect(m_folderPicker, &FolderPicker::failed, this, [this](const QString &message) {
        m_pendingDownloadRows.clear();
        m_choosingDefaultFolder = false;
        m_choosingLocalFolder = false;
        emit transferMessage(message);
    });

    // A resolved connection is the only thing that opens the browser.
    connect(m_connector, &Connector::resolved, this,
            [this](const QString &bookmarkId, const QString &fs) {
                const Bookmark bookmark = m_bookmarks->byId(QUuid::fromString(bookmarkId));
                // An ad-hoc URL connection has no saved bookmark, so it must
                // not claim one: the View menu would otherwise write a
                // preference against an id that is not in the store.
                m_currentBookmarkId = bookmark.isValid() ? bookmarkId : QString();
                // Never `fs` as a fallback — it carries pass=… , and a window
                // title is the last place a password should turn up.
                m_currentTitle = bookmark.isValid() ? bookmark.displayName()
                                                    : m_pendingAdHocTitle;
                m_pendingAdHocTitle.clear();

                // Cleared first: setShowPermissions() re-fetches when it
                // changes, and without this that fetch would go out against
                // the *previous* connection.
                m_listing->clear();
                // Per-protocol default, overridden per bookmark: SFTP gets the
                // Permissions column without hunting for a menu item, and an
                // S3 bucket does not pay a request per object for it.
                m_listing->setShowPermissions(bookmark.isValid() && bookmark.wantsPermissions());
                // The bookmark's own directory is already baked into `fs`, so
                // the browser opens at the root of it.
                m_navigator->open(fs, QString(), m_currentTitle);
                emit connectionChanged();
            });
    connect(m_connector, &Connector::failed, this,
            [this](const QString &, const QString &message) {
                m_pendingAdHocTitle.clear();
                emit connectionFailed(message);
            });

    // One rule, in one place: wherever the navigator points, that is what the
    // listing shows.
    connect(m_navigator, &Navigator::pathChanged, this,
            [this] { m_listing->load(m_navigator->fs(), m_navigator->path()); });

    // An edit that could not be finished is not a transfer row's problem: it
    // has to say, in words, where the user's work still is.
    connect(m_fileEditor, &FileEditor::failed, this,
            [this](const QString &message, const QString &keptPath) {
                emit transferMessage(keptPath.isEmpty()
                                         ? message
                                         : tr("%1 Your edit is still at %2.")
                                               .arg(message, keptPath));
            });
    // A saved edit changes the file's size and time, so the row showing them is
    // stale the moment it lands.
    connect(m_fileEditor, &FileEditor::uploadFinished, this, [this](bool ok, const QString &) {
        if (ok)
            m_listing->refresh();
    });

    // An upload that lands in the directory the browser is showing has to show
    // up in it. Without this the file is on the server and not on screen, which
    // reads as a failed upload.
    //
    // The refresh is debounced rather than immediate: a ten-file drop finishes
    // as ten signals, and that has to cost one `operations/list`, not ten.
    m_uploadRefresh = new QTimer(this);
    m_uploadRefresh->setSingleShot(true);
    m_uploadRefresh->setInterval(UploadRefreshDelayMs);
    connect(m_uploadRefresh, &QTimer::timeout, this, [this] { m_listing->refresh(); });

    m_localRefresh = new QTimer(this);
    m_localRefresh->setSingleShot(true);
    m_localRefresh->setInterval(UploadRefreshDelayMs);
    connect(m_localRefresh, &QTimer::timeout, this,
            [this] { m_localPane->listing()->refresh(); });

    // One rule, both panes: a finished transfer refreshes whichever pane is
    // showing the directory it landed in. Which button started it does not
    // come into it — a download queued from the toolbar, from a drag or from
    // "Download to…" all count if they landed where you are looking.
    connect(m_transfers, &TransferModel::transferFinished, this,
            [this](const QString &id, int state, const QString &) {
                if (state != transfers::Complete)
                    return;
                const int row = m_transfers->rowOfId(id);
                if (row < 0)
                    return;
                const Transfer &transfer = m_transfers->at(row);

                // An upload lands in an `fs` + `remote` pair, which is exactly
                // how both navigators address a directory. Navigating away
                // mid-transfer must not pull the rug back, hence the compare.
                if (transfer.kind == transfers::Upload) {
                    if (transfer.dstFs == m_navigator->fs()
                            && navigator::parent(transfer.dstRemote) == m_navigator->path())
                        m_uploadRefresh->start();
                    if (transfer.dstFs == m_localPane->navigator()->fs()
                            && navigator::parent(transfer.dstRemote)
                                   == m_localPane->navigator()->path())
                        m_localRefresh->start();
                    return;
                }

                // A download lands in a local directory, which the transfer
                // already carries absolute in `destination`.
                if (QDir(transfer.destination) == QDir(m_localPane->directory()))
                    m_localRefresh->start();
            });

    // Preferences reach the models here and nowhere else, so there is exactly
    // one place to look when a setting does not seem to bite.
    const auto applyDownloadFolder = [this] {
        if (!m_settings->downloadFolder().isEmpty())
            m_transfers->setDownloadFolder(m_settings->downloadFolder());
    };
    const auto applyConcurrency = [this] {
        m_transfers->setConcurrencyLimit(m_settings->concurrentTransfers());
    };
    // Dotfiles are a property of "a file pane", not of "the remote", so the
    // preference reaches both.
    const auto applyHidden = [this] {
        m_listing->setShowHidden(m_settings->showHidden());
        m_localPane->listing()->setShowHidden(m_settings->showHidden());
    };
    // The shape the window was left in. Applied here, before the QML is
    // loaded, so a pane that was open last time is painted open on the first
    // frame rather than appearing a moment later.
    const auto applyLocalPaneVisible = [this] {
        m_localPane->setVisible(m_settings->localPaneVisible());
    };
    connect(m_settings, &Settings::downloadFolderChanged, this, applyDownloadFolder);
    connect(m_settings, &Settings::concurrentTransfersChanged, this, applyConcurrency);
    connect(m_settings, &Settings::showHiddenChanged, this, applyHidden);
    applyDownloadFolder();
    applyConcurrency();
    applyHidden();
    applyLocalPaneVisible();

    // Where the local pane opens: the folder it was last showing, or the
    // user's home the first time — and again whenever that folder has been
    // deleted, moved or made unreadable since. localpane::startingFolder()
    // is the whole of that rule.
    //
    // Deferred to the engine being ready, because a listing asked for before
    // rclone answers is an error bar rather than a directory.
    const auto openRememberedFolder = [this] {
        if (!m_rclone->isReady() || m_localPane->navigator()->isConnected())
            return;
        m_restoringLocalFolder = true;
        m_localPane->openFolder(localpane::startingFolder(m_settings->localFolder()));
        m_restoringLocalFolder = false;
    };
    connect(m_rclone, &RcDaemon::readyChanged, this, openRememberedFolder);

    // The folder is written down as the user moves, and not before: a
    // remembered folder that is merely unplugged today is still the folder
    // they chose, and must not be replaced by the fallback behind their back.
    connect(m_localPane, &LocalPane::directoryChanged, this, [this] {
        // Opening on the fallback is not a choice the user made: a folder on a
        // drive that is unplugged today has to still be there tomorrow.
        if (m_restoringLocalFolder)
            return;
        m_settings->setLocalFolder(m_localPane->directory());
    });

    // And Ctrl+L is written down the moment it is pressed, the same way. Not a
    // loop: both setters return early on a value that has not changed.
    connect(m_localPane, &LocalPane::visibleChanged, this,
            [this] { m_settings->setLocalPaneVisible(m_localPane->isVisible()); });

    m_bookmarks->load();
    m_rclone->start();
}

QString Backend::currentRemote() const {
    static const QRegularExpression secret(
        QStringLiteral("((?:pass|secret_access_key|key)=)[^,:]*"));
    // Never the password, not even in a label the user asked to see.
    return m_navigator->fs().isEmpty()
               ? QString()
               : QString(m_navigator->fs()).replace(secret, QStringLiteral("\\1***"));
}

void Backend::download(int row) {
    downloadRows({row});
}

void Backend::downloadTo(int row) {
    downloadRowsTo({row});
}

void Backend::downloadRows(const QVariantList &rows) {
    if (!m_navigator->isConnected()) {
        emit transferMessage(tr("Connect to a remote before downloading."));
        return;
    }
    // One batch for the whole selection: the overwrite prompt is a question
    // about a download, and a download of six files is one download.
    QVariantList entries;
    entries.reserve(rows.size());
    for (const QVariant &value : rows) {
        const QVariantMap entry = m_listing->get(value.toInt());
        if (!entry.isEmpty())
            entries.append(entry);
    }
    if (entries.isEmpty()) {
        emit transferMessage(tr("Select something to download first."));
        return;
    }
    m_transfers->enqueueDownloads(m_navigator->fs(), entries);
}

void Backend::downloadRowsTo(const QVariantList &rows) {
    QVariantList wanted;
    for (const QVariant &value : rows) {
        if (!m_listing->get(value.toInt()).isEmpty())
            wanted.append(value.toInt());
    }
    if (wanted.isEmpty()) {
        emit transferMessage(tr("Select something to download first."));
        return;
    }
    m_pendingDownloadRows = wanted;
    m_folderPicker->chooseFolder(tr("Download to"), m_transfers->downloadFolder());
}

void Backend::upload(const QVariantList &paths) {
    if (!m_navigator->isConnected()) {
        emit transferMessage(tr("Connect to a remote before uploading."));
        return;
    }
    if (m_transfers->enqueueUploads(paths, m_navigator->fs(), m_navigator->path()).isEmpty())
        emit transferMessage(tr("Nothing there to upload."));
}

void Backend::uploadLocalRows(const QVariantList &rows) {
    if (!m_navigator->isConnected()) {
        emit transferMessage(tr("Connect to a remote before uploading."));
        return;
    }
    const QVariantList paths = m_localPane->pathsFor(rows);
    if (paths.isEmpty()) {
        emit transferMessage(tr("Select something in the local pane to upload."));
        return;
    }
    if (m_transfers->enqueueUploads(paths, m_navigator->fs(), m_navigator->path()).isEmpty())
        emit transferMessage(tr("Nothing there to upload."));
}

void Backend::downloadRowsToLocal(const QVariantList &rows) {
    if (!m_navigator->isConnected()) {
        emit transferMessage(tr("Connect to a remote before downloading."));
        return;
    }
    QVariantList entries;
    entries.reserve(rows.size());
    for (const QVariant &value : rows) {
        const QVariantMap entry = m_listing->get(value.toInt());
        if (!entry.isEmpty())
            entries.append(entry);
    }
    if (entries.isEmpty()) {
        emit transferMessage(tr("Select something to download first."));
        return;
    }
    m_transfers->enqueueDownloads(m_navigator->fs(), entries, m_localPane->directory());
}

void Backend::copyIntoLocal(const QVariantList &paths) {
    // The local pane's own `fs` and `path`, so this is an ordinary upload with
    // `:local:` on both ends — and so the same refresh rule notices it.
    if (m_transfers
            ->enqueueUploads(paths, m_localPane->navigator()->fs(),
                             m_localPane->navigator()->path())
            .isEmpty())
        emit transferMessage(tr("Nothing there to copy."));
}

void Backend::chooseLocalFolder() {
    m_choosingLocalFolder = true;
    m_folderPicker->chooseFolder(tr("Open folder"), m_localPane->directory());
}

void Backend::showInfo(int row) {
    const QVariantMap entry = m_listing->get(row);
    if (!m_navigator->isConnected() || entry.isEmpty()) {
        m_fileInfo->clear();
        return;
    }
    m_fileInfo->inspect(m_navigator->fs(), entry.value(QStringLiteral("path")).toString());
}

void Backend::editFile(int row) {
    if (!m_navigator->isConnected()) {
        emit transferMessage(tr("Connect to a remote before editing."));
        return;
    }
    const QVariantMap entry = m_listing->get(row);
    if (entry.isEmpty()) {
        emit transferMessage(tr("Select a file to edit first."));
        return;
    }
    if (entry.value(QStringLiteral("isDir")).toBool()) {
        emit transferMessage(tr("Folders cannot be opened in an editor."));
        return;
    }
    m_fileEditor->open(m_navigator->fs(), entry.value(QStringLiteral("path")).toString());
}

bool Backend::openUrl(const QString &url) {
    const QUrl parsed = QUrl::fromUserInput(url);
    QString secret;
    const Bookmark bookmark = bookmarks::fromUrl(parsed, &secret);
    // No id, so isValid() is deliberately false: this is an ad-hoc connection
    // and must never be mistaken for a saved bookmark. A protocol is all it
    // needs to be connectable.
    if (bookmark.type.isEmpty()) {
        emit connectionFailed(tr("Omaport cannot open %1. It handles sftp://, ftp://, "
                                 "ftps://, smb:// and webdav:// addresses.")
                                  .arg(url));
        return false;
    }

    // A URL from the command line arrives before the engine it needs: rcd is
    // spawned at startup and takes a moment to answer. Waiting for it is the
    // difference between opening the remote and telling the user the engine is
    // not running.
    if (!m_rclone->isReady()) {
        if (!m_rclone->isAvailable()) {
            emit connectionFailed(tr("Omaport cannot open %1 without rclone. Install "
                                     "rclone and try again.")
                                      .arg(url));
            return false;
        }
        m_pendingUrl = url;
        connect(m_rclone, &RcDaemon::ready, this, &Backend::openPendingUrl,
                Qt::UniqueConnection);
        return true;
    }

    m_pendingAdHocTitle = bookmarks::displayNameForUrl(parsed);
    // resolveWith(), not resolve(): nothing is saved, and no keyring entry is
    // written for a URL someone opened once.
    m_connector->resolveWith(bookmark, secret);
    return true;
}

void Backend::openPendingUrl() {
    if (m_pendingUrl.isEmpty())
        return;
    const QString url = m_pendingUrl;
    m_pendingUrl.clear();
    disconnect(m_rclone, &RcDaemon::ready, this, &Backend::openPendingUrl);
    openUrl(url);
}

void Backend::chooseDownloadFolder() {
    m_choosingDefaultFolder = true;
    m_folderPicker->chooseFolder(tr("Default download folder"),
                                 m_transfers->downloadFolder());
}

void Backend::disconnectRemote() {
    m_currentBookmarkId.clear();
    m_currentTitle.clear();
    m_navigator->close();
    m_listing->clear();
    m_fileInfo->clear();
    m_fileEditor->close();
    emit connectionChanged();
}

void Backend::setShowPermissions(bool show) {
    m_listing->setShowPermissions(show);
    if (!m_currentBookmarkId.isEmpty())
        m_bookmarks->setPermissionsOverride(m_currentBookmarkId,
                                            show ? Bookmark::On : Bookmark::Off);
}

bool Backend::sshAgentAvailable() const {
    // The daemon resolved it at startup; asking it rather than searching again
    // keeps one answer in the session, and it is the answer rclone was given.
    return !m_rclone->sshAuthSock().isEmpty();
}

QString Backend::explainError(const QString &message) const {
    return sshagent::explain(message, sshAgentAvailable());
}

QVariantList Backend::protocolList() const {
    QVariantList list;
    for (const Protocol &protocol : protocols::all())
        list.append(protocolToMap(protocol));
    return list;
}

QVariantMap Backend::protocolInfo(const QString &id) const {
    const Protocol &protocol = protocols::byId(id);
    return protocol.isValid() ? protocolToMap(protocol) : QVariantMap();
}

void Backend::savePassword(const QString &bookmarkId, const QString &label,
                           const QString &secret) {
    const QUuid id = QUuid::fromString(bookmarkId);
    if (id.isNull())
        return;
    if (secret.isEmpty()) {
        m_keychain->erase(id);
        return;
    }
    m_keychain->store(id, QStringLiteral("omaport: %1").arg(label), secret);
}
