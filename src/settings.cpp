#include "settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStandardPaths>

#include <cstdio>

namespace {

constexpr int kStoreVersion = 1;

QString defaultStorePath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("settings.json"));
}

} // namespace

Settings::Settings(QObject *parent) : QObject(parent), m_storePath(defaultStorePath()) {
    load();
}

void Settings::setStorePath(const QString &path) {
    if (path == m_storePath)
        return;
    m_storePath = path;
    m_loadFailed = false;
    load();
}

void Settings::setDownloadFolder(const QString &folder) {
    if (folder == m_downloadFolder)
        return;
    m_downloadFolder = folder;
    emit downloadFolderChanged();
    persist();
}

void Settings::setConcurrentTransfers(int count) {
    const int clamped = qBound(MinConcurrency, count, MaxConcurrency);
    if (clamped == m_concurrentTransfers)
        return;
    m_concurrentTransfers = clamped;
    emit concurrentTransfersChanged();
    persist();
}

void Settings::setShowHidden(bool show) {
    if (show == m_showHidden)
        return;
    m_showHidden = show;
    emit showHiddenChanged();
    persist();
}

void Settings::setConfirmOnDelete(bool confirm) {
    if (confirm == m_confirmOnDelete)
        return;
    m_confirmOnDelete = confirm;
    emit confirmOnDeleteChanged();
    persist();
}

void Settings::setLocalFolder(const QString &folder) {
    if (folder == m_localFolder)
        return;
    m_localFolder = folder;
    emit localFolderChanged();
    persist();
}

void Settings::setLocalPaneVisible(bool visible) {
    if (visible == m_localPaneVisible)
        return;
    m_localPaneVisible = visible;
    emit localPaneVisibleChanged();
    persist();
}

bool Settings::load() {
    const QString previousFolder = m_downloadFolder;
    const int previousConcurrency = m_concurrentTransfers;
    const bool previousHidden = m_showHidden;
    const bool previousConfirm = m_confirmOnDelete;
    const QString previousLocalFolder = m_localFolder;
    const bool previousLocalPaneVisible = m_localPaneVisible;

    // Whatever happens below, the in-memory values end up defined: either the
    // file's, or the defaults.
    m_downloadFolder.clear();
    m_concurrentTransfers = DefaultConcurrency;
    m_showHidden = false;
    m_confirmOnDelete = true;
    m_localFolder.clear();
    m_localPaneVisible = false;

    bool ok = true;
    QFile file(m_storePath);
    if (!file.exists()) {
        setError(QString());
    } else if (!file.open(QIODevice::ReadOnly)) {
        setError(tr("Could not read %1: %2").arg(m_storePath, file.errorString()), true);
        ok = false;
    } else {
        const QByteArray contents = file.readAll();
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(contents, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            // Left exactly as it is, like the bookmark store: a parser we lost
            // an argument with is no reason to delete someone's file.
            setError(tr("%1 is damaged (%2). Preferences were reset to their defaults for "
                        "this session, and the file has been left untouched.")
                         .arg(QFileInfo(m_storePath).fileName(), parseError.errorString()),
                     true);
            ok = false;
        } else {
            const QJsonObject root = document.object();
            m_downloadFolder = root.value(QStringLiteral("downloadFolder")).toString();
            m_concurrentTransfers = qBound(
                MinConcurrency,
                root.value(QStringLiteral("concurrentTransfers")).toInt(DefaultConcurrency),
                MaxConcurrency);
            m_showHidden = root.value(QStringLiteral("showHidden")).toBool(false);
            m_confirmOnDelete = root.value(QStringLiteral("confirmOnDelete")).toBool(true);
            m_localFolder = root.value(QStringLiteral("localFolder")).toString();
            m_localPaneVisible = root.value(QStringLiteral("localPaneVisible")).toBool(false);
            setError(QString());
        }
    }

    if (m_downloadFolder != previousFolder)
        emit downloadFolderChanged();
    if (m_concurrentTransfers != previousConcurrency)
        emit concurrentTransfersChanged();
    if (m_showHidden != previousHidden)
        emit showHiddenChanged();
    if (m_confirmOnDelete != previousConfirm)
        emit confirmOnDeleteChanged();
    if (m_localFolder != previousLocalFolder)
        emit localFolderChanged();
    if (m_localPaneVisible != previousLocalPaneVisible)
        emit localPaneVisibleChanged();
    return ok;
}

bool Settings::persist() {
    if (m_loadFailed) {
        setError(tr("Preferences were not saved: %1 could not be read and will not be "
                    "overwritten.")
                     .arg(QFileInfo(m_storePath).fileName()),
                 true);
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kStoreVersion);
    root.insert(QStringLiteral("downloadFolder"), m_downloadFolder);
    root.insert(QStringLiteral("concurrentTransfers"), m_concurrentTransfers);
    root.insert(QStringLiteral("showHidden"), m_showHidden);
    root.insert(QStringLiteral("confirmOnDelete"), m_confirmOnDelete);
    root.insert(QStringLiteral("localFolder"), m_localFolder);
    root.insert(QStringLiteral("localPaneVisible"), m_localPaneVisible);
    const QByteArray contents = QJsonDocument(root).toJson(QJsonDocument::Indented);

    QDir().mkpath(QFileInfo(m_storePath).absolutePath());

    // Temp file, flushed, renamed: either the old file or the new one, never a
    // half-written one. The same shape as BookmarkModel::persist().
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
        tmp.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    }

    if (std::rename(QFile::encodeName(tmpPath).constData(),
                    QFile::encodeName(m_storePath).constData())
        != 0) {
        setError(tr("Could not replace %1. Your previous preferences are still there.")
                     .arg(m_storePath));
        QFile::remove(tmpPath);
        return false;
    }

    setError(QString());
    return true;
}

void Settings::setError(const QString &error, bool loadFailure) {
    const bool failedChanged = m_loadFailed != loadFailure;
    // A load failure latches: it is only cleared by a load that worked.
    m_loadFailed = loadFailure;
    if (m_error == error && !failedChanged)
        return;
    m_error = error;
    emit errorChanged();
}
