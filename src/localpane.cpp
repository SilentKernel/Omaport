#include "localpane.h"

#include <QDir>
#include <QFileInfo>
#include <QVariantMap>

namespace localpane {

QString localFs() { return QStringLiteral(":local:/"); }

QString pathForDirectory(const QString &directory) {
    return navigator::normalize(QDir::cleanPath(directory));
}

QString directoryForPath(const QString &path) {
    const QString normalized = navigator::normalize(path);
    return normalized.isEmpty() ? QStringLiteral("/")
                                : QLatin1Char('/') + normalized;
}

QString startingFolder(const QString &remembered) {
    QString home = QDir::homePath();
    if (remembered.isEmpty())
        return home;
    const QFileInfo info(remembered);
    // Readable, because a directory whose contents we cannot list is as good
    // as absent to a file pane — and executable, which is what actually gates
    // entering it on a POSIX filesystem.
    if (info.exists() && info.isDir() && info.isReadable() && info.isExecutable())
        return QDir(remembered).absolutePath();
    return home;
}

} // namespace localpane

LocalPane::LocalPane(QObject *parent)
    : QObject(parent), m_navigator(new Navigator(this)), m_listing(new ListingModel(this)) {
    // The same one rule the browser has: wherever the navigator points, that is
    // what the listing shows.
    connect(m_navigator, &Navigator::pathChanged, this, [this] {
        m_listing->load(m_navigator->fs(), m_navigator->path());
        emit directoryChanged();
    });
}

void LocalPane::setClient(RcClient *client) { m_listing->setClient(client); }

QString LocalPane::directory() const {
    return localpane::directoryForPath(m_navigator->path());
}

void LocalPane::setVisible(bool visible) {
    if (visible == m_visible)
        return;
    m_visible = visible;
    emit visibleChanged();
}

void LocalPane::openFolder(const QString &directory) {
    const QString target = localpane::startingFolder(directory);
    const QString path = localpane::pathForDirectory(target);

    if (!m_navigator->isConnected()) {
        // The first folder is where the history starts, and the one Alt+Home
        // comes back to.
        // The root crumb is the filesystem's root, because that is what the
        // pane's root actually is — `..` at the top of it stays there.
        m_navigator->open(localpane::localFs(), path, QStringLiteral("/"));
        emit directoryChanged();
        return;
    }
    m_navigator->goTo(path);
}

QVariantList LocalPane::pathsFor(const QVariantList &rows) const {
    QVariantList paths;
    paths.reserve(rows.size());
    for (const QVariant &value : rows) {
        const QVariantMap entry = m_listing->get(value.toInt());
        if (entry.isEmpty())
            continue;
        paths.append(localpane::directoryForPath(entry.value(QStringLiteral("path")).toString()));
    }
    return paths;
}
