#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;
class RcClient;

// One rclone rc failure, in the shape rclone actually reports it: an HTTP
// error status plus a JSON body carrying `error`, `input`, `status`, `path`.
// The browser's error bar shows `message` verbatim, so it is never rewritten.
struct RcError {
    QString message;
    int status = 0;
    QString path;

    bool isValid() const { return !message.isEmpty(); }
};

Q_DECLARE_METATYPE(RcError)

// One in-flight rc call, and the handle used to cancel it. A directory listing
// must die the moment the user navigates away, so every call is abortable and
// an aborted call emits nothing at all.
//
// Owned by the RcClient that made it: it deleteLater()s itself once it has
// emitted, and deleting it early aborts the request.
class RcCall : public QObject {
    Q_OBJECT

public:
    ~RcCall() override;

    // The rc path this call was made against, e.g. "operations/list".
    QString path() const { return m_path; }
    bool isFinished() const { return m_finished; }

public slots:
    // Cancels the request. Nothing is emitted afterwards.
    void abort();

signals:
    void finished(const QJsonObject &result);
    void failed(const RcError &error);

private:
    friend class RcClient;

    // Sends the identical request again, on a fresh connection. Held rather
    // than the request and body themselves so that RcClient::call() stays the
    // only place that knows how an rc request is built.
    using Resend = std::function<QNetworkReply *()>;

    RcCall(const QString &path, QNetworkReply *reply, Resend resend, QObject *parent);

    // Takes ownership of a reply and waits on it. Used for the first request
    // and for the one retry, so both are wired up identically.
    void adopt(QNetworkReply *reply);
    void handleReply();

    QString m_path;
    QNetworkReply *m_reply = nullptr;
    Resend m_resend;
    bool m_finished = false;
    bool m_aborted = false;
    bool m_retried = false;
};

// Polls job/status on a timer until an async job reports itself finished.
// Created by RcClient::pollJob(); deletes itself once the job settles.
class RcJobWatcher : public QObject {
    Q_OBJECT

public:
    qint64 jobId() const { return m_jobId; }

public slots:
    void stop();

signals:
    // One tick of job/status while the job is still running.
    void progress(const QJsonObject &status);
    // The job reported `finished: true`. `status` carries rclone's `success`
    // and `error` fields — a finished job is not necessarily a successful one.
    void finished(const QJsonObject &status);
    // The status call itself failed (transport error, daemon gone, job
    // expired). Distinct from a job that ran and failed.
    void failed(const RcError &error);

private:
    friend class RcClient;
    RcJobWatcher(RcClient *client, qint64 jobId, int intervalMs);

    void tick();

    RcClient *m_client = nullptr;
    qint64 m_jobId = 0;
    QTimer *m_timer = nullptr;
    RcCall *m_inFlight = nullptr;
};

// A thin async JSON-RPC client for the rclone remote-control API.
//
// Deliberately generic: it knows about POSTing JSON, basic auth, error bodies
// and async jobs, and nothing whatsoever about listings or transfers. Those
// live in the models that use this class.
class RcClient : public QObject {
    Q_OBJECT

public:
    explicit RcClient(QObject *parent = nullptr);
    ~RcClient() override;

    // Where to call and who to call as. Re-callable: RcDaemon points the
    // client at a fresh port and fresh credentials after a respawn.
    void setEndpoint(quint16 port, const QString &user, const QString &password);
    quint16 port() const { return m_port; }
    bool hasEndpoint() const { return m_port != 0; }

    // POST `params` as a JSON body to `path`. Every rc call is a POST.
    RcCall *call(const QString &path, const QJsonObject &params = {});

    // Same, but tagged `_async` so rclone returns {jobid, executeId} at once
    // instead of blocking, and `_group` so core/stats can be scoped to just
    // this job. An empty group is omitted rather than sent blank.
    RcCall *callAsync(const QString &path, const QJsonObject &params,
                      const QString &group = QString());

    RcCall *jobStatus(qint64 jobId);
    RcCall *stopJob(qint64 jobId);

    // job/status on a timer. The watcher is parented to this client.
    RcJobWatcher *pollJob(qint64 jobId, int intervalMs = 250);

private:
    QUrl endpointFor(const QString &path) const;

    QNetworkAccessManager *m_net = nullptr;
    quint16 m_port = 0;
    QByteArray m_authHeader;
};
