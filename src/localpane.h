#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

#include "listing.h"
#include "navigator.h"

class RcClient;

namespace localpane {

// The rclone connection string the local pane browses through: the built-in
// local backend rooted at `/`, so every path below is the absolute one minus
// its leading slash and `navigator`'s clamp at the root is the filesystem's
// own root.
QString localFs();

// An absolute local directory as a navigator path, and back.
QString pathForDirectory(const QString &directory);
QString directoryForPath(const QString &path);

// The folder to open with. `remembered` when it is still a directory we can
// read, and the user's home otherwise — a folder that has been deleted,
// renamed or unplugged since last time is not an error to report, it is just
// not where the pane opens.
QString startingFolder(const QString &remembered);

} // namespace localpane

// The local half of a two-sided browser.
//
// Deliberately the same two objects the remote side is made of — a Navigator
// and a ListingModel — pointed at rclone's `:local:` backend rather than at a
// bookmark's connection string. That is what lets one QML component serve both
// panes, and it keeps the rule that rclone does the file work: a local
// directory is listed, made, renamed and deleted through the same endpoints an
// SFTP one is.
//
// What it adds on top of that pair is the two things a local pane has and a
// remote one does not: whether it is on screen at all, and the memory of the
// folder it was last showing.
class LocalPane : public QObject {
    Q_OBJECT
    // Whether the pane is on screen. Persisted, but not from here: Backend
    // mirrors it into Settings::localPaneVisible and applies it at startup, so
    // Omaport opens in the shape it was left in. The same division as the
    // remembered folder — the pane knows nothing about the store.
    Q_PROPERTY(bool visible READ isVisible WRITE setVisible NOTIFY visibleChanged)
    Q_PROPERTY(Navigator *navigator READ navigator CONSTANT)
    Q_PROPERTY(ListingModel *listing READ listing CONSTANT)
    // The absolute directory on screen, e.g. "/home/me/Documents". This is
    // what a download targets and what gets remembered.
    Q_PROPERTY(QString directory READ directory NOTIFY directoryChanged)

public:
    explicit LocalPane(QObject *parent = nullptr);

    // Owned by RcDaemon and re-pointed rather than replaced across a respawn,
    // exactly as ListingModel's own client is.
    void setClient(RcClient *client);

    bool isVisible() const { return m_visible; }
    Navigator *navigator() const { return m_navigator; }
    ListingModel *listing() const { return m_listing; }
    QString directory() const;

    void setVisible(bool visible);
    Q_INVOKABLE void toggle() { setVisible(!m_visible); }

    // Points the pane at an absolute local directory. Anything that is not one
    // — a file, a path that has gone — opens the user's home instead, which is
    // the same rule the pane starts up with.
    Q_INVOKABLE void openFolder(const QString &directory);

    // The absolute paths of `rows` (view indices, as QML counts them), which
    // is what TransferModel::enqueueUploads() takes. Out-of-range rows are
    // dropped rather than turned into nonsense paths.
    Q_INVOKABLE QVariantList pathsFor(const QVariantList &rows) const;

signals:
    void visibleChanged();
    void directoryChanged();

private:
    Navigator *m_navigator;
    ListingModel *m_listing;
    bool m_visible = false;
};
