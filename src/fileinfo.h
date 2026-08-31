#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

class RcClient;
class RcCall;

namespace fileinfo {

// "100644" -> "0644": the permission bits of an rclone Metadata.mode, without
// the file-type bits. Empty for anything unparseable, on the same principle as
// listing::permissionsFromMode — a wrong mode is worse than none.
QString octalFromMode(const QString &mode);

// The backend id out of a connection string: ":sftp,host=x:/srv" -> "sftp",
// ":local:/tmp" -> "local". Empty for a named remote ("mybox:"), which has no
// protocol visible from here.
QString backendOf(const QString &fs);

} // namespace fileinfo

// Everything Cyberduck's Info window shows for one file, fetched on demand.
//
// Deliberately one file at a time and never driven by the listing: an
// `operations/stat` with metadata is a request per file, and hashing is a read
// of the whole object. Nothing here happens until the drawer is open, and the
// checksum not even then — only when the user asks for it.
class FileInfo : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool loading READ isLoading NOTIFY loadingChanged)
    Q_PROPERTY(bool valid READ isValid NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

    Q_PROPERTY(QString fs READ fs NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString path READ path NOTIFY changed)
    // The path as the browser writes it: rooted, "/" for the root itself.
    Q_PROPERTY(QString displayPath READ displayPath NOTIFY changed)
    Q_PROPERTY(bool isDir READ isDir NOTIFY changed)
    Q_PROPERTY(qint64 size READ size NOTIFY changed)
    Q_PROPERTY(QString humanSize READ humanSize NOTIFY changed)
    // The exact byte count with thousands separators, which is the half of
    // "4.1 kB (4 096 bytes)" a checksum-minded person actually wants.
    Q_PROPERTY(QString exactSize READ exactSize NOTIFY changed)
    Q_PROPERTY(QDateTime modified READ modified NOTIFY changed)
    Q_PROPERTY(QString modifiedText READ modifiedText NOTIFY changed)
    Q_PROPERTY(QString mimeType READ mimeType NOTIFY changed)

    // POSIX mode as "0644", and as "-rw-r--r--". Both empty when the backend
    // reported none.
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    Q_PROPERTY(QString permissions READ permissions NOTIFY changed)
    Q_PROPERTY(QString owner READ owner NOTIFY changed)
    Q_PROPERTY(QString group READ group NOTIFY changed)
    // False for every backend, on this rclone: there is no chmod endpoint to
    // call. The grid binds to it so the day one appears, one line changes.
    Q_PROPERTY(bool permissionsWritable READ permissionsWritable NOTIFY capabilitiesChanged)
    // Why, in a sentence the user can act on. Never empty once the backend has
    // answered — a dead control with no explanation is the thing this avoids.
    Q_PROPERTY(QString permissionsReason READ permissionsReason NOTIFY capabilitiesChanged)

    // Everything else the backend carries, as `{key, value}` rows.
    Q_PROPERTY(QVariantList metadata READ metadata NOTIFY changed)

    // The checksum, and the state of getting one. `hashType` is what this
    // backend would use; empty means it offers no hash at all and the button
    // has nothing to do.
    Q_PROPERTY(QString hashType READ hashType NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool canHash READ canHash NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool hashing READ isHashing NOTIFY hashingChanged)
    Q_PROPERTY(QString checksum READ checksum NOTIFY checksumChanged)

public:
    explicit FileInfo(QObject *parent = nullptr);

    // Owned by RcDaemon, re-pointed rather than replaced across a respawn.
    void setClient(RcClient *client);

    bool isLoading() const { return m_loading; }
    bool isValid() const { return !m_path.isEmpty() || !m_name.isEmpty(); }
    QString error() const { return m_error; }

    QString fs() const { return m_fs; }
    QString name() const { return m_name; }
    QString path() const { return m_path; }
    QString displayPath() const;
    bool isDir() const { return m_isDir; }
    qint64 size() const { return m_size; }
    QString humanSize() const;
    QString exactSize() const;
    QDateTime modified() const { return m_modified; }
    QString modifiedText() const;
    QString mimeType() const { return m_mimeType; }

    QString mode() const { return m_mode; }
    QString permissions() const { return m_permissions; }
    QString owner() const { return m_owner; }
    QString group() const { return m_group; }
    bool permissionsWritable() const;
    QString permissionsReason() const { return m_permissionsReason; }

    QVariantList metadata() const { return m_metadata; }

    QString hashType() const { return m_hashType; }
    bool canHash() const { return !m_hashType.isEmpty() && !m_isDir; }
    bool isHashing() const { return m_hashing; }
    QString checksum() const { return m_checksum; }

    // Points this at one remote entry and fetches it. Cheap enough to call on
    // every selection change *while the drawer is open*, and never called when
    // it is not.
    Q_INVOKABLE void inspect(const QString &fs, const QString &remotePath);
    // Forgets the file: the drawer's closed state.
    Q_INVOKABLE void clear();
    // Reads the object to hash it. Opt-in, always: on a 4 GB file over SFTP
    // this is a 4 GB read.
    Q_INVOKABLE void fetchChecksum();

signals:
    void loadingChanged();
    void errorChanged();
    void changed();
    void capabilitiesChanged();
    void hashingChanged();
    void checksumChanged();
    // One file's details arrived. Carries the path, so a test can tell which
    // request it belongs to.
    void inspected(const QString &path);

private:
    // What one backend can do, as `operations/fsinfo` reports it. Cached per
    // connection string: it cannot change while the connection lives.
    struct Capabilities {
        QStringList hashes;
        bool readsMetadata = false;
        bool reportsMode = false;
        bool modeReadOnly = true;
    };

    void fetchStat();
    void applyStat(const QJsonObject &item);
    // Asks the backend what it can do, once per fs, then runs `next`.
    void fetchCapabilities(const QString &fs);
    void applyCapabilities(const QString &fs, const Capabilities &capabilities);
    void updateCapabilityText();
    void setLoading(bool loading);
    void setError(const QString &error);
    void reset();

    RcClient *m_client = nullptr;

    QString m_fs;
    QString m_name;
    QString m_path;
    bool m_isDir = false;
    qint64 m_size = -1;
    QDateTime m_modified;
    QString m_mimeType;
    QString m_mode;
    QString m_permissions;
    QString m_owner;
    QString m_group;
    QVariantList m_metadata;

    QString m_hashType;
    QString m_checksum;
    bool m_hashing = false;

    QString m_permissionsReason;
    bool m_loading = false;
    QString m_error;

    QHash<QString, Capabilities> m_capabilities;
    // One in-flight call of each kind: re-inspecting aborts the last stat, and
    // a hash outlives a re-selection only long enough to be dropped.
    RcCall *m_statCall = nullptr;
    RcCall *m_infoCall = nullptr;
    RcCall *m_hashCall = nullptr;
};
