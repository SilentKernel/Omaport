#include "folderpicker.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QUrl>

namespace {

constexpr const char *kPortalService = "org.freedesktop.portal.Desktop";
constexpr const char *kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char *kChooserInterface = "org.freedesktop.portal.FileChooser";
constexpr const char *kRequestInterface = "org.freedesktop.portal.Request";

QString portalToken() {
    return QStringLiteral("omaport_%1").arg(QRandomGenerator::global()->generate());
}

// The portal takes paths as NUL-terminated byte arrays, not strings.
QByteArray portalPathBytes(const QString &path) {
    QByteArray bytes = path.toUtf8();
    bytes.append('\0');
    return bytes;
}

} // namespace

FolderPicker::FolderPicker(QObject *parent) : QObject(parent) {}

void FolderPicker::chooseFolder(const QString &title, const QString &startIn) {
    if (m_pending)
        return;

    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusInterface portal(QLatin1String(kPortalService), QLatin1String(kPortalPath),
                          QLatin1String(kChooserInterface), bus);
    if (!portal.isValid()) {
        emit failed(tr("The desktop portal file chooser is not available. "
                       "Install xdg-desktop-portal to choose a folder."));
        return;
    }

    const QString folder = QDir(startIn).exists() ? startIn : QDir::homePath();

    QVariantMap options;
    options.insert(QStringLiteral("accept_label"), tr("Download here"));
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("multiple"), false);
    // The one thing that turns a file chooser into a folder chooser.
    options.insert(QStringLiteral("directory"), true);
    options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));

    // Subscribe at the request path the portal will derive from our
    // handle_token *before* making the call, so a response cannot slip past
    // while the match rule is still being installed.
    const QString token = portalToken();
    options.insert(QStringLiteral("handle_token"), token);
    QString sender = bus.baseService().mid(1);
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    const QString predictedPath =
            QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

    m_pending = true;
    if (!connectToRequestPath(predictedPath)) {
        clearPending();
        emit failed(tr("Could not listen for the folder chooser's answer."));
        return;
    }

    auto *watcher = new QDBusPendingCallWatcher(
            portal.asyncCall(QStringLiteral("OpenFile"), QString(), title, options), this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();

        // The response may already have been handled while the reply was still
        // in flight.
        if (!m_pending)
            return;

        if (reply.isError()) {
            clearPending();
            emit failed(tr("The folder chooser failed: %1").arg(reply.error().message()));
            return;
        }

        // Old portal versions can hand back a different request path than the
        // handle_token predicts; move the subscription over if so.
        const QString actualPath = reply.value().path();
        if (actualPath != m_pendingPath) {
            QDBusConnection::sessionBus().disconnect(
                    QLatin1String(kPortalService), m_pendingPath,
                    QLatin1String(kRequestInterface), QStringLiteral("Response"), this,
                    SLOT(handleResponse(uint, QVariantMap)));
            if (!connectToRequestPath(actualPath)) {
                clearPending();
                emit failed(tr("Could not listen for the folder chooser's answer."));
            }
        }
    });
}

bool FolderPicker::connectToRequestPath(const QString &path) {
    m_pendingPath = path;
    return QDBusConnection::sessionBus().connect(
            QLatin1String(kPortalService), m_pendingPath, QLatin1String(kRequestInterface),
            QStringLiteral("Response"), this, SLOT(handleResponse(uint, QVariantMap)));
}

void FolderPicker::handleResponse(uint response, const QVariantMap &results) {
    clearPending();

    // 0 is success, 1 is the user cancelling, 2 is the portal giving up.
    if (response != 0) {
        emit cancelled();
        return;
    }

    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty()) {
        emit cancelled();
        return;
    }

    const QString path = QUrl(uris.first()).toLocalFile();
    if (path.isEmpty()) {
        emit failed(tr("That folder is not on this machine."));
        return;
    }
    emit folderChosen(path);
}

void FolderPicker::clearPending() {
    if (!m_pendingPath.isEmpty()) {
        QDBusConnection::sessionBus().disconnect(
                QLatin1String(kPortalService), m_pendingPath, QLatin1String(kRequestInterface),
                QStringLiteral("Response"), this, SLOT(handleResponse(uint, QVariantMap)));
    }
    m_pendingPath.clear();
    m_pending = false;
}
