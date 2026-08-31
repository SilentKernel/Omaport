#include "keychain.h"

#include <QThread>

// GLib's D-Bus headers declare a struct member called `signals`, which Qt has
// turned into a keyword. Qt's own macro is restored immediately afterwards.
#undef signals
#include <libsecret/secret.h>
#define signals Q_SIGNALS

namespace {

// The attribute set every Omaport entry carries. `application` scopes us away
// from every other app's secrets; `bookmark` is the bookmark's uuid, which is
// never reused, so a deleted bookmark's password can never be handed to a new
// one.
const SecretSchema *omaportSchema() {
    static const SecretSchema schema = {
        "org.omarchy.omaport.Password",
        SECRET_SCHEMA_NONE,
        {
            {"application", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"bookmark", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, 0, 0, 0, 0, 0, 0, 0,
    };
    return &schema;
}

QString keyFor(const QUuid &id) { return id.toString(QUuid::WithoutBraces); }

// A GError turned into one sentence, and freed. Empty when there was none.
QString takeError(GError *error) {
    if (!error)
        return {};
    const QString message = QString::fromUtf8(error->message);
    g_error_free(error);
    return message;
}

} // namespace

// Everything that talks to libsecret. Lives on its own thread for its whole
// life; the only things crossing back are Qt signals.
class Keychain::Worker : public QObject {
    Q_OBJECT

public:
    explicit Worker(const QString &application) : m_application(application) {}

public Q_SLOTS:
    void setApplication(const QString &application) { m_application = application; }

    void doStore(const QUuid &id, const QString &label, const QString &secret) {
        GError *error = nullptr;
        const QByteArray key = keyFor(id).toUtf8();
        const QByteArray app = m_application.toUtf8();
        secret_password_store_sync(omaportSchema(), SECRET_COLLECTION_DEFAULT,
                                   label.toUtf8().constData(), secret.toUtf8().constData(),
                                   nullptr, &error, "application", app.constData(),
                                   "bookmark", key.constData(), nullptr);
        const QString message = takeError(error);
        emit stored(id, message.isEmpty(), message);
    }

    void doLookup(const QUuid &id) {
        GError *error = nullptr;
        const QByteArray key = keyFor(id).toUtf8();
        const QByteArray app = m_application.toUtf8();
        gchar *secret = secret_password_lookup_sync(omaportSchema(), nullptr, &error,
                                                    "application", app.constData(),
                                                    "bookmark", key.constData(), nullptr);
        const QString message = takeError(error);
        if (!message.isEmpty()) {
            emit lookupFailed(id, message);
            return;
        }

        // No entry is a perfectly ordinary answer: a bookmark saved without a
        // password looks exactly like this.
        if (!secret) {
            emit found(id, QString());
            return;
        }

        const QString value = QString::fromUtf8(secret);
        // Wipes the page before releasing it, rather than leaving the
        // plaintext in freed heap.
        secret_password_free(secret);
        emit found(id, value);
    }

    void doErase(const QUuid &id) {
        GError *error = nullptr;
        const QByteArray key = keyFor(id).toUtf8();
        const QByteArray app = m_application.toUtf8();
        secret_password_clear_sync(omaportSchema(), nullptr, &error, "application",
                                   app.constData(), "bookmark", key.constData(), nullptr);
        const QString message = takeError(error);
        emit erased(id, message.isEmpty(), message);
    }

Q_SIGNALS:
    void stored(const QUuid &id, bool ok, const QString &error);
    void found(const QUuid &id, const QString &secret);
    void lookupFailed(const QUuid &id, const QString &error);
    void erased(const QUuid &id, bool ok, const QString &error);

private:
    QString m_application;
};

Keychain::Keychain(QObject *parent)
    : QObject(parent), m_application(QStringLiteral("omaport")) {
    // One synchronous probe, here, before any worker exists: the answer cannot
    // change while the session lives, and every later decision depends on it.
    GError *error = nullptr;
    SecretService *service = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &error);
    if (service) {
        m_available = true;
        g_object_unref(service);
    }
    takeError(error);

    if (!m_available)
        return;

    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("omaport-keychain"));
    m_worker = new Worker(m_application);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);

    connect(m_worker, &Worker::stored, this, &Keychain::stored);
    connect(m_worker, &Worker::found, this, &Keychain::found);
    connect(m_worker, &Worker::lookupFailed, this, &Keychain::lookupFailed);
    connect(m_worker, &Worker::erased, this, &Keychain::erased);

    m_thread->start();
}

Keychain::~Keychain() {
    if (m_thread) {
        m_thread->quit();
        m_thread->wait();
    }
    m_session.clear();
}

bool Keychain::isAvailable() const { return m_available; }

void Keychain::setApplication(const QString &application) {
    if (application.isEmpty() || application == m_application)
        return;
    m_application = application;
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "setApplication", Qt::QueuedConnection,
                                  Q_ARG(QString, application));
}

void Keychain::store(const QUuid &id, const QString &label, const QString &secret) {
    if (!m_worker) {
        // No keyring: remember it for this run only. The dialog has already
        // told the user this will not survive a restart.
        m_session.insert(id, secret);
        QMetaObject::invokeMethod(
            this, [this, id] { emit stored(id, true, QString()); }, Qt::QueuedConnection);
        return;
    }
    QMetaObject::invokeMethod(m_worker, "doStore", Qt::QueuedConnection, Q_ARG(QUuid, id),
                              Q_ARG(QString, label), Q_ARG(QString, secret));
}

void Keychain::lookup(const QUuid &id) {
    if (!m_worker) {
        const QString secret = m_session.value(id);
        QMetaObject::invokeMethod(
            this, [this, id, secret] { emit found(id, secret); }, Qt::QueuedConnection);
        return;
    }
    QMetaObject::invokeMethod(m_worker, "doLookup", Qt::QueuedConnection, Q_ARG(QUuid, id));
}

void Keychain::erase(const QUuid &id) {
    if (!m_worker) {
        m_session.remove(id);
        QMetaObject::invokeMethod(
            this, [this, id] { emit erased(id, true, QString()); }, Qt::QueuedConnection);
        return;
    }
    QMetaObject::invokeMethod(m_worker, "doErase", Qt::QueuedConnection, Q_ARG(QUuid, id));
}

#include "keychain.moc"
