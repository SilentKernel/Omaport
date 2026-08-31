#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

#include "bookmarkexport.h"
#include "bookmarks.h"
#include "fileeditor.h"
#include "fileinfo.h"
#include "folderpicker.h"
#include "keychain.h"
#include "listing.h"
#include "localpane.h"
#include "navigator.h"
#include "rcdaemon.h"
#include "settings.h"
#include "theme.h"
#include "transfers.h"

class QTimer;

// The bridge between QML and everything underneath it. Exposed to the engine
// as the `backend` context property; phases 04+ hang the browser and the
// transfer queue off this one object.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(Theme *theme READ theme CONSTANT)
    // The four preferences, and the only thing that writes them.
    Q_PROPERTY(Settings *settings READ settings CONSTANT)
    Q_PROPERTY(BookmarkModel *bookmarks READ bookmarks CONSTANT)
    Q_PROPERTY(Connector *connector READ connector CONSTANT)
    // Bookmarks in and out of a password-protected file.
    Q_PROPERTY(BookmarkExport *bookmarkExport READ bookmarkExport CONSTANT)
    // The browser: where it is, and what is there.
    Q_PROPERTY(Navigator *navigator READ navigator CONSTANT)
    Q_PROPERTY(ListingModel *listing READ listing CONSTANT)
    // The local half of the two-sided browser: the same Navigator and
    // ListingModel pair, pointed at rclone's `:local:` backend.
    Q_PROPERTY(LocalPane *localPane READ localPane CONSTANT)
    // The transfer queue, shown as a panel under the browser.
    Q_PROPERTY(TransferModel *transfers READ transfers CONSTANT)
    // The Info drawer's subject, and the edit-in-$EDITOR session. Both act on
    // one file at a time, and neither does anything until asked.
    Q_PROPERTY(FileInfo *fileInfo READ fileInfo CONSTANT)
    Q_PROPERTY(FileEditor *fileEditor READ fileEditor CONSTANT)
    // The bookmark the browser is showing, "" when disconnected. The View menu
    // needs it to remember a Permissions preference against something.
    Q_PROPERTY(QString currentBookmarkId READ currentBookmarkId NOTIFY connectionChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY connectionChanged)
    // The connection string with its secret blanked: the shape is useful to
    // see, the password never is.
    Q_PROPERTY(QString currentRemote READ currentRemote NOTIFY connectionChanged)
    // False when no Secret Service answered: the dialog then says plainly that
    // a password will only be remembered until the app closes.
    Q_PROPERTY(bool keychainAvailable READ keychainAvailable CONSTANT)
    // The rclone engine's state, as a UI can render it. `rcloneAvailable` is
    // false when rclone is not installed at all — the "install rclone" state.
    Q_PROPERTY(bool rcloneAvailable READ rcloneAvailable NOTIFY rcloneChanged)
    Q_PROPERTY(bool rcloneReady READ rcloneReady NOTIFY rcloneChanged)
    Q_PROPERTY(QString rcloneMessage READ rcloneMessage NOTIFY rcloneChanged)
    // Whether a live SSH agent was found for the rclone engine to use. The
    // connection dialog's SFTP default hangs off this: Agent when there is
    // one, Key file when there is not.
    Q_PROPERTY(bool sshAgentAvailable READ sshAgentAvailable CONSTANT)

public:
    explicit Backend(QObject *parent = nullptr);

    Theme *theme() const { return m_theme; }
    Settings *settings() const { return m_settings; }
    RcDaemon *rclone() const { return m_rclone; }
    BookmarkModel *bookmarks() const { return m_bookmarks; }
    Keychain *keychain() const { return m_keychain; }
    Connector *connector() const { return m_connector; }
    BookmarkExport *bookmarkExport() const { return m_bookmarkExport; }
    Navigator *navigator() const { return m_navigator; }
    ListingModel *listing() const { return m_listing; }
    LocalPane *localPane() const { return m_localPane; }
    TransferModel *transfers() const { return m_transfers; }
    FileInfo *fileInfo() const { return m_fileInfo; }
    FileEditor *fileEditor() const { return m_fileEditor; }

    QString currentBookmarkId() const { return m_currentBookmarkId; }
    QString currentTitle() const { return m_currentTitle; }
    QString currentRemote() const;

    bool keychainAvailable() const { return m_keychain->isAvailable(); }
    bool rcloneAvailable() const { return m_rclone->isAvailable(); }
    bool rcloneReady() const { return m_rclone->isReady(); }
    QString rcloneMessage() const { return m_rclone->message(); }
    bool sshAgentAvailable() const;

    // An error on its way to the screen, in the app's voice where we have one.
    // rclone's ssh-agent complaint names a variable and no remedy; everything
    // else comes back untouched, because rclone's own words about a path or a
    // permission are better than ours.
    Q_INVOKABLE QString explainError(const QString &message) const;

    // The protocol catalogue, in picker order, as plain maps QML can bind to.
    Q_INVOKABLE QVariantList protocolList() const;
    Q_INVOKABLE QVariantMap protocolInfo(const QString &id) const;

    // Saves the password for a bookmark, or erases it when `secret` is empty.
    Q_INVOKABLE void savePassword(const QString &bookmarkId, const QString &label,
                                  const QString &secret);

    // Queues one browser row for download into the default folder, or into a
    // folder the user picks through the desktop portal.
    Q_INVOKABLE void download(int row);
    Q_INVOKABLE void downloadTo(int row);
    // The same for a whole selection. One batch, so the overwrite prompt is
    // asked once for the lot rather than once per file.
    Q_INVOKABLE void downloadRows(const QVariantList &rows);
    Q_INVOKABLE void downloadRowsTo(const QVariantList &rows);
    // Local paths or file:// URLs — what a drop from a file manager hands
    // over — uploaded into the directory the browser is showing.
    Q_INVOKABLE void upload(const QVariantList &paths);

    // ── The local pane's half of the same two operations ──────────────────
    // Rows of the *local* listing, uploaded into the directory the browser is
    // showing. This is what a drag from the local pane to the remote one does,
    // and what Ctrl+Up does while the pane is open.
    Q_INVOKABLE void uploadLocalRows(const QVariantList &rows);
    // Rows of the *remote* listing, downloaded into the folder the local pane
    // is showing rather than into the download folder. A drag the other way,
    // and Ctrl+Down while the pane is open.
    Q_INVOKABLE void downloadRowsToLocal(const QVariantList &rows);
    // A drop from a file manager onto the local pane: local paths copied into
    // the folder it is showing, which rclone does with `:local:` on both ends.
    Q_INVOKABLE void copyIntoLocal(const QVariantList &paths);
    // The pane's folder chooser, through the same desktop portal everything
    // else uses.
    Q_INVOKABLE void chooseLocalFolder();

    // Points the Info drawer at a browser row. A row that is not there clears
    // it, which is what a drawer left open through a delete should show.
    Q_INVOKABLE void showInfo(int row);
    // Downloads a browser row and opens it in the user's editor. Directories
    // are refused rather than half-handled.
    Q_INVOKABLE void editFile(int row);

    // An `xdg-open sftp://me@host/srv` on the command line, or a URL typed
    // anywhere else: an ad-hoc connection that is never saved and never
    // reaches the keyring. Returns false for a scheme we cannot serve, having
    // already said so through connectionFailed().
    Q_INVOKABLE bool openUrl(const QString &url);

    // The preference's folder chooser, through the same desktop portal
    // "Download to…" uses. Unlike that one, the answer is written to
    // settings.json.
    Q_INVOKABLE void chooseDownloadFolder();

    // Closes the browser and forgets the remote.
    Q_INVOKABLE void disconnectRemote();
    // The View menu's Permissions toggle: applies it now and remembers it
    // against the bookmark being browsed.
    Q_INVOKABLE void setShowPermissions(bool show);

private slots:
    // The URL the command line handed over, once the engine is up to serve it.
    void openPendingUrl();

signals:
    void rcloneChanged();
    void connectionChanged();
    // A connection could not be resolved at all — no bookmark, no keyring, no
    // rclone. A listing that fails once connected surfaces through
    // ListingModel::error instead.
    void connectionFailed(const QString &message);
    // Something a transfer needs to say that is not a transfer row: no folder
    // chooser, nothing selected, no connection.
    void transferMessage(const QString &message);

private:
    Theme *m_theme;
    Settings *m_settings;
    RcDaemon *m_rclone;
    Keychain *m_keychain;
    BookmarkModel *m_bookmarks;
    Connector *m_connector;
    BookmarkExport *m_bookmarkExport;
    Navigator *m_navigator;
    ListingModel *m_listing;
    LocalPane *m_localPane;
    TransferModel *m_transfers;
    FileInfo *m_fileInfo;
    FileEditor *m_fileEditor;
    FolderPicker *m_folderPicker;
    // The rows whose download is waiting on the folder chooser. Empty when the
    // chooser is not open on our behalf.
    QVariantList m_pendingDownloadRows;
    // Set while the folder chooser is open on the preference's behalf rather
    // than a download's, so one signal can serve both.
    bool m_choosingDefaultFolder = false;
    // The same, for the local pane's own "open folder…" button.
    bool m_choosingLocalFolder = false;
    // Set while the pane is being pointed at its remembered folder on
    // start-up, so restoring a folder is never mistaken for choosing one.
    bool m_restoringLocalFolder = false;
    // The title an ad-hoc URL connection should carry. Never the connection
    // string: that holds the obscured password.
    QString m_pendingAdHocTitle;
    // A URL that arrived before rclone was ready.
    QString m_pendingUrl;
    // Coalesces the listing refresh an upload into the open directory earns.
    // A ten-file drop finishes as ten signals and must cost one listing, not
    // ten.
    QTimer *m_uploadRefresh = nullptr;
    // The local pane's half of that rule: a download that lands in the folder
    // it is showing has to appear there, and ten downloads still cost one
    // listing.
    QTimer *m_localRefresh = nullptr;
    QString m_currentBookmarkId;
    QString m_currentTitle;
};
