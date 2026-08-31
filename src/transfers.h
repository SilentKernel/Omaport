#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

class QTimer;
class RcClient;

namespace transfers {

// Which way the bytes go. rclone does not care — a download and an upload
// differ only in which side is a `:local:` connection string — so this exists
// for the UI's arrow glyph and for nothing else.
enum Kind {
    Download,
    Upload,
};

enum State {
    Queued,
    Running,
    Complete,
    Failed,
    Cancelled,
};

// What to do when the destination already has a file of that name. Asked once
// per batch, mirroring Cyberduck's transfer prompt.
enum Policy {
    Ask,
    Overwrite,
    Skip,
    Rename,
};

// "overwrite", "skip", "rename", "ask" — the names the QML side passes, since
// an enum on a context-property object is not reachable from QML. Anything
// unrecognised is Ask, which is the choice that cannot lose data.
Policy policyFromName(const QString &name);

// "12.4 MB/s". A zero or negative rate has no honest rendering, so it comes
// back empty and the UI shows a dash rather than "0 B/s" on a transfer that is
// simply too fast for one poll interval to measure.
QString humanSpeed(double bytesPerSecond);

// Seconds as "0:41" or "1:02:13". Negative — meaning "not determinable" —
// renders empty, for the same reason.
QString humanEta(qint64 seconds);

// "report.txt" against {"report.txt"} -> "report (1).txt"; extensions are
// preserved so the renamed copy stays openable. Keeps counting until the name
// is free, so a fifth collision is "report (5).txt" and never an overwrite.
QString availableName(const QString &name, const QStringList &taken, bool isDir);

} // namespace transfers

// One queued, running or finished transfer.
struct Transfer {
    QString id;
    transfers::Kind kind = transfers::Download;
    transfers::State state = transfers::Queued;

    // Where the bytes come from and go, in the four parameters every rclone
    // copy endpoint takes. Kept rather than recomputed so Retry re-runs
    // exactly what failed.
    QString srcFs;
    QString srcRemote;
    QString dstFs;
    QString dstRemote;

    // What a human reads in the row: the leaf, and the two locations with any
    // password in the connection string already blanked.
    QString name;
    QString source;
    QString destination;

    // The batch this was enqueued with. The overwrite policy is asked once per
    // batch and applies to every transfer in it.
    QString batch;
    // The stats group rclone accumulates this transfer's progress under.
    QString group;
    QString error;

    qint64 jobId = 0;
    qint64 bytes = 0;
    qint64 totalBytes = -1;
    qint64 eta = -1;
    double speed = 0;

    bool isDir = false;
    // Picked to run and probing its destination: occupies a concurrency slot
    // but is not yet a running job.
    bool starting = false;
    // Waiting for the user to answer the overwrite prompt for its batch.
    bool held = false;
    bool cancelRequested = false;
    bool statsInFlight = false;
    bool statusInFlight = false;
};

// The transfer queue: Cyberduck's Transfer window as a model.
//
// Every transfer is one `_async` rclone job tagged with a stats group of its
// own, which is what makes per-item progress possible at all: `core/stats`
// scoped to a group reports only that job's bytes. Completion, though, comes
// from `job/status` — a group's stats cannot tell a finished transfer from a
// stalled one, and only `job/status` carries rclone's error text.
//
// One timer drives the whole queue. Ten transfers do not mean ten timers.
class TransferModel : public QAbstractListModel {
    Q_OBJECT
    // What the panel header shows without walking the rows itself.
    Q_PROPERTY(int count READ count NOTIFY summaryChanged)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY summaryChanged)
    Q_PROPERTY(int finishedCount READ finishedCount NOTIFY summaryChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY summaryChanged)
    // True while anything is queued or running: the panel's "still working"
    // state, and what keeps the poll timer alive.
    Q_PROPERTY(bool busy READ isBusy NOTIFY summaryChanged)
    // The sum of every running transfer's speed, as bytes per second, and the
    // same already rendered.
    Q_PROPERTY(double speed READ speed NOTIFY summaryChanged)
    Q_PROPERTY(QString speedText READ speedText NOTIFY summaryChanged)
    // Where a download lands when the user has not chosen somewhere else.
    Q_PROPERTY(QString downloadFolder READ downloadFolder WRITE setDownloadFolder
                       NOTIFY downloadFolderChanged)

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,
        KindRole,
        // True for a download, false for an upload: the delegate picks an
        // arrow, and has no business knowing the enum's numbering.
        IsDownloadRole,
        StateRole,
        StateTextRole,
        SourceRole,
        DestinationRole,
        BytesRole,
        TotalBytesRole,
        ProgressRole,
        SpeedRole,
        SpeedTextRole,
        EtaRole,
        EtaTextRole,
        ErrorRole,
        IsDirRole,
        // Booleans rather than one enum a QML delegate would have to compare
        // against numbers it cannot name.
        QueuedRole,
        RunningRole,
        CompleteRole,
        FailedRole,
        CancelledRole,
        FinishedRole,
    };
    Q_ENUM(Role)

    explicit TransferModel(QObject *parent = nullptr);

    // Owned by RcDaemon, and re-pointed rather than replaced across a respawn.
    void setClient(RcClient *client);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_rows.size(); }
    int activeCount() const;
    int finishedCount() const;
    int failedCount() const;
    bool isBusy() const { return activeCount() > 0; }
    double speed() const;
    QString speedText() const { return transfers::humanSpeed(speed()); }

    QString downloadFolder() const { return m_downloadFolder; }
    void setDownloadFolder(const QString &folder);

    // How many jobs rclone runs at once. The preference writes it; raising it
    // starts waiting rows immediately rather than at the next poll.
    static constexpr int DefaultConcurrency = 4;
    static constexpr int MinConcurrency = 1;
    static constexpr int MaxConcurrency = 8;
    int concurrencyLimit() const { return m_concurrencyLimit; }
    void setConcurrencyLimit(int limit);

    // One remote entry to a local folder. An empty `localDir` means
    // downloadFolder(). Returns the batch id, which is what a conflict prompt
    // answers against.
    Q_INVOKABLE QString enqueueDownload(const QString &fs, const QString &remotePath,
                                        const QString &name, bool isDir,
                                        const QString &localDir = QString());
    // Several entries as one batch, so the overwrite prompt is asked once.
    // Each entry is `{path, name, isDir}` — the shape ListingModel::get()
    // already returns.
    Q_INVOKABLE QString enqueueDownloads(const QString &fs, const QVariantList &entries,
                                         const QString &localDir = QString());

    // One local file or folder into a remote directory.
    Q_INVOKABLE QString enqueueUpload(const QString &localPath, const QString &fs,
                                      const QString &remoteDir);
    // Several, as one batch. Accepts plain paths or file:// URLs, which is what
    // a drop from a file manager hands over.
    Q_INVOKABLE QString enqueueUploads(const QVariantList &localPaths, const QString &fs,
                                       const QString &remoteDir);

    // Answers the overwrite prompt for a whole batch and releases it.
    // `policy` is one of "overwrite", "skip", "rename".
    Q_INVOKABLE void resolveBatch(const QString &batch, const QString &policy);
    // The policy to use when a batch has not been asked about. Tests set this
    // to run headlessly; the UI leaves it at Ask.
    Q_INVOKABLE void setDefaultPolicy(const QString &policy);
    transfers::Policy defaultPolicy() const { return m_defaultPolicy; }

    // Stops a running or queued transfer. The row stays visible as "cancelled"
    // until it is cleared.
    Q_INVOKABLE void cancel(int row);
    Q_INVOKABLE void cancelAll();
    // Re-queues a failed or cancelled transfer with exactly what it ran with.
    Q_INVOKABLE void retry(int row);
    // Drops every finished row — complete, failed and cancelled alike.
    Q_INVOKABLE void clearFinished();

    // The ids of every transfer enqueued as part of `batch`, in queue order.
    // An enqueue call answers with a batch; this is how a caller that has to
    // follow one transfer to its end — an edit's re-upload, say — turns that
    // answer into something transferFinished() can be matched against.
    Q_INVOKABLE QStringList batchIds(const QString &batch) const;

    // One row as a plain map, for a QML dialog that has a row number and needs
    // a name. Empty for an out-of-range row.
    Q_INVOKABLE QVariantMap get(int row) const;

    const Transfer &at(int row) const;
    // The row with this id, or -1. Ids survive sorting and removal; row numbers
    // do not.
    int rowOfId(const QString &id) const;

signals:
    void summaryChanged();
    void downloadFolderChanged();
    // A batch cannot start because `name` already exists at the destination
    // and the policy is still Ask. Answer it with resolveBatch().
    void conflictDetected(const QString &batch, const QString &name, int conflicts);
    // One transfer settled. `state` is Complete, Failed or Cancelled.
    void transferFinished(const QString &id, int state, const QString &error);
    // Nothing is queued or running any more. This is what fires the desktop
    // notification, and what a test waits on.
    void queueDrained(int completed, int failed);

private:
    // The one timer's tick: start what can start, poll what is running, and
    // notice what has finished.
    void pump();
    void startQueued();
    // Probes the destination, applies the batch's policy, and launches — or
    // holds the batch and asks. Asynchronous: the probe is an rc call.
    void beginTransfer(const QString &id);
    void launch(const QString &id);
    void pollStats(const QString &id);
    void pollStatus(const QString &id);
    // Moves a transfer to a terminal state, tidies its stats group, and drains
    // the queue when it was the last one.
    void settle(const QString &id, transfers::State state, const QString &error);
    void checkDrained();
    void notifyDrained(int completed, int failed);

    // The names already present at `transfer`'s destination directory, so
    // Rename can pick one that is free. Answered asynchronously because a
    // remote destination is an `operations/list` away.
    void resolveDestination(const QString &id, const QStringList &taken, bool exists);

    int indexOfId(const QString &id) const;
    Transfer *find(const QString &id);
    void touch(int row);
    void emitSummary();
    // Starts or stops the poll timer to match whether anything is active.
    void syncTimer();
    transfers::Policy policyFor(const Transfer &transfer) const;
    QString nextGroup();

    QVector<Transfer> m_rows;
    QHash<QString, transfers::Policy> m_batchPolicy;

    RcClient *m_client = nullptr;
    QTimer *m_timer = nullptr;
    QString m_downloadFolder;
    int m_concurrencyLimit = DefaultConcurrency;
    transfers::Policy m_defaultPolicy = transfers::Ask;
    qint64 m_sequence = 0;
    // Set the moment anything starts running, cleared when the queue drains
    // and the notification has fired. Without it an idle queue would notify
    // every time it was polled.
    bool m_notifyPending = false;
    int m_completedSinceDrain = 0;
    int m_failedSinceDrain = 0;
};
