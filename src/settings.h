#pragma once

#include <QObject>
#include <QString>

// The six preferences Omaport has, and their store at
// ~/.config/omaport/settings.json.
//
// Deliberately tiny. Everything here is something a person changes once and
// then forgets; anything that belongs to a single connection lives on the
// bookmark instead, and anything that belongs to a single moment lives in the
// View menu. Resist growing this.
//
// The store has the same discipline as BookmarkModel's: written atomically
// (temp file, flushed, renamed), readable only by its owner, and a file we
// could not parse is never overwritten — it loads as defaults, raises `error`,
// and latches saving off until someone deals with it.
class Settings : public QObject {
    Q_OBJECT
    // Where downloads land. Empty means "the XDG Downloads folder", which is
    // what TransferModel picks for itself.
    Q_PROPERTY(QString downloadFolder READ downloadFolder WRITE setDownloadFolder
                       NOTIFY downloadFolderChanged)
    // How many transfers rclone runs at once. Clamped to [MinConcurrency,
    // MaxConcurrency] on the way in, so a hand-edited file cannot wedge the
    // queue at zero.
    Q_PROPERTY(int concurrentTransfers READ concurrentTransfers WRITE setConcurrentTransfers
                       NOTIFY concurrentTransfersChanged)
    // Whether dotfiles appear in the browser. Off by default: a remote's
    // dotfiles are usually its plumbing.
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
    // Whether Delete asks first. On by default, because rclone's purge does
    // not ask twice.
    Q_PROPERTY(bool confirmOnDelete READ confirmOnDelete WRITE setConfirmOnDelete
                       NOTIFY confirmOnDeleteChanged)
    // The folder the local pane was last showing. Empty means "never opened
    // one", which is the user's home. Never validated here: a folder that has
    // been unplugged is still the folder the user chose, and LocalPane is
    // where the fallback to home lives.
    Q_PROPERTY(QString localFolder READ localFolder WRITE setLocalFolder
                       NOTIFY localFolderChanged)
    // Whether the local pane is on screen. Remembered rather than chosen in
    // Preferences: it is the shape the window was left in, the same way
    // localFolder is the folder it was left showing.
    Q_PROPERTY(bool localPaneVisible READ localPaneVisible WRITE setLocalPaneVisible
                       NOTIFY localPaneVisibleChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    static constexpr int DefaultConcurrency = 4;
    static constexpr int MinConcurrency = 1;
    static constexpr int MaxConcurrency = 8;

    explicit Settings(QObject *parent = nullptr);

    // Defaults to ~/.config/omaport/settings.json. Tests point it elsewhere,
    // and doing so re-reads from the new location.
    void setStorePath(const QString &path);
    QString storePath() const { return m_storePath; }

    QString downloadFolder() const { return m_downloadFolder; }
    int concurrentTransfers() const { return m_concurrentTransfers; }
    bool showHidden() const { return m_showHidden; }
    bool confirmOnDelete() const { return m_confirmOnDelete; }
    QString localFolder() const { return m_localFolder; }
    bool localPaneVisible() const { return m_localPaneVisible; }
    QString error() const { return m_error; }
    // True when the file on disk could not be parsed. Saving stays off while
    // this holds.
    bool loadFailed() const { return m_loadFailed; }

    void setDownloadFolder(const QString &folder);
    void setConcurrentTransfers(int count);
    void setShowHidden(bool show);
    void setConfirmOnDelete(bool confirm);
    void setLocalFolder(const QString &folder);
    void setLocalPaneVisible(bool visible);

    // Replaces the in-memory values with the store's. A missing file is
    // defaults, not an error.
    Q_INVOKABLE bool load();
    // Atomic write. Every setter calls this, so there is no Apply button and
    // nothing to lose by closing the dialog.
    Q_INVOKABLE bool persist();

signals:
    void downloadFolderChanged();
    void concurrentTransfersChanged();
    void showHiddenChanged();
    void confirmOnDeleteChanged();
    void localFolderChanged();
    void localPaneVisibleChanged();
    void errorChanged();

private:
    void setError(const QString &error, bool loadFailure = false);

    QString m_storePath;
    QString m_downloadFolder;
    int m_concurrentTransfers = DefaultConcurrency;
    bool m_showHidden = false;
    bool m_confirmOnDelete = true;
    QString m_localFolder;
    bool m_localPaneVisible = false;
    QString m_error;
    bool m_loadFailed = false;
};
