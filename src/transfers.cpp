#include "transfers.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <cmath>

#include "listing.h"
#include "navigator.h"
#include "rcclient.h"

using transfers::Ask;
using transfers::Cancelled;
using transfers::Complete;
using transfers::Download;
using transfers::Failed;
using transfers::Policy;
using transfers::Queued;
using transfers::Rename;
using transfers::Running;
using transfers::Skip;
using transfers::State;
using transfers::Upload;

namespace {

// How often the one shared timer wakes up. Fast enough that a progress bar
// moves smoothly, slow enough that ten transfers do not flood the daemon.
constexpr int kPollIntervalMs = 500;

constexpr const char *kCopyFile = "operations/copyfile";
constexpr const char *kCopyDir = "sync/copy";
constexpr const char *kStat = "operations/stat";
constexpr const char *kList = "operations/list";
constexpr const char *kStats = "core/stats";
constexpr const char *kStatsDelete = "core/stats-delete";

// An absolute local directory as an rclone connection string. The built-in
// local backend takes the path after the closing colon, so nothing here needs
// quoting — a directory with a comma in it works exactly as it reads.
QString localFs(const QString &directory) {
    return QStringLiteral(":local:") + QDir(directory).absolutePath();
}

// A path as the browser shows it: rooted, and empty meaning the root itself.
QString displayPath(const QString &path) {
    const QString normalized = navigator::normalize(path);
    return normalized.isEmpty() ? QStringLiteral("/")
                                : QLatin1Char('/') + normalized;
}

// A dropped URI or a plain path, as a plain path. A file manager hands over
// `file:///home/me/x`; a test hands over `/home/me/x`.
QString localPathOf(const QVariant &value) {
    if (value.canConvert<QUrl>()) {
        const QUrl url = value.toUrl();
        if (url.isLocalFile())
            return url.toLocalFile();
    }
    QString text = value.toString();
    if (text.startsWith(QLatin1String("file://")))
        return QUrl(text).toLocalFile();
    return text;
}

} // namespace

transfers::Policy transfers::policyFromName(const QString &name) {
    const QString normalized = name.trimmed().toLower();
    if (normalized == QLatin1String("overwrite"))
        return Overwrite;
    if (normalized == QLatin1String("skip"))
        return Skip;
    if (normalized == QLatin1String("rename"))
        return Rename;
    return Ask;
}

QString transfers::humanSpeed(double bytesPerSecond) {
    // Nothing measurable yet — a transfer shorter than one poll interval never
    // accumulates a rate. "0 B/s" would be a lie about a transfer that is in
    // fact flying, so this says nothing at all instead.
    if (!(bytesPerSecond > 0) || !std::isfinite(bytesPerSecond))
        return QString();
    return listing::humanSize(static_cast<qint64>(bytesPerSecond)) + QStringLiteral("/s");
}

QString transfers::humanEta(qint64 seconds) {
    if (seconds < 0)
        return QString();
    const qint64 hours = seconds / 3600;
    const qint64 minutes = (seconds % 3600) / 60;
    const qint64 rest = seconds % 60;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
                .arg(hours)
                .arg(minutes, 2, 10, QLatin1Char('0'))
                .arg(rest, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(minutes).arg(rest, 2, 10, QLatin1Char('0'));
}

QString transfers::availableName(const QString &name, const QStringList &taken, bool isDir) {
    if (!taken.contains(name))
        return name;

    // The extension is kept on the end, so "report (1).txt" still opens in
    // whatever opens a .txt.
    const int dot = isDir ? -1 : name.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? name.left(dot) : name;
    const QString suffix = dot > 0 ? name.mid(dot) : QString();

    for (int n = 1; n < 10000; ++n) {
        const QString candidate = QStringLiteral("%1 (%2)%3").arg(stem).arg(n).arg(suffix);
        if (!taken.contains(candidate))
            return candidate;
    }
    return name;
}

TransferModel::TransferModel(QObject *parent)
    : QAbstractListModel(parent), m_timer(new QTimer(this)) {
    m_timer->setInterval(kPollIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &TransferModel::pump);

    m_downloadFolder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (m_downloadFolder.isEmpty())
        m_downloadFolder = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
}

void TransferModel::setClient(RcClient *client) { m_client = client; }

void TransferModel::setDownloadFolder(const QString &folder) {
    const QString absolute = folder.isEmpty() ? folder : QDir(folder).absolutePath();
    if (absolute == m_downloadFolder)
        return;
    m_downloadFolder = absolute;
    emit downloadFolderChanged();
}

void TransferModel::setConcurrencyLimit(int limit) {
    const int clamped = qBound(MinConcurrency, limit, MaxConcurrency);
    if (clamped == m_concurrencyLimit)
        return;
    const bool raised = clamped > m_concurrencyLimit;
    m_concurrencyLimit = clamped;
    // Raising the limit is a promise the queue keeps now, not at the next
    // poll: whatever has been waiting starts here.
    if (raised) {
        startQueued();
        syncTimer();
    }
}

int TransferModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_rows.size();
}

QHash<int, QByteArray> TransferModel::roleNames() const {
    return {
        {IdRole, "transferId"},
        {NameRole, "name"},
        {KindRole, "kind"},
        {IsDownloadRole, "isDownload"},
        {StateRole, "state"},
        {StateTextRole, "stateText"},
        {SourceRole, "source"},
        {DestinationRole, "destination"},
        {BytesRole, "bytes"},
        {TotalBytesRole, "totalBytes"},
        {ProgressRole, "progress"},
        {SpeedRole, "speed"},
        {SpeedTextRole, "speedText"},
        {EtaRole, "eta"},
        {EtaTextRole, "etaText"},
        {ErrorRole, "error"},
        {IsDirRole, "isDir"},
        {QueuedRole, "queued"},
        {RunningRole, "running"},
        {CompleteRole, "complete"},
        {FailedRole, "failed"},
        {CancelledRole, "cancelled"},
        {FinishedRole, "finished"},
    };
}

QVariant TransferModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const Transfer &transfer = m_rows.at(index.row());

    switch (role) {
    case IdRole:
        return transfer.id;
    case NameRole:
    case Qt::DisplayRole:
        return transfer.name;
    case KindRole:
        return static_cast<int>(transfer.kind);
    case IsDownloadRole:
        return transfer.kind == Download;
    case StateRole:
        return static_cast<int>(transfer.state);
    case StateTextRole:
        switch (transfer.state) {
        case Queued:
            return tr("Queued");
        case Running:
            return tr("Transferring");
        case Complete:
            return tr("Complete");
        case Failed:
            return tr("Failed");
        case Cancelled:
            return tr("Cancelled");
        }
        return {};
    case SourceRole:
        return transfer.source;
    case DestinationRole:
        return transfer.destination;
    case BytesRole:
        return transfer.bytes;
    case TotalBytesRole:
        return transfer.totalBytes;
    case ProgressRole:
        if (transfer.state == Complete)
            return 1.0;
        if (transfer.totalBytes <= 0)
            return 0.0;
        return qBound(0.0,
                      static_cast<double>(transfer.bytes)
                              / static_cast<double>(transfer.totalBytes),
                      1.0);
    case SpeedRole:
        return transfer.speed;
    case SpeedTextRole:
        return transfers::humanSpeed(transfer.speed);
    case EtaRole:
        return transfer.eta;
    case EtaTextRole:
        return transfers::humanEta(transfer.eta);
    case ErrorRole:
        return transfer.error;
    case IsDirRole:
        return transfer.isDir;
    case QueuedRole:
        return transfer.state == Queued;
    case RunningRole:
        return transfer.state == Running;
    case CompleteRole:
        return transfer.state == Complete;
    case FailedRole:
        return transfer.state == Failed;
    case CancelledRole:
        return transfer.state == Cancelled;
    case FinishedRole:
        return transfer.state == Complete || transfer.state == Failed
               || transfer.state == Cancelled;
    default:
        return {};
    }
}

int TransferModel::activeCount() const {
    int active = 0;
    for (const Transfer &transfer : m_rows) {
        if (transfer.state == Queued || transfer.state == Running)
            ++active;
    }
    return active;
}

int TransferModel::finishedCount() const {
    int finished = 0;
    for (const Transfer &transfer : m_rows) {
        if (transfer.state == Complete || transfer.state == Failed
            || transfer.state == Cancelled)
            ++finished;
    }
    return finished;
}

int TransferModel::failedCount() const {
    int failed = 0;
    for (const Transfer &transfer : m_rows) {
        if (transfer.state == Failed)
            ++failed;
    }
    return failed;
}

double TransferModel::speed() const {
    double total = 0;
    for (const Transfer &transfer : m_rows) {
        if (transfer.state == Running)
            total += transfer.speed;
    }
    return total;
}

const Transfer &TransferModel::at(int row) const {
    static const Transfer empty;
    if (row < 0 || row >= m_rows.size())
        return empty;
    return m_rows.at(row);
}

int TransferModel::rowOfId(const QString &id) const { return indexOfId(id); }

int TransferModel::indexOfId(const QString &id) const {
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).id == id)
            return row;
    }
    return -1;
}

Transfer *TransferModel::find(const QString &id) {
    const int row = indexOfId(id);
    return row < 0 ? nullptr : &m_rows[row];
}

QStringList TransferModel::batchIds(const QString &batch) const {
    QStringList ids;
    if (batch.isEmpty())
        return ids;
    for (const Transfer &transfer : m_rows) {
        if (transfer.batch == batch)
            ids.append(transfer.id);
    }
    return ids;
}

QVariantMap TransferModel::get(int row) const {
    QVariantMap map;
    if (row < 0 || row >= m_rows.size())
        return map;
    const QHash<int, QByteArray> roles = roleNames();
    for (auto it = roles.constBegin(); it != roles.constEnd(); ++it)
        map.insert(QString::fromUtf8(it.value()), data(index(row, 0), it.key()));
    return map;
}

void TransferModel::touch(int row) {
    if (row < 0 || row >= m_rows.size())
        return;
    emit dataChanged(index(row, 0), index(row, 0));
}

void TransferModel::emitSummary() { emit summaryChanged(); }

void TransferModel::syncTimer() {
    if (activeCount() > 0) {
        if (!m_timer->isActive())
            m_timer->start();
        return;
    }
    m_timer->stop();
}

QString TransferModel::nextGroup() {
    return QStringLiteral("omaport/transfer/%1").arg(++m_sequence);
}

Policy TransferModel::policyFor(const Transfer &transfer) const {
    return m_batchPolicy.value(transfer.batch, m_defaultPolicy);
}

void TransferModel::setDefaultPolicy(const QString &policy) {
    m_defaultPolicy = transfers::policyFromName(policy);
}

// ── Enqueueing ───────────────────────────────────────────────────────────────

QString TransferModel::enqueueDownload(const QString &fs, const QString &remotePath,
                                       const QString &name, bool isDir,
                                       const QString &localDir) {
    QVariantMap entry{{QStringLiteral("path"), remotePath},
                      {QStringLiteral("name"), name},
                      {QStringLiteral("isDir"), isDir}};
    return enqueueDownloads(fs, {entry}, localDir);
}

QString TransferModel::enqueueDownloads(const QString &fs, const QVariantList &entries,
                                        const QString &localDir) {
    if (fs.isEmpty() || entries.isEmpty())
        return {};

    const QString directory = localDir.isEmpty() ? m_downloadFolder : localDir;
    if (directory.isEmpty())
        return {};
    // The destination has to exist before rclone is asked to write into it:
    // a download to a folder the user just deleted should fail as a folder
    // problem, not as a mysterious rclone error.
    QDir().mkpath(directory);

    QString batch = QStringLiteral("batch/%1").arg(++m_sequence);
    QVector<Transfer> queued;
    queued.reserve(entries.size());

    for (const QVariant &value : entries) {
        const QVariantMap entry = value.toMap();
        const QString path = navigator::normalize(entry.value(QStringLiteral("path")).toString());
        QString name = entry.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            name = path.section(QLatin1Char('/'), -1);
        if (name.isEmpty())
            continue;

        Transfer transfer;
        transfer.id = QStringLiteral("transfer/%1").arg(++m_sequence);
        transfer.kind = Download;
        transfer.name = name;
        transfer.isDir = entry.value(QStringLiteral("isDir")).toBool();
        transfer.srcFs = fs;
        transfer.srcRemote = path;
        transfer.dstFs = localFs(directory);
        transfer.dstRemote = name;
        transfer.source = displayPath(navigator::parent(path));
        transfer.destination = QDir(directory).absolutePath();
        transfer.batch = batch;
        queued.append(transfer);
    }

    if (queued.isEmpty())
        return {};

    beginInsertRows(QModelIndex(), m_rows.size(), m_rows.size() + queued.size() - 1);
    m_rows.append(queued);
    endInsertRows();

    emitSummary();
    // Start now rather than up to a whole tick from now: a single small file
    // should feel instant.
    startQueued();
    syncTimer();
    return batch;
}

QString TransferModel::enqueueUpload(const QString &localPath, const QString &fs,
                                     const QString &remoteDir) {
    return enqueueUploads({localPath}, fs, remoteDir);
}

QString TransferModel::enqueueUploads(const QVariantList &localPaths, const QString &fs,
                                      const QString &remoteDir) {
    if (fs.isEmpty() || localPaths.isEmpty())
        return {};

    const QString directory = navigator::normalize(remoteDir);
    QString batch = QStringLiteral("batch/%1").arg(++m_sequence);
    QVector<Transfer> queued;
    queued.reserve(localPaths.size());

    for (const QVariant &value : localPaths) {
        const QFileInfo info(localPathOf(value));
        if (!info.exists())
            continue;

        Transfer transfer;
        transfer.id = QStringLiteral("transfer/%1").arg(++m_sequence);
        transfer.kind = Upload;
        transfer.name = info.fileName();
        transfer.isDir = info.isDir();
        transfer.srcFs = localFs(info.absolutePath());
        transfer.srcRemote = info.fileName();
        transfer.dstFs = fs;
        transfer.dstRemote = navigator::join(directory, info.fileName());
        transfer.source = info.absolutePath();
        transfer.destination = displayPath(directory);
        transfer.batch = batch;
        queued.append(transfer);
    }

    if (queued.isEmpty())
        return {};

    beginInsertRows(QModelIndex(), m_rows.size(), m_rows.size() + queued.size() - 1);
    m_rows.append(queued);
    endInsertRows();

    emitSummary();
    startQueued();
    syncTimer();
    return batch;
}

// ── The queue ────────────────────────────────────────────────────────────────

void TransferModel::pump() {
    startQueued();

    // Ids rather than pointers or indices: every poll below is asynchronous and
    // its reply may settle a transfer, which is free to reorder nothing but is
    // free to change everything else about the row.
    QStringList running;
    for (const Transfer &transfer : std::as_const(m_rows)) {
        if (transfer.state == Running)
            running.append(transfer.id);
    }
    for (const QString &id : running) {
        pollStats(id);
        pollStatus(id);
    }

    checkDrained();
    syncTimer();
}

void TransferModel::startQueued() {
    if (!m_client || !m_client->hasEndpoint())
        return;

    // A transfer that has been picked but is still probing its destination
    // holds a slot: without that, ten enqueued files would all probe at once
    // and then all launch at once.
    int active = 0;
    for (const Transfer &transfer : std::as_const(m_rows)) {
        if (transfer.state == Running || (transfer.state == Queued && transfer.starting))
            ++active;
    }

    QStringList starting;
    for (Transfer &transfer : m_rows) {
        if (active >= m_concurrencyLimit)
            break;
        if (transfer.state != Queued || transfer.starting || transfer.held)
            continue;
        transfer.starting = true;
        ++active;
        starting.append(transfer.id);
    }

    for (const QString &id : starting)
        beginTransfer(id);
}

void TransferModel::beginTransfer(const QString &id) {
    Transfer *transfer = find(id);
    if (!transfer || !m_client || !m_client->hasEndpoint())
        return;

    // Does the destination already hold this name? `operations/stat` answers
    // {"item": null} when it does not, for local and remote alike, so one code
    // path covers both directions.
    RcCall *call = m_client->call(QLatin1String(kStat),
                                  {{QStringLiteral("fs"), transfer->dstFs},
                                   {QStringLiteral("remote"), transfer->dstRemote}});

    connect(call, &RcCall::finished, this, [this, id](const QJsonObject &result) {
        const bool exists = !result.value(QStringLiteral("item")).isNull();
        resolveDestination(id, {}, exists);
    });
    connect(call, &RcCall::failed, this, [this, id](const RcError &) {
        // A destination we cannot stat is a destination we cannot claim is
        // occupied. Launch, and let the copy itself report the real problem.
        resolveDestination(id, {}, false);
    });
}

void TransferModel::resolveDestination(const QString &id, const QStringList &taken,
                                       bool exists) {
    Transfer *transfer = find(id);
    if (!transfer || transfer->state != Queued)
        return;

    if (transfer->cancelRequested) {
        settle(id, Cancelled, QString());
        return;
    }

    if (!exists) {
        launch(id);
        return;
    }

    const Policy policy = policyFor(*transfer);

    if (policy == Ask) {
        // The whole batch waits on one answer, Cyberduck-style: a hundred
        // dropped files ask once, not a hundred times.
        const QString batch = transfer->batch;
        const QString name = transfer->name;
        transfer->starting = false;
        int waiting = 0;
        for (Transfer &sibling : m_rows) {
            if (sibling.batch == batch && sibling.state == Queued) {
                sibling.held = true;
                sibling.starting = false;
                ++waiting;
            }
        }
        emit conflictDetected(batch, name, waiting);
        syncTimer();
        return;
    }

    if (policy != Rename) {
        // Overwrite copies over it; Skip rides on rclone's own IgnoreExisting,
        // applied in launch().
        launch(id);
        return;
    }

    if (!taken.isEmpty()) {
        transfer->name = transfers::availableName(transfer->name, taken, transfer->isDir);
        transfer->dstRemote = transfer->dstRemote.isEmpty()
                                  ? transfer->name
                                  : navigator::join(navigator::parent(transfer->dstRemote),
                                                    transfer->name);
        touch(indexOfId(id));
        launch(id);
        return;
    }

    // Renaming needs to know every name already there, which is one listing of
    // the destination directory. Only ever paid for on an actual collision.
    const QString parent = navigator::parent(transfer->dstRemote);
    RcCall *call = m_client->call(QLatin1String(kList),
                                  {{QStringLiteral("fs"), transfer->dstFs},
                                   {QStringLiteral("remote"), parent}});

    connect(call, &RcCall::finished, this, [this, id](const QJsonObject &result) {
        QStringList names;
        const QJsonArray list = result.value(QStringLiteral("list")).toArray();
        names.reserve(list.size());
        for (const auto &value : list)
            names.append(value.toObject().value(QStringLiteral("Name")).toString());
        // Never an empty list here: the name we collided with is in it, so the
        // Rename branch above cannot loop back round to this call.
        if (names.isEmpty())
            names.append(QStringLiteral("."));
        resolveDestination(id, names, true);
    });
    connect(call, &RcCall::failed, this, [this, id](const RcError &error) {
        settle(id, Failed, error.message);
    });
}

void TransferModel::launch(const QString &id) {
    Transfer *transfer = find(id);
    if (!transfer)
        return;
    if (!m_client || !m_client->hasEndpoint()) {
        settle(id, Failed, tr("The rclone engine is not running."));
        return;
    }

    const QString group = nextGroup();
    transfer->group = group;

    QJsonObject params;
    QString endpoint;
    if (transfer->isDir) {
        // operations/copyfile refuses a directory outright, so a folder is a
        // sync/copy between two connection strings pointed at the two names —
        // the same shape a directory rename takes in ListingModel.
        endpoint = QLatin1String(kCopyDir);
        params = {{QStringLiteral("srcFs"),
                   listing::fsWithSubpath(transfer->srcFs, transfer->srcRemote)},
                  {QStringLiteral("dstFs"),
                   listing::fsWithSubpath(transfer->dstFs, transfer->dstRemote)},
                  {QStringLiteral("createEmptySrcDirs"), true}};
    } else {
        endpoint = QLatin1String(kCopyFile);
        params = {{QStringLiteral("srcFs"), transfer->srcFs},
                  {QStringLiteral("srcRemote"), transfer->srcRemote},
                  {QStringLiteral("dstFs"), transfer->dstFs},
                  {QStringLiteral("dstRemote"), transfer->dstRemote}};
    }

    if (policyFor(*transfer) == Skip) {
        // rclone's own skip, rather than a check-then-copy of ours: there is no
        // window between the two in which the file could appear.
        params.insert(QStringLiteral("_config"),
                      QJsonObject{{QStringLiteral("IgnoreExisting"), true}});
    }

    RcCall *call = m_client->callAsync(endpoint, params, group);

    connect(call, &RcCall::finished, this, [this, id](const QJsonObject &result) {
        Transfer *transfer = find(id);
        if (!transfer || transfer->state != Queued)
            return;
        transfer->starting = false;
        transfer->jobId = static_cast<qint64>(result.value(QStringLiteral("jobid")).toDouble());
        transfer->state = Running;
        m_notifyPending = true;
        touch(indexOfId(id));
        emitSummary();

        // Cancelled while the start request was still in flight: stop the job
        // we have only just learned the id of.
        if (transfer->cancelRequested && transfer->jobId != 0)
            m_client->stopJob(transfer->jobId);
        syncTimer();
    });
    connect(call, &RcCall::failed, this, [this, id](const RcError &error) {
        settle(id, Failed, error.message);
    });
}

void TransferModel::pollStats(const QString &id) {
    Transfer *transfer = find(id);
    if (!transfer || transfer->statsInFlight || transfer->group.isEmpty())
        return;
    if (!m_client || !m_client->hasEndpoint())
        return;

    transfer->statsInFlight = true;
    RcCall *call = m_client->call(QLatin1String(kStats),
                                  {{QStringLiteral("group"), transfer->group}});

    connect(call, &RcCall::finished, this, [this, id](const QJsonObject &result) {
        Transfer *transfer = find(id);
        if (!transfer)
            return;
        transfer->statsInFlight = false;
        if (transfer->state != Running)
            return;

        const qint64 bytes = static_cast<qint64>(result.value(QStringLiteral("bytes")).toDouble());
        // Monotonic by construction: a stats reply that arrives out of order
        // must never walk a progress bar backwards.
        transfer->bytes = qMax(transfer->bytes, bytes);
        const qint64 total =
                static_cast<qint64>(result.value(QStringLiteral("totalBytes")).toDouble());
        if (total > 0)
            transfer->totalBytes = total;
        transfer->speed = result.value(QStringLiteral("speed")).toDouble();

        // rclone fills `eta` on the per-file entries in `transferring` but
        // never on the group itself, so the group's ETA is ours to derive.
        // Empty rather than wrong when there is no rate to divide by.
        const qint64 remaining = transfer->totalBytes - transfer->bytes;
        transfer->eta = (transfer->speed > 0 && remaining > 0)
                                ? static_cast<qint64>(static_cast<double>(remaining) / transfer->speed)
                                : -1;

        touch(indexOfId(id));
        emitSummary();
    });
    connect(call, &RcCall::failed, this, [this, id](const RcError &) {
        // A missed sample is not a failed transfer; the next tick tries again.
        if (Transfer *transfer = find(id))
            transfer->statsInFlight = false;
    });
}

void TransferModel::pollStatus(const QString &id) {
    Transfer *transfer = find(id);
    if (!transfer || transfer->statusInFlight || transfer->jobId == 0)
        return;
    if (!m_client || !m_client->hasEndpoint())
        return;

    transfer->statusInFlight = true;
    RcCall *call = m_client->jobStatus(transfer->jobId);

    connect(call, &RcCall::finished, this, [this, id](const QJsonObject &status) {
        Transfer *transfer = find(id);
        if (!transfer)
            return;
        transfer->statusInFlight = false;
        if (transfer->state != Running)
            return;
        if (!status.value(QStringLiteral("finished")).toBool())
            return;

        // job/status is the authoritative record: group stats cannot tell a
        // finished transfer from a stalled one, and only this carries rclone's
        // own words for what went wrong.
        const bool success = status.value(QStringLiteral("success")).toBool();
        const QString error = status.value(QStringLiteral("error")).toString();

        if (transfer->cancelRequested) {
            settle(id, Cancelled, QString());
            return;
        }
        if (success) {
            settle(id, Complete, QString());
            return;
        }
        settle(id, Failed,
               error.isEmpty() ? tr("The transfer failed and rclone gave no reason.") : error);
    });
    connect(call, &RcCall::failed, this, [this, id](const RcError &) {
        if (Transfer *transfer = find(id))
            transfer->statusInFlight = false;
    });
}

void TransferModel::settle(const QString &id, State state, const QString &error) {
    const int row = indexOfId(id);
    if (row < 0)
        return;
    Transfer &transfer = m_rows[row];
    if (transfer.state == Complete || transfer.state == Failed || transfer.state == Cancelled)
        return;

    transfer.state = state;
    transfer.error = error;
    transfer.starting = false;
    transfer.held = false;
    transfer.speed = 0;
    transfer.eta = -1;

    if (state == Complete) {
        // A transfer shorter than one poll interval never got a stats sample,
        // so its bar would sit at zero forever. Completion is completion.
        if (transfer.totalBytes < 0)
            transfer.totalBytes = transfer.bytes;
        transfer.bytes = qMax(transfer.bytes, transfer.totalBytes);
        ++m_completedSinceDrain;
    } else if (state == Failed) {
        ++m_failedSinceDrain;
    }

    // The group has served its purpose; left behind it would grow the daemon's
    // stats table for the life of the session.
    if (!transfer.group.isEmpty() && m_client && m_client->hasEndpoint())
        m_client->call(QLatin1String(kStatsDelete),
                       {{QStringLiteral("group"), transfer.group}});

    touch(row);
    emit transferFinished(id, static_cast<int>(state), error);
    emitSummary();

    // A finished transfer frees a slot: the next one starts now rather than
    // waiting out the rest of the tick.
    startQueued();
    checkDrained();
    syncTimer();
}

void TransferModel::checkDrained() {
    if (!m_notifyPending || activeCount() > 0)
        return;

    const int completed = m_completedSinceDrain;
    const int failed = m_failedSinceDrain;
    m_notifyPending = false;
    m_completedSinceDrain = 0;
    m_failedSinceDrain = 0;

    notifyDrained(completed, failed);
    emit queueDrained(completed, failed);
}

void TransferModel::notifyDrained(int completed, int failed) {
    // The Omarchy convention, and silently skipped when the command is not
    // there: Omaport runs outside Omarchy too.
    const QString command =
            QStandardPaths::findExecutable(QStringLiteral("omarchy-notification-send"));
    if (command.isEmpty())
        return;

    const QString title = failed > 0 ? tr("Transfers finished with errors")
                                     : tr("Transfers finished");
    QString body = completed == 1 ? tr("1 file transferred")
                                  : tr("%1 files transferred").arg(completed);
    if (failed > 0)
        body += failed == 1 ? tr(", 1 failed") : tr(", %1 failed").arg(failed);

    QProcess::startDetached(command, {title, body, QStringLiteral("-t"), QStringLiteral("4500")});
}

// ── User actions ─────────────────────────────────────────────────────────────

void TransferModel::resolveBatch(const QString &batch, const QString &policy) {
    m_batchPolicy.insert(batch, transfers::policyFromName(policy));
    for (Transfer &transfer : m_rows) {
        if (transfer.batch == batch)
            transfer.held = false;
    }
    startQueued();
    syncTimer();
}

void TransferModel::cancel(int row) {
    if (row < 0 || row >= m_rows.size())
        return;
    Transfer &transfer = m_rows[row];
    // By value: settle() emits, and a slot that enqueues would reallocate the
    // vector this reference points into.
    const QString id = transfer.id;

    if (transfer.state == Queued && transfer.jobId == 0) {
        // Never started: there is no job to stop, and marking the intent covers
        // the case where a start request is still in flight.
        transfer.cancelRequested = true;
        if (!transfer.starting) {
            settle(id, Cancelled, QString());
            return;
        }
        touch(row);
        return;
    }
    if (transfer.state != Running)
        return;

    transfer.cancelRequested = true;
    touch(row);
    if (m_client && m_client->hasEndpoint() && transfer.jobId != 0)
        m_client->stopJob(transfer.jobId);
    // The state is not asserted here: the next job/status tick is what settles
    // it, so the row only says "cancelled" once rclone agrees it is.
}

void TransferModel::cancelAll() {
    for (int row = m_rows.size() - 1; row >= 0; --row) {
        if (m_rows.at(row).state == Queued || m_rows.at(row).state == Running)
            cancel(row);
    }
}

void TransferModel::retry(int row) {
    if (row < 0 || row >= m_rows.size())
        return;
    Transfer &transfer = m_rows[row];
    if (transfer.state != Failed && transfer.state != Cancelled)
        return;

    transfer.state = Queued;
    transfer.error.clear();
    transfer.bytes = 0;
    transfer.totalBytes = -1;
    transfer.speed = 0;
    transfer.eta = -1;
    transfer.jobId = 0;
    transfer.group.clear();
    transfer.starting = false;
    transfer.held = false;
    transfer.cancelRequested = false;
    transfer.statsInFlight = false;
    transfer.statusInFlight = false;

    touch(row);
    emitSummary();
    startQueued();
    syncTimer();
}

void TransferModel::clearFinished() {
    // Backwards, so removing one row cannot move the next one out from under
    // the loop.
    for (int row = m_rows.size() - 1; row >= 0; --row) {
        const State state = m_rows.at(row).state;
        if (state != Complete && state != Failed && state != Cancelled)
            continue;
        beginRemoveRows(QModelIndex(), row, row);
        m_rows.remove(row);
        endRemoveRows();
    }
    emitSummary();
}
