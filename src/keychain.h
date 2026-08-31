#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QUuid>

class QThread;

// Credential storage in the Secret Service, through libsecret.
//
// libsecret's async API wants a GMainLoop we do not run, so the synchronous
// calls run on one private worker thread and results come back over queued
// signals. Every caller sees an async, non-blocking API; no GLib loop is
// integrated, no process is spawned, and no secret ever touches argv.
//
// A missing or refused Secret Service is a first-class state, not an error:
// passwords then live in memory for this session only. Plaintext is never
// written to disk under any circumstance.
class Keychain : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY availabilityChanged)

public:
    explicit Keychain(QObject *parent = nullptr);
    ~Keychain() override;

    // The `application` attribute every entry is filed under. Defaults to
    // "omaport"; the test suite uses "omaport-test" so it can never read or
    // delete the user's real credentials.
    void setApplication(const QString &application);
    QString application() const { return m_application; }

    // True when a Secret Service answered. Probed once, on the worker thread,
    // and cached — the answer cannot change without the session restarting.
    bool isAvailable() const;

    // All three are async: exactly one of the matching signals follows.
    // `label` is what a keyring browser shows, e.g. "omaport: Backup server".
    void store(const QUuid &id, const QString &label, const QString &secret);
    void lookup(const QUuid &id);
    void erase(const QUuid &id);

signals:
    // ok == false carries `error` in words a user can act on.
    void stored(const QUuid &id, bool ok, const QString &error);
    // `secret` is empty when there is simply no entry for this id — an
    // unknown bookmark is a normal answer, never a failure.
    void found(const QUuid &id, const QString &secret);
    void lookupFailed(const QUuid &id, const QString &error);
    void erased(const QUuid &id, bool ok, const QString &error);
    void availabilityChanged();

private:
    class Worker;

    QThread *m_thread = nullptr;
    Worker *m_worker = nullptr;
    QString m_application;
    // The session-only fallback used when no Secret Service answered. Cleared
    // when we are destroyed, and never serialised anywhere.
    QHash<QUuid, QString> m_session;
    mutable bool m_available = false;
};
