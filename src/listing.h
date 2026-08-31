#pragma once

#include <QAbstractTableModel>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

class RcClient;
class RcCall;

// One row of a remote directory, as `operations/list` reports it.
struct ListingEntry {
    QString name;
    // The path relative to the fs root, which is what every rc call wants in
    // its `remote` parameter.
    QString path;
    bool isDir = false;
    qint64 size = -1;
    QDateTime modified;
    QString mimeType;
    // Rendered from Metadata.mode, e.g. "drwxr-xr-x". Empty when the backend
    // reported none — an empty cell, never an invented one.
    QString permissions;
};

namespace listing {

// A size a human reads: "4.0 kB", "1.2 GB". Directories have no meaningful
// size in a listing, so a negative size renders empty.
QString humanSize(qint64 bytes);

// rclone's Metadata.mode ("100644", "40755") as an ls-style string. Empty for
// anything unparseable, because a wrong permission string is worse than none.
QString permissionsFromMode(const QString &mode);

// A connection string addressing a subdirectory of one that already exists.
// rclone reads everything after the final `:` as the path, so appending is
// enough — and needs no quoting, commas included. This is how a directory
// rename reaches sync/move, which takes only srcFs/dstFs.
QString fsWithSubpath(const QString &fs, const QString &subpath);

// "report.txt" -> "report (copy).txt"; "photos" -> "photos (copy)". Extensions
// are preserved so a duplicate stays openable.
QString duplicateName(const QString &name, bool isDir);

} // namespace listing

// One remote directory, as a table.
//
// A C++ model rather than a QML ListModel because a bucket with 50k objects has
// to sort and filter without rebuilding a single QML object: `m_rows` holds
// what rclone returned, and `m_view` is a vector of indices into it that sorting
// and filtering rewrite. The delegate count changes; the data does not move.
class ListingModel : public QAbstractTableModel {
    Q_OBJECT
    Q_PROPERTY(bool loading READ isLoading NOTIFY loadingChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString fs READ fs NOTIFY locationChanged)
    Q_PROPERTY(QString path READ path NOTIFY locationChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // The number of rows before the filter, so the UI can say "3 of 812".
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(bool empty READ isEmpty NOTIFY countChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(int sortColumn READ sortColumn NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending NOTIFY sortChanged)
    Q_PROPERTY(bool directoriesFirst READ directoriesFirst WRITE setDirectoriesFirst
                       NOTIFY sortChanged)
    // Whether to ask rclone for metadata, which is the only way permissions
    // reach a listing. Off for object stores: it costs a request per entry.
    // Dotfiles. The model shows everything unless told otherwise; the
    // preference (off by default) is what Backend applies on top.
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
    // How many rows the hidden rule is currently holding back, so a directory
    // that looks empty can say why.
    Q_PROPERTY(int hiddenCount READ hiddenCount NOTIFY countChanged)
    Q_PROPERTY(bool showPermissions READ showPermissions WRITE setShowPermissions
                       NOTIFY showPermissionsChanged)

public:
    enum Column {
        NameColumn = 0,
        SizeColumn,
        ModifiedColumn,
        PermissionsColumn,
        ColumnCount,
    };
    Q_ENUM(Column)

    enum Role {
        NameRole = Qt::UserRole + 1,
        PathRole,
        IsDirRole,
        SizeRole,
        HumanSizeRole,
        ModifiedRole,
        ModifiedTextRole,
        MimeTypeRole,
        PermissionsRole,
        IconNameRole,
    };
    Q_ENUM(Role)

    explicit ListingModel(QObject *parent = nullptr);

    // The client is owned by RcDaemon and may be replaced after a respawn.
    void setClient(RcClient *client);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool isLoading() const { return m_loading; }
    QString error() const { return m_error; }
    QString fs() const { return m_fs; }
    QString path() const { return m_path; }
    int count() const { return m_view.size(); }
    int totalCount() const { return m_rows.size(); }
    bool isEmpty() const { return m_view.isEmpty(); }
    QString filter() const { return m_filter; }
    int sortColumn() const { return m_sortColumn; }
    bool sortAscending() const { return m_sortAscending; }
    bool directoriesFirst() const { return m_directoriesFirst; }
    bool showHidden() const { return m_showHidden; }
    int hiddenCount() const;
    bool showPermissions() const { return m_showPermissions; }

    const ListingEntry &entry(int row) const;
    ListingEntry entryByName(const QString &name) const;
    // One row as a plain map, so QML asks for `row.isDir` rather than for a
    // role number. Empty for an out-of-range row, which is what a dialog opened
    // with nothing selected gets.
    Q_INVOKABLE QVariantMap get(int row) const;

    // Points the model at a directory and fetches it. A cached listing is
    // served immediately and no request is made, which is what makes `back`
    // instant.
    Q_INVOKABLE void load(const QString &fs, const QString &path);
    // Re-fetches the current directory, bypassing the cache.
    Q_INVOKABLE void refresh();
    // Drops the remote: the browser's disconnected state.
    Q_INVOKABLE void clear();
    Q_INVOKABLE void clearError();

    void setFilter(const QString &filter);
    void setDirectoriesFirst(bool first);
    void setShowPermissions(bool show);
    void setShowHidden(bool show);
    // Click a header: same column flips the direction, a new column starts
    // ascending.
    Q_INVOKABLE void sortBy(int column);
    Q_INVOKABLE void setSort(int column, bool ascending);

    // The row whose name starts with `prefix`, at or after `from`, wrapping.
    // -1 when nothing matches. This is the browser's type-ahead.
    Q_INVOKABLE int findByPrefix(const QString &prefix, int from = 0) const;
    Q_INVOKABLE int rowOfName(const QString &name) const;

    // File operations. Each is asynchronous, refreshes this listing on
    // success, and reports through operationFinished() either way. `row`
    // indexes the *view*, so it is whatever the user clicked.
    Q_INVOKABLE void makeDirectory(const QString &name);
    Q_INVOKABLE void rename(int row, const QString &newName);
    Q_INVOKABLE void duplicate(int row);
    Q_INVOKABLE void remove(int row);
    // The same two operations over a whole selection. Every row is resolved to
    // an entry before the first request goes out — a delete renumbers the view
    // under the rows that come after it — and the batch reports once, through
    // the same operationFinished() a single row does.
    Q_INVOKABLE void duplicateMany(const QVariantList &rows);
    Q_INVOKABLE void removeMany(const QVariantList &rows);

    // Drops every cached listing, or just the one for `path`. Called after any
    // mutation so a stale directory can never be served from memory.
    void invalidate(const QString &path);
    void invalidateAll();

signals:
    void loadingChanged();
    void errorChanged();
    void locationChanged();
    void countChanged();
    void filterChanged();
    void sortChanged();
    void showPermissionsChanged();
    void showHiddenChanged();
    // One listing arrived and is on screen. Carries the path so a test — or a
    // view — can tell which directory it belongs to.
    void loaded(const QString &path);
    // `operation` is one of "mkdir", "rename", "duplicate", "delete".
    void operationFinished(const QString &operation, bool ok, const QString &message);

private:
    void fetch(bool useCache);
    // rclone answers a directory it could not read with HTTP 200 and an empty
    // list, logging the reason to its own stats rather than to the reply. This
    // reads that group's stats so a permission-denied folder says so instead of
    // claiming to be empty.
    void checkGroupForErrors(const QString &group);
    void applyEntries(const QVector<ListingEntry> &entries);
    void rebuildView();
    QVector<int> projection() const;
    void setLoading(bool loading);
    void setError(const QString &error);
    QString cacheKey(const QString &path) const;
    void cacheStore(const QString &path, const QVector<ListingEntry> &entries);
    bool cacheLookup(const QString &path, QVector<ListingEntry> *entries) const;
    // Wires an rc call up to operationFinished() and a refresh.
    void runOperation(const QString &operation, RcCall *call);
    // The same, for several calls at once: one refresh and one
    // operationFinished() when the last of them lands, carrying the first
    // error if any of them failed.
    void runBatch(const QString &operation, const QVector<RcCall *> &calls);
    // The request one entry's delete or duplicate needs, unwired. `claimed`
    // carries the names this batch has already taken, so two duplicates in one
    // selection cannot both land on "photo (copy).jpg".
    RcCall *removeCall(const ListingEntry &target);
    RcCall *duplicateCall(const ListingEntry &source, QStringList *claimed);
    // The entries `rows` (view indices, as QML counts them) point at, in view
    // order and without duplicates. Out-of-range rows are dropped.
    QVector<ListingEntry> entriesFor(const QVariantList &rows) const;
    RcCall *post(const QString &endpoint, const QJsonObject &params);

    QVector<ListingEntry> m_rows;
    QVector<int> m_view;

    RcClient *m_client = nullptr;
    QString m_fs;
    QString m_path;
    bool m_loading = false;
    QString m_error;
    QString m_filter;
    int m_sortColumn = NameColumn;
    bool m_sortAscending = true;
    bool m_directoriesFirst = true;
    bool m_showPermissions = false;
    // Everything, unless the preference says otherwise.
    bool m_showHidden = true;

    RcCall *m_inFlight = nullptr;
    RcCall *m_statsCall = nullptr;

    // A small LRU: enough that walking back up a tree never re-fetches, small
    // enough that a browsing session cannot grow without bound.
    static constexpr int CacheLimit = 16;
    QHash<QString, QVector<ListingEntry>> m_cache;
    QStringList m_cacheOrder;
};
