#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

// Path arithmetic for the browser, kept free of Qt's filesystem classes and of
// any network call, so it can be tested exactly.
//
// Every path Omaport's browser handles is **relative to the fs root**, because
// bookmarks::connectionString() already bakes the bookmark's initial directory
// into the connection string (`:sftp,host=…:/srv/www`). That is what lets one
// set of rules serve SFTP's `/` and S3's bucket-relative addressing alike: the
// root is always the empty string, and there is nothing above it.
namespace navigator {

// The canonical form: no leading or trailing slash, no doubled slashes, `.`
// removed and `..` resolved. `..` at the root is clamped rather than escaping,
// so no amount of typing in the path bar addresses outside the bookmark.
QString normalize(const QString &path);

// The normalised path split on `/`. Empty for the root.
QStringList segments(const QString &path);

// `base` with `leaf` appended, normalised. Either side may be empty.
QString join(const QString &base, const QString &leaf);

// The parent of a normalised path; the root's parent is the root.
QString parent(const QString &path);

} // namespace navigator

// Where the browser is, and where it has been.
//
// Holds the remote (an rclone connection string) and the current path within
// it, plus the back/forward history. Knows nothing about listing: it emits
// pathChanged and something else does the fetching.
class Navigator : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString fs READ fs NOTIFY remoteChanged)
    Q_PROPERTY(QString rootLabel READ rootLabel NOTIFY remoteChanged)
    Q_PROPERTY(bool connected READ isConnected NOTIFY remoteChanged)
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY pathChanged)
    // One entry per crumb, each `{name, path}`, starting with the root crumb.
    Q_PROPERTY(QVariantList breadcrumbs READ breadcrumbs NOTIFY pathChanged)

public:
    explicit Navigator(QObject *parent = nullptr);

    QString fs() const { return m_fs; }
    QString rootLabel() const { return m_rootLabel; }
    bool isConnected() const { return !m_fs.isEmpty(); }
    QString path() const { return m_path; }
    QString home() const { return m_home; }

    bool canGoBack() const { return !m_back.isEmpty(); }
    bool canGoForward() const { return !m_forward.isEmpty(); }
    bool canGoUp() const { return !m_path.isEmpty(); }
    QVariantList breadcrumbs() const;

    // Points the browser at a remote. Clears the history: the previous
    // connection's paths mean nothing here.
    Q_INVOKABLE void open(const QString &fs, const QString &path = QString(),
                          const QString &rootLabel = QString());
    // Drops the remote entirely — the browser's "disconnected" state.
    Q_INVOKABLE void close();

    // Absolute navigation. A path equal to the current one is a no-op, so the
    // history never fills with duplicates.
    Q_INVOKABLE void goTo(const QString &path);
    // Relative: into a child of the current directory.
    Q_INVOKABLE void descend(const QString &name);
    Q_INVOKABLE void up();
    Q_INVOKABLE void goHome();
    Q_INVOKABLE void back();
    Q_INVOKABLE void forward();

signals:
    void remoteChanged();
    void pathChanged();
    void historyChanged();

private:
    void setPath(const QString &path, bool record);

    QString m_fs;
    QString m_rootLabel;
    QString m_path;
    QString m_home;
    QStringList m_back;
    QStringList m_forward;
};
