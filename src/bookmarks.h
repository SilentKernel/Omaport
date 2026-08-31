#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QUrl>
#include <QUuid>
#include <QVariantMap>
#include <QVector>

#include "protocols.h"

class Keychain;
class RcDaemon;

// One saved connection. Deliberately the same field set as a Cyberduck `.duck`
// file (Protocol, Hostname, Nickname, Port, Username, Comment) so importing
// one later is a mapping exercise rather than a redesign.
//
// **No secret is ever a member of this struct.** The password lives in the
// keyring under `id`, and `id` is never reused.
struct Bookmark {
    QUuid id;
    QString nickname;
    // A protocol catalogue id, not necessarily an rclone type: see protocols.h.
    QString type;
    QString host;
    int port = 0;
    QString user;
    // The directory to open on connect.
    QString path;
    // Backend extras: region, endpoint, provider, vendor…
    QMap<QString, QString> options;
    QString comment;
    QDateTime lastUsed;
    // The View menu's Permissions toggle, remembered for this bookmark. A
    // view preference, never an rclone option: it must never reach the
    // connection string.
    enum Override { Inherit = -1, Off = 0, On = 1 };
    int permissionsOverride = Inherit;

    // How this bookmark proves who it is. Only SFTP has a real choice here —
    // rclone contacts an ssh-agent by itself when a remote names no `pass`,
    // `key_file`, `key_pem` or `ask_password`, and naming a key file is what
    // turns that off. Like permissionsOverride this is Omaport's own state:
    // it is never an rclone option and never reaches a connection string as a
    // key of its own.
    enum Auth {
        // The backend's normal way: a password if there is one. What every
        // bookmark written before this existed means.
        Default = 0,
        // Whatever the ssh-agent holds. No pass, no key_file.
        Agent,
        // The key at options["key_file"].
        KeyFile,
        // A password from the keyring, and nothing else.
        Password,
    };
    Auth auth = Default;

    // Whether the browser should ask rclone for metadata on this bookmark:
    // the protocol's own default unless the user has said otherwise.
    bool wantsPermissions() const {
        return permissionsOverride == Inherit ? protocol().reportsPermissions
                                              : permissionsOverride == On;
    }

    bool isValid() const { return !id.isNull() && !type.isEmpty(); }
    const Protocol &protocol() const { return protocols::byId(type); }

    // What the list shows. Falls back through user@host, host and the protocol
    // name, so a bookmark is never a blank row.
    QString displayName() const;
    // The second line: "me@example.com", or just the host, or the path.
    QString subtitle() const;

    QJsonObject toJson() const;
    static Bookmark fromJson(const QJsonObject &json);
    QVariantMap toVariantMap() const;
    static Bookmark fromVariantMap(const QVariantMap &map);
};

namespace bookmarks {

// The rclone connection string for this bookmark, e.g.
//   :sftp,host=example.com,port=2222,user=me,pass=OBSCURED:/srv/www
//
// `secret` must already be in the form rclone expects — obscured for backends
// whose password option is obscured, verbatim otherwise. Keeping this function
// synchronous and pure is what makes it exactly testable; Connector does the
// asynchronous half. Empty when the bookmark cannot be connected to.
//
// `path` overrides the bookmark's own initial path when non-empty.
QString connectionString(const Bookmark &bookmark, const QString &secret = QString(),
                         const QString &path = QString());

// The bookmark an `xdg-open sftp://me@host:2222/srv/www` means: scheme mapped
// to a protocol id, host, port, user, path. The password, when the URL carries
// one, comes back through `secret` rather than on the bookmark, which never
// holds one. The bookmark has a null id — it is ad hoc, never saved.
//
// The bookmark carries no id — isValid() is false by design, because an ad-hoc
// connection must never be mistaken for a saved one. An unsupported scheme
// yields one with no `type` at all, which is how the caller tells the two
// apart and says so rather than guessing.
Bookmark fromUrl(const QUrl &url, QString *secret = nullptr);

// What such a connection is called on screen: "me@host/srv/www". Never the
// connection string, which carries the password.
QString displayNameForUrl(const QUrl &url);

// One connection-string value, quoted and escaped as rclone parses it: quoted
// with `"` when it contains a separator, with any inner `"` doubled. rclone
// does not treat `\` as an escape, so neither do we.
QString quoteValue(const QString &value);

} // namespace bookmarks

// The bookmark list, and its store at ~/.config/omaport/bookmarks.json.
//
// Writes are atomic (temp file + rename), and a file we could not parse is
// never overwritten: a corrupt store loads empty, raises `error`, and latches
// saving off until someone deals with it.
class BookmarkModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool loadFailed READ loadFailed NOTIFY errorChanged)

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        NicknameRole,
        TypeRole,
        ProtocolNameRole,
        HostRole,
        PortRole,
        UserRole,
        PathRole,
        DisplayNameRole,
        SubtitleRole,
        LastUsedRole,
        ConnectableRole,
    };

    explicit BookmarkModel(QObject *parent = nullptr);

    // Defaults to ~/.config/omaport/bookmarks.json. Tests point it elsewhere.
    void setStorePath(const QString &path);
    QString storePath() const { return m_storePath; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_items.size(); }
    QString error() const { return m_error; }
    // True when the store on disk could not be parsed. Saving stays disabled
    // while this holds, so a truncated file is never clobbered.
    bool loadFailed() const { return m_loadFailed; }

    // Replaces the in-memory list with the store's contents. Returns false and
    // sets `error` on a corrupt file; a missing file is an empty list, not an
    // error.
    Q_INVOKABLE bool load();
    // Atomic write. Returns false and sets `error` if anything went wrong, and
    // then the previous file is still intact.
    Q_INVOKABLE bool persist();

    const QVector<Bookmark> &all() const { return m_items; }
    Bookmark at(int row) const;
    Bookmark byId(const QUuid &id) const;

    // Inserts or replaces, persists, and returns the bookmark's id. A
    // bookmark arriving without an id gets a fresh one.
    QUuid put(const Bookmark &bookmark);
    bool remove(const QUuid &id);
    // Marks the bookmark as just used, for the recents list.
    void touch(const QUuid &id);

    // The QML-facing shims. Ids cross as strings because QML has no QUuid.
    Q_INVOKABLE QVariantMap get(const QString &id) const;
    Q_INVOKABLE QString put(const QVariantMap &map);
    Q_INVOKABLE bool remove(const QString &id);
    Q_INVOKABLE QString duplicate(const QString &id);
    Q_INVOKABLE void touch(const QString &id);
    // The View menu's Permissions toggle. Its own entry point rather than a
    // round-trip through put(), so flipping a column cannot rewrite the rest
    // of a bookmark. Takes a Bookmark::Override.
    Q_INVOKABLE void setPermissionsOverride(const QString &id, int override);
    // Every bookmark as a plain map, in list order. What a QML view that needs
    // more than one row at a time reads — the export picker's tick list.
    Q_INVOKABLE QVariantList list() const;
    // The launch screen's top strip: the `max` most recently used bookmarks,
    // newest first. Bookmarks never connected to are left out.
    Q_INVOKABLE QVariantList recent(int max = 5) const;

signals:
    void countChanged();
    void errorChanged();

private:
    void sortItems();
    int rowOf(const QUuid &id) const;
    void setError(const QString &error, bool loadFailure = false);

    QVector<Bookmark> m_items;
    QString m_storePath;
    QString m_error;
    bool m_loadFailed = false;
};

// Turns a bookmark into a connection string rclone will accept: looks the
// password up in the keyring, obscures it through the daemon's `core/obscure`
// when the backend wants it obscured, and hands back the finished string.
//
// This is the only class that ever holds a plaintext password, and it never
// logs one.
class Connector : public QObject {
    Q_OBJECT

public:
    Connector(BookmarkModel *bookmarks, Keychain *keychain, RcDaemon *daemon,
              QObject *parent = nullptr);

    // Exactly one of resolved()/failed() follows, always asynchronously.
    Q_INVOKABLE void resolve(const QString &bookmarkId, const QString &path = QString());
    // The same, for a bookmark that is not saved yet — the Connect button in a
    // dialog the user has not pressed Save in.
    void resolveWith(const Bookmark &bookmark, const QString &secret,
                     const QString &path = QString());

signals:
    void resolved(const QString &bookmarkId, const QString &fs);
    void failed(const QString &bookmarkId, const QString &message);

private:
    void obscureThenEmit(const Bookmark &bookmark, const QString &secret, const QString &path);
    void emitResolved(const Bookmark &bookmark, const QString &secret, const QString &path);

    BookmarkModel *m_bookmarks = nullptr;
    Keychain *m_keychain = nullptr;
    RcDaemon *m_daemon = nullptr;
    // Obscured values for this session, keyed by a digest of the plaintext so
    // the cache itself never holds a readable password.
    QHash<QByteArray, QString> m_obscured;
};
