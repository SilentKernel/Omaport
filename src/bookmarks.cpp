#include "bookmarks.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStandardPaths>

#include <algorithm>
#include <cstdio>

#include "keychain.h"
#include "rcclient.h"
#include "rcdaemon.h"

namespace {

// Everything that ends a value or a key in rclone's connection-string parser,
// plus the quote characters themselves. A value carrying any of these has to
// be quoted or the parser silently reads half of it as another parameter.
constexpr QLatin1StringView kSpecials(",:=\"' \t");

// The store's on-disk shape. Bumped when the format changes; there are no
// migration shims, by project policy.
constexpr int kStoreVersion = 1;

QString defaultStorePath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("bookmarks.json"));
}

QMap<QString, QString> optionsFromJson(const QJsonObject &json) {
    QMap<QString, QString> options;
    const QJsonObject object = json.value(QStringLiteral("options")).toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        options.insert(it.key(), it.value().toString());
    return options;
}

// The auth mode as it is written to disk. Absent means Default, so a bookmark
// saved before the SFTP auth selector existed keeps behaving exactly as it did.
QString authToString(Bookmark::Auth auth) {
    switch (auth) {
    case Bookmark::Agent:
        return QStringLiteral("agent");
    case Bookmark::KeyFile:
        return QStringLiteral("keyFile");
    case Bookmark::Password:
        return QStringLiteral("password");
    case Bookmark::Default:
        break;
    }
    return {};
}

Bookmark::Auth authFromString(const QString &value) {
    if (value == QLatin1String("agent"))
        return Bookmark::Agent;
    if (value == QLatin1String("keyFile"))
        return Bookmark::KeyFile;
    if (value == QLatin1String("password"))
        return Bookmark::Password;
    // Anything else — including a mode a later version invented — is the
    // backend's normal way, which is always safe to fall back to.
    return Bookmark::Default;
}

} // namespace

QString Bookmark::displayName() const {
    if (!nickname.isEmpty())
        return nickname;
    if (!user.isEmpty() && !host.isEmpty())
        return user + QLatin1Char('@') + host;
    if (!host.isEmpty())
        return host;
    const Protocol &p = protocol();
    return p.isValid() ? p.name : type;
}

QString Bookmark::subtitle() const {
    if (!user.isEmpty() && !host.isEmpty())
        return user + QLatin1Char('@') + host;
    if (!host.isEmpty())
        return host;
    return path;
}

QJsonObject Bookmark::toJson() const {
    QJsonObject json;
    json.insert(QStringLiteral("id"), id.toString(QUuid::WithoutBraces));
    json.insert(QStringLiteral("nickname"), nickname);
    json.insert(QStringLiteral("type"), type);
    json.insert(QStringLiteral("host"), host);
    json.insert(QStringLiteral("port"), port);
    json.insert(QStringLiteral("user"), user);
    json.insert(QStringLiteral("path"), path);
    json.insert(QStringLiteral("comment"), comment);
    if (lastUsed.isValid())
        json.insert(QStringLiteral("lastUsed"), lastUsed.toString(Qt::ISODate));
    // Absent means "follow the protocol": writing a bool unconditionally would
    // freeze today's default into every bookmark ever saved.
    if (permissionsOverride != Inherit)
        json.insert(QStringLiteral("showPermissions"), permissionsOverride == On);
    if (const QString mode = authToString(auth); !mode.isEmpty())
        json.insert(QStringLiteral("auth"), mode);

    QJsonObject encoded;
    for (auto it = options.constBegin(); it != options.constEnd(); ++it)
        encoded.insert(it.key(), it.value());
    json.insert(QStringLiteral("options"), encoded);

    return json;
}

Bookmark Bookmark::fromJson(const QJsonObject &json) {
    Bookmark bookmark;
    bookmark.id = QUuid::fromString(json.value(QStringLiteral("id")).toString());
    if (bookmark.id.isNull())
        bookmark.id = QUuid::createUuid();
    bookmark.nickname = json.value(QStringLiteral("nickname")).toString();
    bookmark.type = json.value(QStringLiteral("type")).toString();
    bookmark.host = json.value(QStringLiteral("host")).toString();
    bookmark.port = json.value(QStringLiteral("port")).toInt();
    bookmark.user = json.value(QStringLiteral("user")).toString();
    bookmark.path = json.value(QStringLiteral("path")).toString();
    bookmark.comment = json.value(QStringLiteral("comment")).toString();
    bookmark.lastUsed = QDateTime::fromString(
        json.value(QStringLiteral("lastUsed")).toString(), Qt::ISODate);
    bookmark.options = optionsFromJson(json);
    if (const QJsonValue value = json.value(QStringLiteral("showPermissions")); value.isBool())
        bookmark.permissionsOverride = value.toBool() ? On : Off;
    bookmark.auth = authFromString(json.value(QStringLiteral("auth")).toString());
    return bookmark;
}

QVariantMap Bookmark::toVariantMap() const {
    QVariantMap map;
    map.insert(QStringLiteral("id"), id.toString(QUuid::WithoutBraces));
    map.insert(QStringLiteral("nickname"), nickname);
    map.insert(QStringLiteral("type"), type);
    map.insert(QStringLiteral("host"), host);
    map.insert(QStringLiteral("port"), port);
    map.insert(QStringLiteral("user"), user);
    map.insert(QStringLiteral("path"), path);
    map.insert(QStringLiteral("comment"), comment);
    map.insert(QStringLiteral("displayName"), displayName());
    map.insert(QStringLiteral("subtitle"), subtitle());
    map.insert(QStringLiteral("permissionsOverride"), permissionsOverride);
    map.insert(QStringLiteral("auth"), static_cast<int>(auth));

    QVariantMap encoded;
    for (auto it = options.constBegin(); it != options.constEnd(); ++it)
        encoded.insert(it.key(), it.value());
    map.insert(QStringLiteral("options"), encoded);

    return map;
}

Bookmark Bookmark::fromVariantMap(const QVariantMap &map) {
    Bookmark bookmark;
    bookmark.id = QUuid::fromString(map.value(QStringLiteral("id")).toString());
    bookmark.nickname = map.value(QStringLiteral("nickname")).toString();
    bookmark.type = map.value(QStringLiteral("type")).toString();
    bookmark.host = map.value(QStringLiteral("host")).toString();
    bookmark.port = map.value(QStringLiteral("port")).toInt();
    bookmark.user = map.value(QStringLiteral("user")).toString();
    bookmark.path = map.value(QStringLiteral("path")).toString();
    bookmark.comment = map.value(QStringLiteral("comment")).toString();
    if (map.contains(QStringLiteral("permissionsOverride")))
        bookmark.permissionsOverride = map.value(QStringLiteral("permissionsOverride")).toInt();
    if (map.contains(QStringLiteral("auth")))
        bookmark.auth = static_cast<Auth>(map.value(QStringLiteral("auth")).toInt());

    const QVariantMap options = map.value(QStringLiteral("options")).toMap();
    for (auto it = options.constBegin(); it != options.constEnd(); ++it)
        bookmark.options.insert(it.key(), it.value().toString());

    return bookmark;
}

QString bookmarks::quoteValue(const QString &value) {
    bool needsQuotes = false;
    for (const QChar ch : value) {
        if (kSpecials.contains(ch)) {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes)
        return value;

    // rclone doubles an embedded quote rather than backslash-escaping it, and
    // treats `\` as an ordinary character. Doing anything cleverer here would
    // corrupt Windows paths and SMB domains.
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

Bookmark bookmarks::fromUrl(const QUrl &url, QString *secret) {
    if (secret)
        secret->clear();

    Bookmark bookmark;
    if (!url.isValid() || url.host().isEmpty())
        return bookmark;

    // The schemes a desktop actually hands over. WebDAV arrives as dav/davs
    // (RFC 4918's own registration) as well as the webdav people type.
    const QString scheme = url.scheme().toLower();
    QString type;
    bool secureDav = false;
    if (scheme == QLatin1String("sftp") || scheme == QLatin1String("ssh")) {
        type = QStringLiteral("sftp");
    } else if (scheme == QLatin1String("ftp")) {
        type = QStringLiteral("ftp");
    } else if (scheme == QLatin1String("ftps")) {
        type = QStringLiteral("ftps");
    } else if (scheme == QLatin1String("ftpes")) {
        type = QStringLiteral("ftpes");
    } else if (scheme == QLatin1String("smb")) {
        type = QStringLiteral("smb");
    } else if (scheme == QLatin1String("webdav") || scheme == QLatin1String("davs")) {
        type = QStringLiteral("webdav");
        secureDav = true;
    } else if (scheme == QLatin1String("dav")) {
        type = QStringLiteral("webdav");
    } else {
        return bookmark;
    }

    bookmark.type = type;
    bookmark.user = url.userName();
    if (secret)
        *secret = url.password();

    // A path is a path everywhere except WebDAV, where the server lives at a
    // URL and the browser opens at its root: there is no way to tell which
    // part of /remote.php/dav/files/me is the server and which is the folder,
    // so the whole thing addresses the server.
    if (type == QLatin1String("webdav")) {
        QUrl serverUrl;
        serverUrl.setScheme(secureDav ? QStringLiteral("https") : QStringLiteral("http"));
        serverUrl.setHost(url.host());
        if (url.port() > 0)
            serverUrl.setPort(url.port());
        serverUrl.setPath(url.path());
        bookmark.host = serverUrl.toString(QUrl::StripTrailingSlash);
    } else {
        bookmark.host = url.host();
        if (url.port() > 0)
            bookmark.port = url.port();
        bookmark.path = url.path();
    }

    return bookmark;
}

QString bookmarks::displayNameForUrl(const QUrl &url) {
    // Everything but the password, which is the one part of a URL that must
    // never reach a window title.
    QString name = url.host();
    if (url.port() > 0)
        name += QLatin1Char(':') + QString::number(url.port());
    if (!url.userName().isEmpty())
        name = url.userName() + QLatin1Char('@') + name;
    const QString path = url.path();
    if (!path.isEmpty() && path != QLatin1String("/"))
        name += path;
    return name;
}

QString bookmarks::connectionString(const Bookmark &bookmark, const QString &secret,
                                    const QString &path) {
    const Protocol &protocol = bookmark.protocol();
    if (!protocol.isValid() || !protocol.isConnectable())
        return {};

    const QString remotePath = path.isEmpty() ? bookmark.path : path;

    QStringList parameters;
    const auto add = [&parameters](const QString &key, const QString &value) {
        // An absent value is left out entirely. `key=` is not the same thing
        // as "unset" to rclone, and can override a sensible default with "".
        if (key.isEmpty() || value.isEmpty())
            return;
        parameters.append(key + QLatin1Char('=') + quoteValue(value));
    };

    if (protocol.has(Protocol::Host))
        add(protocol.hostKey, bookmark.host);
    // A port equal to the backend's own default is noise; rclone already knows.
    if (protocol.has(Protocol::Port) && bookmark.port > 0
        && bookmark.port != protocol.defaultPort)
        add(QStringLiteral("port"), QString::number(bookmark.port));
    if (protocol.has(Protocol::User))
        add(protocol.userKey, bookmark.user);
    // Agent and Key file both mean "not a password": rclone only contacts an
    // ssh-agent when the remote names none of pass, key_file, key_pem or
    // ask_password, so a stray pass= would quietly disable the very thing the
    // user asked for.
    const bool wantsPassword =
        bookmark.auth == Bookmark::Default || bookmark.auth == Bookmark::Password;
    if (protocol.has(Protocol::Password) && wantsPassword)
        add(protocol.passKey, secret);

    const QString keyFileKey = Protocol::optionKey(Protocol::KeyFile);
    // QMap iterates sorted by key, so the string is stable run to run — which
    // is what makes exact-string tests worth writing.
    for (auto it = bookmark.options.constBegin(); it != bookmark.options.constEnd(); ++it) {
        // The key file is the one option a mode can veto: naming it is exactly
        // what turns the agent off, so an Agent bookmark must not carry one
        // even if it has one saved from a previous choice.
        if (it.key() == keyFileKey && bookmark.auth != Bookmark::KeyFile
            && bookmark.auth != Bookmark::Default)
            continue;
        add(it.key(), it.value());
    }
    for (auto it = protocol.fixed.constBegin(); it != protocol.fixed.constEnd(); ++it)
        add(it.key(), it.value());

    QString fs = QLatin1Char(':') + protocol.type;
    if (!parameters.isEmpty())
        fs += QLatin1Char(',') + parameters.join(QLatin1Char(','));
    // The path is not a parameter: it follows the closing colon verbatim, and
    // rclone reads it to the end of the string. Nothing here needs quoting.
    fs += QLatin1Char(':') + remotePath;
    return fs;
}

BookmarkModel::BookmarkModel(QObject *parent)
    : QAbstractListModel(parent), m_storePath(defaultStorePath()) {}

void BookmarkModel::setStorePath(const QString &path) {
    m_storePath = path;
    setError(QString());
}

int BookmarkModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_items.size();
}

QVariant BookmarkModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_items.size())
        return {};
    const Bookmark &bookmark = m_items.at(index.row());

    switch (role) {
    case IdRole:
        return bookmark.id.toString(QUuid::WithoutBraces);
    case NicknameRole:
        return bookmark.nickname;
    case TypeRole:
        return bookmark.type;
    case ProtocolNameRole:
        return bookmark.protocol().isValid() ? bookmark.protocol().name : bookmark.type;
    case HostRole:
        return bookmark.host;
    case PortRole:
        return bookmark.port;
    case UserRole:
        return bookmark.user;
    case PathRole:
        return bookmark.path;
    case Qt::DisplayRole:
    case DisplayNameRole:
        return bookmark.displayName();
    case SubtitleRole:
        return bookmark.subtitle();
    case LastUsedRole:
        return bookmark.lastUsed;
    case ConnectableRole:
        return bookmark.protocol().isValid() && bookmark.protocol().isConnectable();
    default:
        return {};
    }
}

QHash<int, QByteArray> BookmarkModel::roleNames() const {
    return {
        {IdRole, "bookmarkId"},        {NicknameRole, "nickname"},
        {TypeRole, "type"},            {ProtocolNameRole, "protocolName"},
        {HostRole, "host"},            {PortRole, "port"},
        {UserRole, "user"},            {PathRole, "path"},
        {DisplayNameRole, "displayName"}, {SubtitleRole, "subtitle"},
        {LastUsedRole, "lastUsed"},    {ConnectableRole, "connectable"},
    };
}

bool BookmarkModel::load() {
    QFile file(m_storePath);
    if (!file.exists()) {
        // A fresh install, not a problem.
        beginResetModel();
        m_items.clear();
        endResetModel();
        setError(QString());
        emit countChanged();
        return true;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        setError(tr("Could not read %1: %2").arg(m_storePath, file.errorString()), true);
        return false;
    }

    const QByteArray contents = file.readAll();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(contents, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        // The file stays exactly as it is. Whatever is in there, it is the
        // user's, and a parser we lost an argument with is no reason to delete
        // it.
        setError(tr("%1 is damaged (%2). Your bookmarks were not loaded, and the "
                    "file has been left untouched.")
                     .arg(QFileInfo(m_storePath).fileName(), parseError.errorString()),
                 true);
        beginResetModel();
        m_items.clear();
        endResetModel();
        emit countChanged();
        return false;
    }

    QVector<Bookmark> loaded;
    const QJsonArray array = document.object().value(QStringLiteral("bookmarks")).toArray();
    loaded.reserve(array.size());
    for (const auto &value : array) {
        const Bookmark bookmark = Bookmark::fromJson(value.toObject());
        if (bookmark.isValid())
            loaded.append(bookmark);
    }

    beginResetModel();
    m_items = loaded;
    sortItems();
    endResetModel();
    setError(QString());
    emit countChanged();
    return true;
}

bool BookmarkModel::persist() {
    if (m_loadFailed) {
        // Refusing to write is the whole point: the file on disk holds
        // something we could not read, and overwriting it would destroy it.
        setError(tr("Bookmarks were not saved: %1 could not be read and will not be "
                    "overwritten.")
                     .arg(QFileInfo(m_storePath).fileName()),
                 true);
        return false;
    }

    QJsonArray array;
    for (const Bookmark &bookmark : std::as_const(m_items))
        array.append(bookmark.toJson());

    QJsonObject root;
    root.insert(QStringLiteral("version"), kStoreVersion);
    root.insert(QStringLiteral("bookmarks"), array);
    const QByteArray contents = QJsonDocument(root).toJson(QJsonDocument::Indented);

    QDir().mkpath(QFileInfo(m_storePath).absolutePath());

    // Temp file, flushed to disk, then renamed over the target: either the old
    // file or the new one is there, never a half-written one.
    const QString tmpPath = m_storePath + QStringLiteral(".tmp");
    {
        QFile tmp(tmpPath);
        if (!tmp.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            setError(tr("Could not write %1: %2").arg(tmpPath, tmp.errorString()));
            return false;
        }
        if (tmp.write(contents) != contents.size() || !tmp.flush()) {
            setError(tr("Could not write %1: %2").arg(tmpPath, tmp.errorString()));
            tmp.close();
            QFile::remove(tmpPath);
            return false;
        }
        // Only the user's own secrets-adjacent metadata: keep it to 0600.
        tmp.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    }

    if (std::rename(QFile::encodeName(tmpPath).constData(),
                    QFile::encodeName(m_storePath).constData())
        != 0) {
        setError(tr("Could not replace %1. Your previous bookmarks are still there.")
                     .arg(m_storePath));
        QFile::remove(tmpPath);
        return false;
    }

    setError(QString());
    return true;
}

Bookmark BookmarkModel::at(int row) const {
    return (row >= 0 && row < m_items.size()) ? m_items.at(row) : Bookmark();
}

Bookmark BookmarkModel::byId(const QUuid &id) const {
    const int row = rowOf(id);
    return row < 0 ? Bookmark() : m_items.at(row);
}

QUuid BookmarkModel::put(const Bookmark &bookmark) {
    Bookmark copy = bookmark;
    if (copy.id.isNull())
        copy.id = QUuid::createUuid();
    if (copy.type.isEmpty())
        return {};

    const int existing = rowOf(copy.id);
    if (existing >= 0) {
        // The connection dialog rebuilds a bookmark from its own fields, and
        // knows nothing about the two the browser owns. Carrying them forward
        // here is what stops pressing Save from resetting a bookmark's place
        // in the recents list and its Permissions preference.
        const Bookmark &previous = m_items.at(existing);
        if (!copy.lastUsed.isValid())
            copy.lastUsed = previous.lastUsed;
        if (copy.permissionsOverride == Bookmark::Inherit)
            copy.permissionsOverride = previous.permissionsOverride;

        m_items[existing] = copy;
        const QModelIndex index = createIndex(existing, 0);
        emit dataChanged(index, index);
        // The nickname may have moved the row: re-sorting is a reset, which is
        // cheap for a list this size and impossible to get wrong.
        beginResetModel();
        sortItems();
        endResetModel();
    } else {
        beginResetModel();
        m_items.append(copy);
        sortItems();
        endResetModel();
        emit countChanged();
    }

    persist();
    return copy.id;
}

bool BookmarkModel::remove(const QUuid &id) {
    const int row = rowOf(id);
    if (row < 0)
        return false;

    beginRemoveRows(QModelIndex(), row, row);
    m_items.remove(row);
    endRemoveRows();
    emit countChanged();

    persist();
    return true;
}

void BookmarkModel::touch(const QUuid &id) {
    const int row = rowOf(id);
    if (row < 0)
        return;
    m_items[row].lastUsed = QDateTime::currentDateTimeUtc();
    const QModelIndex index = createIndex(row, 0);
    emit dataChanged(index, index, {LastUsedRole});
    persist();
}

QVariantMap BookmarkModel::get(const QString &id) const {
    const Bookmark bookmark = byId(QUuid::fromString(id));
    return bookmark.isValid() ? bookmark.toVariantMap() : QVariantMap();
}

void BookmarkModel::setPermissionsOverride(const QString &id, int override) {
    const int row = rowOf(QUuid::fromString(id));
    if (row < 0)
        return;
    if (m_items[row].permissionsOverride == override)
        return;
    m_items[row].permissionsOverride = override;
    const QModelIndex index = createIndex(row, 0);
    emit dataChanged(index, index);
    persist();
}

QString BookmarkModel::put(const QVariantMap &map) {
    return put(Bookmark::fromVariantMap(map)).toString(QUuid::WithoutBraces);
}

bool BookmarkModel::remove(const QString &id) { return remove(QUuid::fromString(id)); }

QString BookmarkModel::duplicate(const QString &id) {
    Bookmark bookmark = byId(QUuid::fromString(id));
    if (!bookmark.isValid())
        return {};

    // A new uuid, so the copy gets its own keyring entry rather than sharing —
    // and deleting one can never take the other's password with it.
    bookmark.id = QUuid::createUuid();
    bookmark.nickname = tr("%1 copy").arg(bookmark.displayName());
    bookmark.lastUsed = QDateTime();
    return put(bookmark).toString(QUuid::WithoutBraces);
}

void BookmarkModel::touch(const QString &id) { touch(QUuid::fromString(id)); }

QVariantList BookmarkModel::list() const {
    QVariantList result;
    result.reserve(m_items.size());
    for (const Bookmark &bookmark : m_items)
        result.append(bookmark.toVariantMap());
    return result;
}

QVariantList BookmarkModel::recent(int max) const {
    QVector<Bookmark> used;
    for (const Bookmark &bookmark : m_items) {
        if (bookmark.lastUsed.isValid())
            used.append(bookmark);
    }
    std::sort(used.begin(), used.end(), [](const Bookmark &a, const Bookmark &b) {
        return a.lastUsed > b.lastUsed;
    });

    QVariantList out;
    for (int i = 0; i < used.size() && i < max; ++i)
        out.append(used.at(i).toVariantMap());
    return out;
}

void BookmarkModel::sortItems() {
    std::sort(m_items.begin(), m_items.end(), [](const Bookmark &a, const Bookmark &b) {
        const int order = a.displayName().compare(b.displayName(), Qt::CaseInsensitive);
        // Ties broken by id so the order never depends on insertion history.
        return order != 0 ? order < 0 : a.id < b.id;
    });
}

int BookmarkModel::rowOf(const QUuid &id) const {
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).id == id)
            return i;
    }
    return -1;
}

void BookmarkModel::setError(const QString &error, bool loadFailure) {
    if (m_error == error && m_loadFailed == (loadFailure && !error.isEmpty()))
        return;
    m_error = error;
    m_loadFailed = loadFailure && !error.isEmpty();
    emit errorChanged();
}

Connector::Connector(BookmarkModel *bookmarks, Keychain *keychain, RcDaemon *daemon,
                     QObject *parent)
    : QObject(parent), m_bookmarks(bookmarks), m_keychain(keychain), m_daemon(daemon) {}

void Connector::resolve(const QString &bookmarkId, const QString &path) {
    const QUuid id = QUuid::fromString(bookmarkId);
    const Bookmark bookmark = m_bookmarks ? m_bookmarks->byId(id) : Bookmark();
    if (!bookmark.isValid()) {
        emit failed(bookmarkId, tr("That bookmark no longer exists."));
        return;
    }

    const Protocol &protocol = bookmark.protocol();
    if (!protocol.isValid()) {
        emit failed(bookmarkId,
                    tr("This bookmark uses a protocol Omaport does not know: %1.")
                        .arg(bookmark.type));
        return;
    }
    if (!protocol.isConnectable()) {
        emit failed(bookmarkId, protocol.note);
        return;
    }

    // A bookmark that authenticates by agent or by key file has no password to
    // fetch, and asking the keyring for one would put a dialog in front of a
    // user who deliberately chose neither.
    const bool wantsPassword =
        bookmark.auth == Bookmark::Default || bookmark.auth == Bookmark::Password;
    if (!protocol.has(Protocol::Password) || !wantsPassword || !m_keychain) {
        emitResolved(bookmark, QString(), path);
        return;
    }

    // One-shot: this context object owns both connections and dies with the
    // answer, so concurrent resolves never cross-talk.
    QObject *context = new QObject(this);
    connect(m_keychain, &Keychain::found, context,
            [this, context, bookmark, path](const QUuid &gotId, const QString &secret) {
                if (gotId != bookmark.id)
                    return;
                context->deleteLater();
                obscureThenEmit(bookmark, secret, path);
            });
    connect(m_keychain, &Keychain::lookupFailed, context,
            [this, context, bookmark](const QUuid &gotId, const QString &message) {
                if (gotId != bookmark.id)
                    return;
                context->deleteLater();
                emit failed(bookmark.id.toString(QUuid::WithoutBraces),
                            tr("Could not read the password from the keyring: %1")
                                .arg(message));
            });

    m_keychain->lookup(bookmark.id);
}

void Connector::resolveWith(const Bookmark &bookmark, const QString &secret,
                            const QString &path) {
    const Protocol &protocol = bookmark.protocol();
    if (!protocol.isValid() || !protocol.isConnectable()) {
        emit failed(bookmark.id.toString(QUuid::WithoutBraces),
                    protocol.isValid() ? protocol.note
                                       : tr("This bookmark uses a protocol Omaport does "
                                            "not know: %1.")
                                             .arg(bookmark.type));
        return;
    }
    obscureThenEmit(bookmark, secret, path);
}

void Connector::obscureThenEmit(const Bookmark &bookmark, const QString &secret,
                                const QString &path) {
    // Only rclone's `pass`-style options are obscured. An S3 secret key is
    // stored verbatim, and obscuring it would break authentication silently.
    if (secret.isEmpty() || !bookmark.protocol().obscurePass) {
        emitResolved(bookmark, secret, path);
        return;
    }

    const QByteArray digest =
        QCryptographicHash::hash(secret.toUtf8(), QCryptographicHash::Sha256);
    if (const QString cached = m_obscured.value(digest); !cached.isEmpty()) {
        emitResolved(bookmark, cached, path);
        return;
    }

    if (!m_daemon || !m_daemon->isReady() || !m_daemon->client()) {
        const QString message = m_daemon && !m_daemon->message().isEmpty()
                                    ? m_daemon->message()
                                    : tr("The rclone engine is not running.");
        emit failed(bookmark.id.toString(QUuid::WithoutBraces), message);
        return;
    }

    // core/obscure rather than `rclone obscure`: the plaintext travels in a
    // POST body to our own authenticated daemon, never on a command line
    // another process could read out of /proc.
    RcCall *call = m_daemon->client()->call(QStringLiteral("core/obscure"),
                                            {{QStringLiteral("clear"), secret}});
    connect(call, &RcCall::finished, this,
            [this, bookmark, path, digest](const QJsonObject &result) {
                const QString obscured =
                    result.value(QStringLiteral("obscured")).toString();
                if (obscured.isEmpty()) {
                    emit failed(bookmark.id.toString(QUuid::WithoutBraces),
                                tr("The rclone engine could not obscure the password."));
                    return;
                }
                m_obscured.insert(digest, obscured);
                emitResolved(bookmark, obscured, path);
            });
    connect(call, &RcCall::failed, this, [this, bookmark](const RcError &error) {
        emit failed(bookmark.id.toString(QUuid::WithoutBraces), error.message);
    });
}

void Connector::emitResolved(const Bookmark &bookmark, const QString &secret,
                             const QString &path) {
    const QString fs = bookmarks::connectionString(bookmark, secret, path);
    const QString id = bookmark.id.toString(QUuid::WithoutBraces);
    if (fs.isEmpty()) {
        emit failed(id, tr("Omaport cannot build a connection for this bookmark yet."));
        return;
    }
    if (m_bookmarks)
        m_bookmarks->touch(bookmark.id);
    emit resolved(id, fs);
}
