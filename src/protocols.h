#pragma once

#include <QMap>
#include <QObject>
#include <QString>
#include <QVector>

// The backend catalogue: everything Omaport knows about a protocol that is not
// specific to one bookmark.
//
// rclone supports ~70 backends; this table is the subset the connection dialog
// can describe with plain host/user/password fields. Anything absent from here
// is not broken, it is simply not offered yet.
struct Protocol {
    // How a bookmark of this kind is reached.
    enum Kind {
        // A network backend we can build a connection string for, right now.
        Direct,
        // rclone's built-in local filesystem.
        Local,
        // Needs a browser round-trip we do not do yet. Listed so the user can
        // see it exists, never pretending to work. See phase 06.
        OAuth,
    };

    // Which inputs the dialog shows. Password is deliberately separate from
    // every other field: it is the only one that never reaches disk.
    enum Field {
        Host = 1 << 0,
        Port = 1 << 1,
        User = 1 << 2,
        Password = 1 << 3,
        Path = 1 << 4,
        // Object-store extras. Each is an rclone option of the same name and
        // is stored in Bookmark::options rather than in a field of its own.
        Region = 1 << 5,
        Endpoint = 1 << 6,
        Provider = 1 << 7,
        ServiceAccount = 1 << 8,
        // SFTP's private key. Not a secret the keyring holds — it is a path,
        // and the key it points at is the thing that is secret.
        KeyFile = 1 << 9,
    };
    Q_DECLARE_FLAGS(Fields, Field)

    // Our own id for this catalogue entry. Usually the rclone type, but
    // distinct where one rclone backend wears several faces (ftp/ftps).
    QString id;
    // The rclone backend type this renders to.
    QString type;
    QString name;
    // 0 when the backend has no port of its own.
    int defaultPort = 0;
    Fields fields;

    // The rclone option each field becomes, and what the dialog calls it.
    // These differ per backend: S3's username is `access_key_id`, WebDAV's
    // host is a whole `url`.
    QString hostKey;
    QString hostLabel;
    QString userKey;
    QString userLabel;
    QString passKey;
    QString passLabel;

    // True when rclone stores this backend's password obscured. Only `pass`
    // options are — an S3 secret key must be sent verbatim, and obscuring it
    // would silently break authentication.
    bool obscurePass = false;

    // Whether a listing on this backend is expected to carry file modes, and
    // so whether the browser asks rclone for metadata by default. True for the
    // filesystem-shaped backends; false for object stores, where metadata
    // costs a request per object and there are no permissions to report
    // anyway. A per-bookmark override can flip it either way.
    bool reportsPermissions = false;

    // Options every bookmark of this kind carries, e.g. FTPS's tls=true.
    QMap<QString, QString> fixed;
    Kind kind = Direct;
    // Shown instead of the fields for OAuth entries. Empty otherwise.
    QString note;

    bool isValid() const { return !id.isEmpty(); }
    bool has(Field field) const { return fields.testFlag(field); }
    // Whether a bookmark of this kind can be connected to at all today.
    bool isConnectable() const { return kind != OAuth; }
    // The rclone option name for an extras field, e.g. Region → "region".
    static QString optionKey(Field field);
};

Q_DECLARE_OPERATORS_FOR_FLAGS(Protocol::Fields)

namespace protocols {

// The catalogue, in the order the picker shows it. Built once.
const QVector<Protocol> &all();

// The entry with this id, or an invalid Protocol. Never asserts: a bookmarks
// file written by a later version may name a backend we do not know.
const Protocol &byId(const QString &id);

} // namespace protocols
