#include "navigator.h"

#include <QVariantMap>

namespace navigator {

QString normalize(const QString &path) {
    QStringList stack;
    // Qt::SkipEmptyParts is what collapses `//` and the leading/trailing slash
    // in one pass, so those cases need no special handling below.
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part == QLatin1String("."))
            continue;
        if (part == QLatin1String("..")) {
            // Clamped, not propagated: `..` at the root stays at the root
            // rather than addressing outside the bookmark's fs.
            if (!stack.isEmpty())
                stack.removeLast();
            continue;
        }
        stack.append(part);
    }
    return stack.join(QLatin1Char('/'));
}

QStringList segments(const QString &path) {
    const QString normalized = normalize(path);
    if (normalized.isEmpty())
        return {};
    return normalized.split(QLatin1Char('/'));
}

QString join(const QString &base, const QString &leaf) {
    if (leaf.isEmpty())
        return normalize(base);
    if (base.isEmpty())
        return normalize(leaf);
    return normalize(base + QLatin1Char('/') + leaf);
}

QString parent(const QString &path) {
    QStringList parts = segments(path);
    if (parts.isEmpty())
        return {};
    parts.removeLast();
    return parts.join(QLatin1Char('/'));
}

} // namespace navigator

Navigator::Navigator(QObject *parent) : QObject(parent) {}

QVariantList Navigator::breadcrumbs() const {
    QVariantList crumbs;
    // Nothing to decompose when there is no remote: a disconnected browser
    // shows an empty path bar, not a crumb labelled "Root" leading nowhere.
    if (!isConnected())
        return crumbs;

    QVariantMap root;
    root.insert(QStringLiteral("name"),
                m_rootLabel.isEmpty() ? tr("Root") : m_rootLabel);
    root.insert(QStringLiteral("path"), QString());
    crumbs.append(root);

    QString walked;
    const QStringList walkable = navigator::segments(m_path);
    for (const QString &part : walkable) {
        walked = navigator::join(walked, part);
        QVariantMap crumb;
        crumb.insert(QStringLiteral("name"), part);
        crumb.insert(QStringLiteral("path"), walked);
        crumbs.append(crumb);
    }
    return crumbs;
}

void Navigator::open(const QString &fs, const QString &path, const QString &rootLabel) {
    m_fs = fs;
    m_rootLabel = rootLabel;
    m_home = navigator::normalize(path);
    m_back.clear();
    m_forward.clear();
    emit remoteChanged();
    emit historyChanged();

    // Always emitted, even when the path is unchanged from the last
    // connection: a fresh remote is a fresh listing.
    m_path = m_home;
    emit pathChanged();
}

void Navigator::close() {
    m_fs.clear();
    m_rootLabel.clear();
    m_home.clear();
    m_path.clear();
    m_back.clear();
    m_forward.clear();
    emit remoteChanged();
    emit historyChanged();
    emit pathChanged();
}

void Navigator::setPath(const QString &path, bool record) {
    const QString target = navigator::normalize(path);
    if (target == m_path)
        return;
    if (record) {
        m_back.append(m_path);
        m_forward.clear();
        emit historyChanged();
    }
    m_path = target;
    emit pathChanged();
}

void Navigator::goTo(const QString &path) { setPath(path, true); }

void Navigator::descend(const QString &name) {
    setPath(navigator::join(m_path, name), true);
}

void Navigator::up() {
    if (!canGoUp())
        return;
    setPath(navigator::parent(m_path), true);
}

void Navigator::goHome() { setPath(m_home, true); }

void Navigator::back() {
    if (m_back.isEmpty())
        return;
    m_forward.prepend(m_path);
    m_path = m_back.takeLast();
    emit historyChanged();
    emit pathChanged();
}

void Navigator::forward() {
    if (m_forward.isEmpty())
        return;
    m_back.append(m_path);
    m_path = m_forward.takeFirst();
    emit historyChanged();
    emit pathChanged();
}
