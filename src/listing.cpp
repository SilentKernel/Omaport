#include "listing.h"

#include <algorithm>
#include <iterator>
#include <memory>

#include <QAtomicInteger>
#include <QFileInfo>
#include <QSet>
#include <QJsonArray>
#include <QJsonValue>

#include "navigator.h"
#include "rcclient.h"

namespace {

const char *const kListEndpoint = "operations/list";

// Stats groups have to be unique across every ListingModel there is, not just
// within one: the browser and the local pane each own a model, and two
// listings sharing a group name would read each other's errors. One counter
// for the process settles it.
QAtomicInteger<qint64> g_listingGroup = 0;

// The type icon for a row, by name so the qrc alias is the only place the file
// name appears. Deliberately a small set: a wrong-looking icon is worse than a
// generic one.
QString iconForEntry(const ListingEntry &entry) {
    if (entry.isDir)
        return QStringLiteral("folder");

    const QString mime = entry.mimeType;
    if (mime.startsWith(QLatin1String("image/")))
        return QStringLiteral("file-image");
    if (mime.startsWith(QLatin1String("audio/")) || mime.startsWith(QLatin1String("video/")))
        return QStringLiteral("file-media");
    if (mime.startsWith(QLatin1String("text/")))
        return QStringLiteral("file-text");

    static const QStringList archives = {
        QStringLiteral("application/zip"),      QStringLiteral("application/gzip"),
        QStringLiteral("application/x-tar"),    QStringLiteral("application/x-7z-compressed"),
        QStringLiteral("application/x-xz"),     QStringLiteral("application/x-bzip2"),
    };
    if (archives.contains(mime.section(QLatin1Char(';'), 0, 0).trimmed()))
        return QStringLiteral("file-archive");

    return QStringLiteral("file");
}

ListingEntry entryFromJson(const QJsonObject &json, const QString &directory) {
    ListingEntry entry;
    entry.name = json.value(QStringLiteral("Name")).toString();
    entry.path = navigator::join(directory, entry.name);
    entry.isDir = json.value(QStringLiteral("IsDir")).toBool();
    // A directory's byte count is whatever the backend felt like reporting and
    // means nothing to the user, so it is dropped rather than shown.
    entry.size = entry.isDir
                     ? -1
                     : static_cast<qint64>(json.value(QStringLiteral("Size")).toDouble(-1));
    entry.mimeType = json.value(QStringLiteral("MimeType")).toString();

    const QString modTime = json.value(QStringLiteral("ModTime")).toString();
    if (!modTime.isEmpty())
        entry.modified = QDateTime::fromString(modTime, Qt::ISODateWithMs);

    const QJsonObject metadata = json.value(QStringLiteral("Metadata")).toObject();
    entry.permissions =
        listing::permissionsFromMode(metadata.value(QStringLiteral("mode")).toString());

    return entry;
}

} // namespace

QString listing::humanSize(qint64 bytes) {
    if (bytes < 0)
        return {};
    if (bytes < 1000)
        return QStringLiteral("%1 B").arg(bytes);

    // SI units, the same ones rclone prints, so a size in Omaport and a size in
    // `rclone size` are the same number.
    static const char *const units[] = {"kB", "MB", "GB", "TB", "PB", "EB"};
    constexpr int lastUnit = std::size(units) - 1;

    // Divide once up front rather than starting the index below zero. The old
    // shape leaned on the `bytes < 1000` return above to guarantee the loop ran
    // at least once and left `unit` in range -- true, but stated thirty lines
    // away from the subscript that depended on it.
    double value = static_cast<double>(bytes) / 1000.0;
    int unit = 0;
    while (value >= 1000.0 && unit < lastUnit) {
        value /= 1000.0;
        ++unit;
    }
    return QStringLiteral("%1 %2")
        .arg(QString::number(value, 'f', value < 10.0 ? 1 : 0))
        .arg(QLatin1String(units[unit]));
}

QString listing::permissionsFromMode(const QString &mode) {
    if (mode.isEmpty())
        return {};
    bool ok = false;
    const uint value = mode.toUInt(&ok, 8);
    if (!ok)
        return {};

    QString text;
    switch (value & 0170000u) {
    case 0040000u: text = QStringLiteral("d"); break;
    case 0120000u: text = QStringLiteral("l"); break;
    case 0140000u: text = QStringLiteral("s"); break;
    case 0010000u: text = QStringLiteral("p"); break;
    default:       text = QStringLiteral("-"); break;
    }

    for (int shift = 6; shift >= 0; shift -= 3) {
        const uint bits = (value >> shift) & 07u;
        text += (bits & 04u) ? QLatin1Char('r') : QLatin1Char('-');
        text += (bits & 02u) ? QLatin1Char('w') : QLatin1Char('-');
        text += (bits & 01u) ? QLatin1Char('x') : QLatin1Char('-');
    }
    return text;
}

QString listing::fsWithSubpath(const QString &fs, const QString &subpath) {
    const QString leaf = navigator::normalize(subpath);
    if (fs.isEmpty() || leaf.isEmpty())
        return fs;
    // rclone reads everything after the connection string's closing colon as
    // the path, verbatim and to the end. So this is a plain append — and
    // commas, spaces and colons in `leaf` need no quoting because the parser
    // has already stopped looking for separators by then.
    QString base = fs;
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    return base + QLatin1Char('/') + leaf;
}

QString listing::duplicateName(const QString &name, bool isDir) {
    const QString suffix = QStringLiteral(" (copy)");
    if (isDir)
        return name + suffix;

    // completeSuffix keeps `.tar.gz` whole, so a duplicate of an archive is
    // still recognisably an archive.
    const QFileInfo info(name);
    const QString base = info.completeBaseName();
    const QString extension = info.completeSuffix();
    if (base.isEmpty() || extension.isEmpty())
        return name + suffix;
    return base + suffix + QLatin1Char('.') + extension;
}

ListingModel::ListingModel(QObject *parent) : QAbstractTableModel(parent) {}

void ListingModel::setClient(RcClient *client) { m_client = client; }

int ListingModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_view.size();
}

int ListingModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

const ListingEntry &ListingModel::entry(int row) const {
    static const ListingEntry empty;
    if (row < 0 || row >= m_view.size())
        return empty;
    return m_rows.at(m_view.at(row));
}

ListingEntry ListingModel::entryByName(const QString &name) const {
    for (const ListingEntry &candidate : m_rows) {
        if (candidate.name == name)
            return candidate;
    }
    return {};
}

QVariantMap ListingModel::get(int row) const {
    if (row < 0 || row >= m_view.size())
        return {};
    const ListingEntry &item = entry(row);
    return {
        {QStringLiteral("name"), item.name},
        {QStringLiteral("path"), item.path},
        {QStringLiteral("isDir"), item.isDir},
        {QStringLiteral("size"), item.size},
        {QStringLiteral("humanSize"), listing::humanSize(item.size)},
        {QStringLiteral("mimeType"), item.mimeType},
        {QStringLiteral("permissions"), item.permissions},
        {QStringLiteral("iconName"), iconForEntry(item)},
    };
}

QVariant ListingModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_view.size())
        return {};
    const ListingEntry &row = entry(index.row());

    switch (role) {
    case NameRole: return row.name;
    case PathRole: return row.path;
    case IsDirRole: return row.isDir;
    case SizeRole: return row.size;
    case HumanSizeRole: return listing::humanSize(row.size);
    case ModifiedRole: return row.modified;
    case ModifiedTextRole:
        return row.modified.isValid()
                   ? row.modified.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                   : QString();
    case MimeTypeRole: return row.mimeType;
    case PermissionsRole: return row.permissions;
    case IconNameRole: return iconForEntry(row);
    default: break;
    }

    if (role != Qt::DisplayRole)
        return {};

    // The display role is what a plain TableView delegate binds to, so every
    // column has to answer it with the text that column shows.
    switch (index.column()) {
    case NameColumn: return row.name;
    case SizeColumn: return listing::humanSize(row.size);
    case ModifiedColumn: return data(index, ModifiedTextRole);
    case PermissionsColumn: return row.permissions;
    default: return {};
    }
}

QVariant ListingModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);

    switch (section) {
    case NameColumn: return tr("Name");
    case SizeColumn: return tr("Size");
    case ModifiedColumn: return tr("Modified");
    case PermissionsColumn: return tr("Permissions");
    default: return {};
    }
}

QHash<int, QByteArray> ListingModel::roleNames() const {
    return {
        {Qt::DisplayRole, "display"},
        {NameRole, "name"},
        {PathRole, "path"},
        {IsDirRole, "isDir"},
        {SizeRole, "size"},
        {HumanSizeRole, "humanSize"},
        {ModifiedRole, "modified"},
        {ModifiedTextRole, "modifiedText"},
        {MimeTypeRole, "mimeType"},
        {PermissionsRole, "permissions"},
        {IconNameRole, "iconName"},
    };
}

void ListingModel::load(const QString &fs, const QString &path) {
    const QString target = navigator::normalize(path);
    const bool sameLocation = fs == m_fs && target == m_path;

    m_fs = fs;
    m_path = target;
    if (!sameLocation)
        emit locationChanged();

    if (m_fs.isEmpty()) {
        clear();
        return;
    }
    fetch(true);
}

void ListingModel::refresh() {
    if (m_fs.isEmpty())
        return;
    invalidate(m_path);
    fetch(false);
}

void ListingModel::clear() {
    if (m_inFlight) {
        m_inFlight->abort();
        m_inFlight = nullptr;
    }
    if (m_statsCall) {
        m_statsCall->abort();
        m_statsCall = nullptr;
    }
    setLoading(false);
    m_fs.clear();
    m_path.clear();
    invalidateAll();
    applyEntries({});
    setError(QString());
    emit locationChanged();
}

void ListingModel::clearError() { setError(QString()); }

void ListingModel::fetch(bool useCache) {
    // Whatever was in flight was for a directory nobody is looking at any
    // more. RcCall::abort() guarantees it emits nothing after this point, so
    // the navigate-away race cannot deliver a stale listing.
    if (m_inFlight) {
        m_inFlight->abort();
        m_inFlight = nullptr;
    }
    if (m_statsCall) {
        m_statsCall->abort();
        m_statsCall = nullptr;
    }

    if (useCache) {
        QVector<ListingEntry> cached;
        if (cacheLookup(m_path, &cached)) {
            setLoading(false);
            setError(QString());
            applyEntries(cached);
            emit loaded(m_path);
            return;
        }
    }

    if (!m_client || !m_client->hasEndpoint()) {
        setLoading(false);
        setError(tr("The rclone engine is not running."));
        return;
    }

    QJsonObject options{
        {QStringLiteral("showHash"), false},
        {QStringLiteral("noModTime"), false},
        // The only way permissions reach a listing — and the reason it is not
        // on by default for object stores.
        {QStringLiteral("metadata"), m_showPermissions},
    };

    setLoading(true);
    const QString requested = m_path;
    // Tagging the call puts whatever rclone logs while serving it into a stats
    // group of its own, which is the only place a half-failed listing reports
    // itself. See checkGroupForErrors().
    const QString group = QStringLiteral("omaport/list/%1").arg(g_listingGroup.fetchAndAddOrdered(1) + 1);
    RcCall *call = m_client->call(QLatin1String(kListEndpoint),
                                  {{QStringLiteral("fs"), m_fs},
                                   {QStringLiteral("remote"), requested},
                                   {QStringLiteral("_group"), group},
                                   {QStringLiteral("opt"), options}});
    m_inFlight = call;

    connect(call, &RcCall::finished, this,
            [this, call, requested, group](const QJsonObject &result) {
        if (m_inFlight == call)
            m_inFlight = nullptr;
        setLoading(false);
        setError(QString());

        QVector<ListingEntry> entries;
        const QJsonArray list = result.value(QStringLiteral("list")).toArray();
        entries.reserve(list.size());
        for (const auto &value : list)
            entries.append(entryFromJson(value.toObject(), requested));

        cacheStore(requested, entries);
        applyEntries(entries);
        emit loaded(requested);
        checkGroupForErrors(group);
    });

    connect(call, &RcCall::failed, this, [this, call](const RcError &error) {
        if (m_inFlight == call)
            m_inFlight = nullptr;
        setLoading(false);
        // The rows stay exactly as they were: a failed listing shows an error
        // bar over the directory you were looking at, not an empty table.
        setError(error.message);
    });
}

void ListingModel::checkGroupForErrors(const QString &group) {
    if (m_statsCall) {
        m_statsCall->abort();
        m_statsCall = nullptr;
    }
    if (!m_client || !m_client->hasEndpoint())
        return;

    RcCall *stats = m_client->call(QStringLiteral("core/stats"),
                                   {{QStringLiteral("group"), group}});
    m_statsCall = stats;

    connect(stats, &RcCall::finished, this, [this, stats, group](const QJsonObject &result) {
        if (m_statsCall == stats)
            m_statsCall = nullptr;
        // The group has served its purpose; leaving it behind would grow the
        // daemon's stats table for the life of the session.
        if (m_client && m_client->hasEndpoint())
            m_client->call(QStringLiteral("core/stats-delete"),
                           {{QStringLiteral("group"), group}});

        if (result.value(QStringLiteral("errors")).toInt() <= 0)
            return;
        const QString message = result.value(QStringLiteral("lastError")).toString();
        // rclone's own words again — "permission denied" and the path, which is
        // what the browser needs to show the right empty state.
        setError(message.isEmpty() ? tr("rclone could not read this folder.") : message);
    });
    connect(stats, &RcCall::failed, this, [this, stats](const RcError &) {
        if (m_statsCall == stats)
            m_statsCall = nullptr;
        // A stats probe that fails tells us nothing; it must not manufacture an
        // error for a listing that arrived perfectly well.
    });
}

void ListingModel::applyEntries(const QVector<ListingEntry> &entries) {
    beginResetModel();
    m_rows = entries;
    m_view = projection();
    endResetModel();
    emit countChanged();
}

void ListingModel::rebuildView() {
    beginResetModel();
    m_view = projection();
    endResetModel();
    emit countChanged();
}

// The filtered, sorted index vector for the rows currently held. Separate from
// the model reset around it so a fresh listing and a re-sort share one
// definition of what the view is.
QVector<int> ListingModel::projection() const {
    QVector<int> view;
    view.reserve(m_rows.size());

    const QString needle = m_filter.trimmed();
    for (int i = 0; i < m_rows.size(); ++i) {
        // Hidden before filtered: a filter typed while dotfiles are hidden
        // must not conjure them back.
        if (!m_showHidden && m_rows.at(i).name.startsWith(QLatin1Char('.')))
            continue;
        if (!needle.isEmpty()
            && !m_rows.at(i).name.contains(needle, Qt::CaseInsensitive))
            continue;
        view.append(i);
    }

    const int column = m_sortColumn;
    const bool ascending = m_sortAscending;
    const bool dirsFirst = m_directoriesFirst;
    const QVector<ListingEntry> &rows = m_rows;

    // Sorting indices, never the rows themselves: 50k entries stay put in
    // memory and only this vector of ints moves.
    std::stable_sort(view.begin(), view.end(), [&](int leftIndex, int rightIndex) {
        const ListingEntry &left = rows.at(leftIndex);
        const ListingEntry &right = rows.at(rightIndex);

        // Directories-first outranks the sort column and the direction both:
        // reversing the order must not scatter folders through the files.
        if (dirsFirst && left.isDir != right.isDir)
            return left.isDir;

        int comparison = 0;
        switch (column) {
        case SizeColumn:
            comparison = left.size < right.size ? -1 : (left.size > right.size ? 1 : 0);
            break;
        case ModifiedColumn:
            comparison = left.modified < right.modified ? -1
                                                        : (left.modified > right.modified ? 1 : 0);
            break;
        case PermissionsColumn:
            comparison = QString::compare(left.permissions, right.permissions);
            break;
        case NameColumn:
        default:
            break;
        }

        // Name is the tiebreaker for every column, so equal sizes or equal
        // timestamps still come out in a stable, readable order.
        if (comparison == 0)
            comparison = QString::compare(left.name, right.name, Qt::CaseInsensitive);
        if (comparison == 0)
            comparison = QString::compare(left.name, right.name);

        return ascending ? comparison < 0 : comparison > 0;
    });

    return view;
}

void ListingModel::setLoading(bool loading) {
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

void ListingModel::setError(const QString &error) {
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

void ListingModel::setFilter(const QString &filter) {
    if (m_filter == filter)
        return;
    m_filter = filter;
    emit filterChanged();
    // Filtered in the model, from rows already fetched: no request, no view
    // rebuild in QML.
    rebuildView();
}

void ListingModel::setDirectoriesFirst(bool first) {
    if (m_directoriesFirst == first)
        return;
    m_directoriesFirst = first;
    emit sortChanged();
    rebuildView();
}

int ListingModel::hiddenCount() const {
    if (m_showHidden)
        return 0;
    int hidden = 0;
    for (const ListingEntry &entry : m_rows) {
        if (entry.name.startsWith(QLatin1Char('.')))
            ++hidden;
    }
    return hidden;
}

void ListingModel::setShowHidden(bool show) {
    if (m_showHidden == show)
        return;
    m_showHidden = show;
    emit showHiddenChanged();
    // Held rows, not missing ones: nothing is re-fetched to show a dotfile.
    rebuildView();
}

void ListingModel::setShowPermissions(bool show) {
    if (m_showPermissions == show)
        return;
    m_showPermissions = show;
    emit showPermissionsChanged();
    // The metadata flag is part of the request, so the answer we already have
    // cannot supply it. Everything cached was fetched under the old flag.
    invalidateAll();
    if (!m_fs.isEmpty())
        fetch(false);
}

void ListingModel::sortBy(int column) {
    if (column < 0 || column >= ColumnCount)
        return;
    setSort(column, column == m_sortColumn ? !m_sortAscending : true);
}

void ListingModel::setSort(int column, bool ascending) {
    if (column < 0 || column >= ColumnCount)
        return;
    if (m_sortColumn == column && m_sortAscending == ascending)
        return;
    m_sortColumn = column;
    m_sortAscending = ascending;
    emit sortChanged();
    rebuildView();
}

int ListingModel::findByPrefix(const QString &prefix, int from) const {
    if (prefix.isEmpty() || m_view.isEmpty())
        return -1;
    const int total = m_view.size();
    const int start = qBound(0, from, total - 1);
    for (int offset = 0; offset < total; ++offset) {
        const int row = (start + offset) % total;
        if (entry(row).name.startsWith(prefix, Qt::CaseInsensitive))
            return row;
    }
    return -1;
}

int ListingModel::rowOfName(const QString &name) const {
    for (int row = 0; row < m_view.size(); ++row) {
        if (entry(row).name == name)
            return row;
    }
    return -1;
}

// Keyed by remote *and* path. Two connections both showing their root are
// both the empty path, and keying on the path alone would serve one
// bookmark's listing for another. The newline cannot occur in either half of
// a key rclone would accept, so it makes an unambiguous separator.
QString ListingModel::cacheKey(const QString &path) const {
    return m_fs + QLatin1Char('\n') + path;
}

void ListingModel::cacheStore(const QString &path, const QVector<ListingEntry> &entries) {
    const QString key = cacheKey(path);
    m_cacheOrder.removeAll(key);
    m_cacheOrder.append(key);
    m_cache.insert(key, entries);
    while (m_cacheOrder.size() > CacheLimit)
        m_cache.remove(m_cacheOrder.takeFirst());
}

bool ListingModel::cacheLookup(const QString &path, QVector<ListingEntry> *entries) const {
    const auto it = m_cache.constFind(cacheKey(path));
    if (it == m_cache.constEnd())
        return false;
    *entries = it.value();
    return true;
}

void ListingModel::invalidate(const QString &path) {
    const QString key = cacheKey(path);
    m_cache.remove(key);
    m_cacheOrder.removeAll(key);
}

void ListingModel::invalidateAll() {
    m_cache.clear();
    m_cacheOrder.clear();
}

RcCall *ListingModel::post(const QString &endpoint, const QJsonObject &params) {
    if (!m_client || !m_client->hasEndpoint())
        return nullptr;
    return m_client->call(endpoint, params);
}

void ListingModel::runOperation(const QString &operation, RcCall *call) {
    if (!call) {
        emit operationFinished(operation, false, tr("The rclone engine is not running."));
        return;
    }

    connect(call, &RcCall::finished, this, [this, operation](const QJsonObject &) {
        // Everything this directory held is now wrong, and so is anything
        // cached below it, so the whole cache goes.
        invalidateAll();
        emit operationFinished(operation, true, QString());
        fetch(false);
    });
    connect(call, &RcCall::failed, this, [this, operation](const RcError &error) {
        setError(error.message);
        emit operationFinished(operation, false, error.message);
    });
}

void ListingModel::runBatch(const QString &operation, const QVector<RcCall *> &calls) {
    if (calls.isEmpty())
        return;
    // A null anywhere in the batch means the engine is not running, and none of
    // the others will fare better: say so once rather than per row.
    if (calls.contains(nullptr)) {
        for (RcCall *call : calls) {
            if (call)
                call->abort();
        }
        emit operationFinished(operation, false, tr("The rclone engine is not running."));
        return;
    }

    // Shared because every call in the batch has to see the same tally, and
    // outlives this function because the replies do.
    struct Tally {
        int outstanding = 0;
        QString firstError;
    };
    auto tally = std::make_shared<Tally>();
    tally->outstanding = calls.size();

    const auto settle = [this, operation, tally] {
        if (--tally->outstanding > 0)
            return;
        // Everything this directory held is now wrong, and so is anything
        // cached below it, so the whole cache goes.
        invalidateAll();
        if (!tally->firstError.isEmpty())
            setError(tally->firstError);
        emit operationFinished(operation, tally->firstError.isEmpty(), tally->firstError);
        fetch(false);
    };

    for (RcCall *call : calls) {
        connect(call, &RcCall::finished, this, [settle](const QJsonObject &) { settle(); });
        connect(call, &RcCall::failed, this, [settle, tally](const RcError &error) {
            if (tally->firstError.isEmpty())
                tally->firstError = error.message;
            settle();
        });
    }
}

QVector<ListingEntry> ListingModel::entriesFor(const QVariantList &rows) const {
    QVector<ListingEntry> entries;
    entries.reserve(rows.size());
    QSet<int> seen;
    QList<int> ordered;
    for (const QVariant &value : rows) {
        const int row = value.toInt();
        if (row < 0 || row >= m_view.size() || seen.contains(row))
            continue;
        seen.insert(row);
        ordered.append(row);
    }
    std::sort(ordered.begin(), ordered.end());
    for (int row : std::as_const(ordered))
        entries.append(m_rows.at(m_view.at(row)));
    return entries;
}

void ListingModel::makeDirectory(const QString &name) {
    const QString leaf = name.trimmed();
    if (leaf.isEmpty() || leaf.contains(QLatin1Char('/'))) {
        emit operationFinished(QStringLiteral("mkdir"), false,
                               tr("\"%1\" is not a usable folder name.").arg(name));
        return;
    }
    runOperation(QStringLiteral("mkdir"),
                 post(QStringLiteral("operations/mkdir"),
                      {{QStringLiteral("fs"), m_fs},
                       {QStringLiteral("remote"), navigator::join(m_path, leaf)}}));
}

void ListingModel::rename(int row, const QString &newName) {
    const ListingEntry source = entry(row);
    const QString leaf = newName.trimmed();
    if (source.name.isEmpty() || leaf.isEmpty() || leaf.contains(QLatin1Char('/'))) {
        emit operationFinished(QStringLiteral("rename"), false,
                               tr("\"%1\" is not a usable name.").arg(newName));
        return;
    }
    if (leaf == source.name)
        return;

    const QString destination = navigator::join(m_path, leaf);
    if (source.isDir) {
        // operations/movefile refuses a directory outright ("is a directory
        // not a file"), so a folder rename is a sync/move between two
        // connection strings pointed at the two names.
        runOperation(QStringLiteral("rename"),
                     post(QStringLiteral("sync/move"),
                          {{QStringLiteral("srcFs"), listing::fsWithSubpath(m_fs, source.path)},
                           {QStringLiteral("dstFs"), listing::fsWithSubpath(m_fs, destination)},
                           {QStringLiteral("createEmptySrcDirs"), true},
                           {QStringLiteral("deleteEmptySrcDirs"), true}}));
        return;
    }

    runOperation(QStringLiteral("rename"),
                 post(QStringLiteral("operations/movefile"),
                      {{QStringLiteral("srcFs"), m_fs},
                       {QStringLiteral("srcRemote"), source.path},
                       {QStringLiteral("dstFs"), m_fs},
                       {QStringLiteral("dstRemote"), destination}}));
}

RcCall *ListingModel::duplicateCall(const ListingEntry &source, QStringList *claimed) {
    QString leaf = listing::duplicateName(source.name, source.isDir);
    // Never silently overwrite: keep adding "(copy)" until the name is free —
    // free in the directory, and free of what the rest of this batch has
    // already asked for but not yet created.
    while (!entryByName(leaf).name.isEmpty() || claimed->contains(leaf))
        leaf = listing::duplicateName(leaf, source.isDir);
    claimed->append(leaf);
    const QString destination = navigator::join(m_path, leaf);

    if (source.isDir) {
        return post(QStringLiteral("sync/copy"),
                    {{QStringLiteral("srcFs"), listing::fsWithSubpath(m_fs, source.path)},
                     {QStringLiteral("dstFs"), listing::fsWithSubpath(m_fs, destination)},
                     {QStringLiteral("createEmptySrcDirs"), true}});
    }

    return post(QStringLiteral("operations/copyfile"),
                {{QStringLiteral("srcFs"), m_fs},
                 {QStringLiteral("srcRemote"), source.path},
                 {QStringLiteral("dstFs"), m_fs},
                 {QStringLiteral("dstRemote"), destination}});
}

RcCall *ListingModel::removeCall(const ListingEntry &target) {
    // A directory goes recursively, which is why the UI's confirmation says so
    // in those words before this is ever called.
    const QString endpoint = target.isDir ? QStringLiteral("operations/purge")
                                          : QStringLiteral("operations/deletefile");
    return post(endpoint, {{QStringLiteral("fs"), m_fs},
                           {QStringLiteral("remote"), target.path}});
}

void ListingModel::duplicate(int row) {
    const ListingEntry source = entry(row);
    if (source.name.isEmpty())
        return;
    QStringList claimed;
    runOperation(QStringLiteral("duplicate"), duplicateCall(source, &claimed));
}

void ListingModel::remove(int row) {
    const ListingEntry target = entry(row);
    if (target.name.isEmpty())
        return;
    runOperation(QStringLiteral("delete"), removeCall(target));
}

void ListingModel::duplicateMany(const QVariantList &rows) {
    const QVector<ListingEntry> sources = entriesFor(rows);
    if (sources.isEmpty())
        return;

    QStringList claimed;
    QVector<RcCall *> calls;
    calls.reserve(sources.size());
    for (const ListingEntry &source : sources)
        calls.append(duplicateCall(source, &claimed));
    runBatch(QStringLiteral("duplicate"), calls);
}

void ListingModel::removeMany(const QVariantList &rows) {
    const QVector<ListingEntry> targets = entriesFor(rows);
    if (targets.isEmpty())
        return;

    QVector<RcCall *> calls;
    calls.reserve(targets.size());
    for (const ListingEntry &target : targets)
        calls.append(removeCall(target));
    runBatch(QStringLiteral("delete"), calls);
}
