#include "fileinfo.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QLocale>

#include "listing.h"
#include "navigator.h"
#include "rcclient.h"

namespace {

constexpr const char *kStat = "operations/stat";
constexpr const char *kFsInfo = "operations/fsinfo";
constexpr const char *kHashFile = "operations/hashsumfile";

// The hash to offer, in the order a person would pick one: the strong one
// everybody can verify with a shell tool, then the one every object store
// already stores, then whatever is left. Empty when a backend hashes nothing.
QString preferredHash(const QStringList &hashes) {
    for (const QString &wanted : {QStringLiteral("sha256"), QStringLiteral("md5"),
                                  QStringLiteral("sha1")}) {
        if (hashes.contains(wanted, Qt::CaseInsensitive))
            return wanted;
    }
    return hashes.isEmpty() ? QString() : hashes.first();
}

} // namespace

QString fileinfo::octalFromMode(const QString &mode) {
    if (mode.isEmpty())
        return {};
    bool ok = false;
    const uint value = mode.toUInt(&ok, 8);
    if (!ok)
        return {};
    // The permission bits only: the file-type bits are already said by the
    // leading character of the rwx string, and "100644" is not a mode anybody
    // types into a chmod.
    return QStringLiteral("0%1").arg(value & 07777u, 3, 8, QLatin1Char('0'));
}

QString fileinfo::backendOf(const QString &fs) {
    if (!fs.startsWith(QLatin1Char(':')))
        return {};
    // ":sftp,host=x:/srv" and ":local:/tmp" alike: the backend runs to
    // whichever of `,` or `:` comes first.
    const int comma = fs.indexOf(QLatin1Char(','), 1);
    const int colon = fs.indexOf(QLatin1Char(':'), 1);
    int end = fs.size();
    if (comma >= 0)
        end = qMin(end, comma);
    if (colon >= 0)
        end = qMin(end, colon);
    return fs.mid(1, end - 1);
}

FileInfo::FileInfo(QObject *parent) : QObject(parent) {}

void FileInfo::setClient(RcClient *client) { m_client = client; }

bool FileInfo::permissionsWritable() const {
    // Not a stub, and not pessimism: rclone 1.75 has no chmod endpoint at all
    // (checked against the installed binary's `rc/list`), and the sftp backend
    // reports no metadata to change. The only write path — re-uploading the
    // object with `--metadata-set mode=` — changes the inode and the mtime and
    // can lose the file if it is interrupted, which is not what chmod means.
    // So this is false everywhere, and permissionsReason() says why.
    return false;
}

QString FileInfo::displayPath() const {
    const QString normalized = navigator::normalize(m_path);
    return normalized.isEmpty() ? QStringLiteral("/") : QLatin1Char('/') + normalized;
}

QString FileInfo::humanSize() const { return listing::humanSize(m_size); }

QString FileInfo::exactSize() const {
    if (m_size < 0)
        return {};
    return tr("%1 bytes").arg(QLocale().toString(m_size));
}

QString FileInfo::modifiedText() const {
    return m_modified.isValid() ? QLocale().toString(m_modified, QLocale::ShortFormat)
                                : QString();
}

void FileInfo::inspect(const QString &fs, const QString &remotePath) {
    const QString path = navigator::normalize(remotePath);
    if (fs.isEmpty())
        return;

    reset();
    m_fs = fs;
    m_path = path;
    m_name = path.section(QLatin1Char('/'), -1);
    emit changed();

    fetchCapabilities(fs);
    fetchStat();
}

void FileInfo::clear() {
    reset();
    m_fs.clear();
    m_path.clear();
    m_name.clear();
    setLoading(false);
    setError(QString());
    emit changed();
    emit capabilitiesChanged();
}

void FileInfo::reset() {
    if (m_statCall) {
        m_statCall->abort();
        m_statCall = nullptr;
    }
    if (m_hashCall) {
        m_hashCall->abort();
        m_hashCall = nullptr;
    }
    m_isDir = false;
    m_size = -1;
    m_modified = QDateTime();
    m_mimeType.clear();
    m_mode.clear();
    m_permissions.clear();
    m_owner.clear();
    m_group.clear();
    m_metadata.clear();
    m_checksum.clear();
    m_hashing = false;
    setError(QString());
    emit hashingChanged();
    emit checksumChanged();
}

void FileInfo::fetchStat() {
    if (!m_client || !m_client->hasEndpoint()) {
        setLoading(false);
        setError(tr("The rclone engine is not running."));
        return;
    }

    setLoading(true);
    const QString requested = m_path;
    // Metadata is the whole point of asking: it is the only place mode, uid
    // and gid appear. One file's worth of it is a request, not a per-row cost.
    RcCall *call = m_client->call(
        QLatin1String(kStat),
        {{QStringLiteral("fs"), m_fs},
         {QStringLiteral("remote"), requested},
         {QStringLiteral("opt"), QJsonObject{{QStringLiteral("metadata"), true}}}});
    m_statCall = call;

    connect(call, &RcCall::finished, this,
            [this, call, requested](const QJsonObject &result) {
        if (m_statCall == call)
            m_statCall = nullptr;
        setLoading(false);

        const QJsonValue item = result.value(QStringLiteral("item"));
        if (item.isNull() || !item.isObject()) {
            // rclone answers a missing object with {"item": null} and HTTP 200,
            // so this is the only place a deleted file reports itself.
            setError(tr("This file is no longer there."));
            emit changed();
            return;
        }

        setError(QString());
        applyStat(item.toObject());
        emit changed();
        emit inspected(requested);
    });

    connect(call, &RcCall::failed, this, [this, call](const RcError &error) {
        if (m_statCall == call)
            m_statCall = nullptr;
        setLoading(false);
        setError(error.message);
    });
}

void FileInfo::applyStat(const QJsonObject &item) {
    m_isDir = item.value(QStringLiteral("IsDir")).toBool();
    m_size = m_isDir ? -1
                     : static_cast<qint64>(item.value(QStringLiteral("Size")).toDouble(-1));
    m_mimeType = item.value(QStringLiteral("MimeType")).toString();

    const QString modTime = item.value(QStringLiteral("ModTime")).toString();
    m_modified = modTime.isEmpty() ? QDateTime()
                                   : QDateTime::fromString(modTime, Qt::ISODateWithMs);

    const QString name = item.value(QStringLiteral("Name")).toString();
    if (!name.isEmpty())
        m_name = name;

    const QJsonObject metadata = item.value(QStringLiteral("Metadata")).toObject();
    const QString mode = metadata.value(QStringLiteral("mode")).toString();
    m_mode = fileinfo::octalFromMode(mode);
    m_permissions = listing::permissionsFromMode(mode);
    m_owner = metadata.value(QStringLiteral("uid")).toString();
    m_group = metadata.value(QStringLiteral("gid")).toString();

    // Everything the backend carries beyond what the General section already
    // shows, in a stable order so the panel does not reshuffle between files.
    m_metadata.clear();
    QStringList keys = metadata.keys();
    keys.sort();
    for (const QString &key : std::as_const(keys)) {
        m_metadata.append(QVariantMap{{QStringLiteral("key"), key},
                                      {QStringLiteral("value"),
                                       metadata.value(key).toVariant().toString()}});
    }
}

void FileInfo::fetchCapabilities(const QString &fs) {
    const auto cached = m_capabilities.constFind(fs);
    if (cached != m_capabilities.constEnd()) {
        applyCapabilities(fs, *cached);
        return;
    }
    if (!m_client || !m_client->hasEndpoint())
        return;
    if (m_infoCall)
        m_infoCall->abort();

    RcCall *call = m_client->call(QLatin1String(kFsInfo), {{QStringLiteral("fs"), fs}});
    m_infoCall = call;

    connect(call, &RcCall::finished, this, [this, call, fs](const QJsonObject &result) {
        if (m_infoCall == call)
            m_infoCall = nullptr;

        Capabilities capabilities;
        const QJsonArray hashes = result.value(QStringLiteral("Hashes")).toArray();
        for (const auto &value : hashes)
            capabilities.hashes.append(value.toString());

        const QJsonObject features = result.value(QStringLiteral("Features")).toObject();
        capabilities.readsMetadata =
            features.value(QStringLiteral("ReadMetadata")).toBool();

        // The mode key, if the backend has one at all. `MetadataInfo` is null
        // for a backend with no metadata whatsoever — an object store, say.
        const QJsonObject system = result.value(QStringLiteral("MetadataInfo"))
                                       .toObject()
                                       .value(QStringLiteral("System"))
                                       .toObject();
        if (system.contains(QStringLiteral("mode"))) {
            capabilities.reportsMode = true;
            capabilities.modeReadOnly = system.value(QStringLiteral("mode"))
                                            .toObject()
                                            .value(QStringLiteral("ReadOnly"))
                                            .toBool();
        }

        m_capabilities.insert(fs, capabilities);
        applyCapabilities(fs, capabilities);
    });

    connect(call, &RcCall::failed, this, [this, call, fs](const RcError &) {
        if (m_infoCall == call)
            m_infoCall = nullptr;
        // A backend that will not describe itself gets the honest default: no
        // hash offered, and a reason that says we could not ask.
        applyCapabilities(fs, Capabilities());
    });
}

void FileInfo::applyCapabilities(const QString &fs, const Capabilities &capabilities) {
    if (fs != m_fs)
        return;
    m_hashType = preferredHash(capabilities.hashes);
    updateCapabilityText();
    emit capabilitiesChanged();
}

void FileInfo::updateCapabilityText() {
    const auto found = m_capabilities.constFind(m_fs);
    if (found == m_capabilities.constEnd()) {
        m_permissionsReason.clear();
        return;
    }

    const QString backend = fileinfo::backendOf(m_fs);
    const QString label =
        backend.isEmpty() ? tr("This backend") : tr("rclone's %1 backend").arg(backend);

    if (!found->reportsMode) {
        m_permissionsReason = tr("%1 reports no POSIX permissions, so there is "
                                 "nothing here to show or change.")
                                  .arg(label);
        return;
    }
    if (found->modeReadOnly) {
        m_permissionsReason = tr("%1 reports the mode as read-only.").arg(label);
        return;
    }
    // The common case, and the honest one: rclone can read the mode here and
    // has no endpoint that would set it.
    m_permissionsReason = tr("rclone exposes no chmod endpoint, so permissions "
                             "can be read here but not changed.");
}

void FileInfo::fetchChecksum() {
    if (!canHash() || m_hashing || !m_client || !m_client->hasEndpoint())
        return;
    if (m_hashCall)
        m_hashCall->abort();

    m_hashing = true;
    emit hashingChanged();

    const QString requested = m_path;
    const QString type = m_hashType;
    RcCall *call = m_client->call(QLatin1String(kHashFile),
                                  {{QStringLiteral("fs"), m_fs},
                                   {QStringLiteral("remote"), requested},
                                   {QStringLiteral("hashType"), type}});
    m_hashCall = call;

    connect(call, &RcCall::finished, this,
            [this, call, requested](const QJsonObject &result) {
        if (m_hashCall == call)
            m_hashCall = nullptr;
        m_hashing = false;
        emit hashingChanged();
        // The selection may have moved on while a large object was read; a
        // checksum belongs to the file it was asked for and to no other.
        if (requested != m_path)
            return;
        m_checksum = result.value(QStringLiteral("hash")).toString();
        emit checksumChanged();
    });

    connect(call, &RcCall::failed, this, [this, call](const RcError &error) {
        if (m_hashCall == call)
            m_hashCall = nullptr;
        m_hashing = false;
        emit hashingChanged();
        setError(error.message);
    });
}

void FileInfo::setLoading(bool loading) {
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

void FileInfo::setError(const QString &error) {
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}
