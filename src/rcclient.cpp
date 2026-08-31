#include "rcclient.h"

#include <QJsonDocument>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

namespace {
// rclone answers an unauthenticated call with a bare 401 and no JSON body, so
// that case needs a message of our own. Everything else carries rclone's.
RcError errorFromReply(const QString &path, QNetworkReply *reply) {
    RcError error;
    error.path = path;
    error.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    // The body is the authoritative source: rclone puts the real explanation
    // there, and reply->errorString() only ever says "server replied: ...".
    const QByteArray body = reply->readAll();
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject object = doc.object();
        error.message = object.value(QStringLiteral("error")).toString();
        if (const int status = object.value(QStringLiteral("status")).toInt(); status != 0)
            error.status = status;
        if (const QString reported = object.value(QStringLiteral("path")).toString();
                !reported.isEmpty())
            error.path = reported;
    }

    if (error.message.isEmpty() && error.status == 401)
        error.message = QObject::tr("The rclone engine rejected our credentials.");
    if (error.message.isEmpty())
        error.message = reply->errorString();
    // Never a silent empty failure: something always reaches the error bar.
    if (error.message.isEmpty())
        error.message = QObject::tr("The rclone engine did not answer.");

    return error;
}

// A request the server never began answering: the connection went away with no
// status line and not one byte of body. rclone cannot have run it, so sending it
// again is safe for every rc path — mkdir and deletefile included, which is why
// this asks for all three conditions rather than the error code alone.
//
// QNetworkAccessManager keeps connections to the daemon alive and reuses them,
// and a reused connection can be one the server is closing at that instant. Qt
// does not retry it. Nothing here was wrong with the request.
bool serverNeverAnswered(const QNetworkReply *reply) {
    return reply->error() == QNetworkReply::RemoteHostClosedError
           && !reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()
           && reply->bytesAvailable() == 0;
}
} // namespace

RcCall::RcCall(const QString &path, QNetworkReply *reply, Resend resend, QObject *parent)
    : QObject(parent), m_path(path), m_resend(std::move(resend)) {
    adopt(reply);
}

void RcCall::adopt(QNetworkReply *reply) {
    m_reply = reply;
    reply->setParent(this);
    connect(reply, &QNetworkReply::finished, this, &RcCall::handleReply);
}

RcCall::~RcCall() {
    // Dropping the handle cancels the work it stands for. Marked aborted
    // first: abort() makes the reply emit finished() synchronously, and
    // handleReply() must take the silent path rather than read a closed device
    // and emit failed() from inside a destructor.
    if (m_reply && !m_finished) {
        m_aborted = true;
        m_reply->abort();
    }
}

void RcCall::abort() {
    if (m_finished || m_aborted)
        return;
    m_aborted = true;
    if (m_reply)
        m_reply->abort();
}

void RcCall::handleReply() {
    // An aborted call is a call the caller stopped caring about. Emitting
    // either signal here would deliver a listing for a directory the user has
    // already navigated away from.
    if (m_aborted) {
        deleteLater();
        return;
    }

    // One retry, and only for the case where the request provably never ran.
    // The daemon closing a pooled connection is not a failure of this call, and
    // reporting it as one puts "Connection closed" over a directory the user is
    // looking at. A second stale connection, or any other error, still fails.
    if (!m_retried && m_resend && serverNeverAnswered(m_reply)) {
        m_retried = true;
        // Disconnected before deleteLater() so the dead reply, which is mid
        // finished() right now, cannot call back into us a second time.
        m_reply->disconnect(this);
        m_reply->deleteLater();
        adopt(m_resend());
        return;
    }

    m_finished = true;

    if (m_reply->error() != QNetworkReply::NoError) {
        emit failed(errorFromReply(m_path, m_reply));
        deleteLater();
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(m_reply->readAll());
    if (!doc.isObject()) {
        // rc output is always a JSON object; anything else means we are not
        // talking to an rclone daemon.
        RcError error;
        error.path = m_path;
        error.status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        error.message = tr("The rclone engine returned a malformed reply.");
        emit failed(error);
        deleteLater();
        return;
    }

    emit finished(doc.object());
    deleteLater();
}

RcJobWatcher::RcJobWatcher(RcClient *client, qint64 jobId, int intervalMs)
    : QObject(client), m_client(client), m_jobId(jobId), m_timer(new QTimer(this)) {
    m_timer->setInterval(intervalMs);
    connect(m_timer, &QTimer::timeout, this, &RcJobWatcher::tick);
    m_timer->start();
    // Report once immediately rather than idling for a whole interval on a job
    // that has already finished.
    tick();
}

void RcJobWatcher::stop() {
    m_timer->stop();
    if (m_inFlight)
        m_inFlight->abort();
    m_inFlight = nullptr;
}

void RcJobWatcher::tick() {
    // Never stack status calls: a slow answer must not queue up behind itself.
    if (m_inFlight)
        return;

    m_inFlight = m_client->jobStatus(m_jobId);

    connect(m_inFlight, &RcCall::finished, this, [this](const QJsonObject &status) {
        m_inFlight = nullptr;
        if (!status.value(QStringLiteral("finished")).toBool()) {
            emit progress(status);
            return;
        }
        m_timer->stop();
        emit finished(status);
        deleteLater();
    });

    connect(m_inFlight, &RcCall::failed, this, [this](const RcError &error) {
        m_inFlight = nullptr;
        m_timer->stop();
        emit failed(error);
        deleteLater();
    });
}

RcClient::RcClient(QObject *parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this)) {}

RcClient::~RcClient() {
    // Outstanding calls die first, while the network manager they were made
    // through is still alive. Left to QObject's own child destruction the
    // order is whatever the child list happens to be, and ~RcCall aborting a
    // reply whose manager has already gone is a crash on the way out.
    const QList<RcCall *> pending = findChildren<RcCall *>(Qt::FindDirectChildrenOnly);
    for (RcCall *call : pending)
        delete call;
}

void RcClient::setEndpoint(quint16 port, const QString &user, const QString &password) {
    m_port = port;
    // Sent preemptively. Waiting for a 401 and answering authenticationRequired
    // would double every request, and would turn a wrong password into a retry
    // loop instead of a clean failure.
    const QByteArray credentials = (user + QLatin1Char(':') + password).toUtf8();
    m_authHeader = "Basic " + credentials.toBase64();
}

QUrl RcClient::endpointFor(const QString &path) const {
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(QStringLiteral("127.0.0.1"));
    url.setPort(m_port);
    url.setPath(QLatin1Char('/') + path);
    return url;
}

RcCall *RcClient::call(const QString &path, const QJsonObject &params) {
    QNetworkRequest request(endpointFor(path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", m_authHeader);
    const QByteArray body = QJsonDocument(params).toJson(QJsonDocument::Compact);

    // The same request, sent the same way, is what RcCall retries with. Captured
    // by value: the call outlives this function, and m_net outlives the call.
    auto resend = [net = m_net, request, body] { return net->post(request, body); };

    return new RcCall(path, m_net->post(request, body), std::move(resend), this);
}

RcCall *RcClient::callAsync(const QString &path, const QJsonObject &params, const QString &group) {
    QJsonObject body = params;
    body.insert(QStringLiteral("_async"), true);
    if (!group.isEmpty())
        body.insert(QStringLiteral("_group"), group);
    return call(path, body);
}

RcCall *RcClient::jobStatus(qint64 jobId) {
    return call(QStringLiteral("job/status"), {{QStringLiteral("jobid"), jobId}});
}

RcCall *RcClient::stopJob(qint64 jobId) {
    return call(QStringLiteral("job/stop"), {{QStringLiteral("jobid"), jobId}});
}

RcJobWatcher *RcClient::pollJob(qint64 jobId, int intervalMs) {
    return new RcJobWatcher(this, jobId, intervalMs);
}
