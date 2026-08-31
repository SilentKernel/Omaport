#include "bookmarkexport.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>

#include "keychain.h"
#include "vault.h"

namespace {

// The payload inside the envelope. Versioned separately from the envelope: the
// envelope says how the file is sealed, this says what is in it.
constexpr int PayloadVersion = 1;

// The largest export we will read into memory. Nothing in the file can be
// trusted until vault::open() has checked its tag, and reading it is what has
// to happen first — so the size is checked before the read rather than after.
//
// About four thousand bookmarks; a real export is a few kilobytes. A
// legitimate file hitting this would be a bug in Omaport rather than a mistake
// by whoever picked it, which is why the refusal says the number out loud.
constexpr qint64 MaxFileBytes = qint64{8} * 1024 * 1024;

} // namespace

BookmarkExport::BookmarkExport(BookmarkModel *bookmarks, Keychain *keychain, QObject *parent)
    : QObject(parent), m_bookmarks(bookmarks), m_keychain(keychain) {
    // One export is in flight at a time, so a signal for an id we are not
    // waiting on is somebody else's lookup and is left alone.
    connect(m_keychain, &Keychain::found, this, [this](const QUuid &id, const QString &secret) {
        if (!m_awaiting.remove(id))
            return;
        // An empty secret is a normal answer — a bookmark that never had a
        // password saved. It exports as one without a password.
        if (!secret.isEmpty())
            m_secrets.insert(id, secret);
        if (m_awaiting.isEmpty())
            finishExport();
    });
    connect(m_keychain, &Keychain::lookupFailed, this, [this](const QUuid &id, const QString &) {
        if (!m_awaiting.remove(id))
            return;
        // A keyring that will not answer for one bookmark must not lose the
        // other nine: that bookmark simply exports without its password, and
        // the file still arrives.
        if (m_awaiting.isEmpty())
            finishExport();
    });
}

QString BookmarkExport::localPathOf(const QString &pathOrUrl) {
    if (!pathOrUrl.startsWith(QStringLiteral("file://")))
        return pathOrUrl;
    const QUrl url(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

void BookmarkExport::exportBookmarks(const QStringList &ids, const QString &path,
                                     const QString &password) {
    if (m_busy) {
        emit exportFinished(false, tr("Another export is still running."), 0);
        return;
    }

    m_queued.clear();
    m_secrets.clear();
    m_awaiting.clear();
    m_path = localPathOf(path);
    m_password = password;

    for (const QString &id : ids) {
        const Bookmark bookmark = m_bookmarks->byId(QUuid::fromString(id));
        if (bookmark.isValid())
            m_queued.append(bookmark);
    }

    if (m_queued.isEmpty()) {
        emit exportFinished(false, tr("Pick at least one bookmark to export."), 0);
        return;
    }
    if (m_path.isEmpty()) {
        emit exportFinished(false, tr("Choose where the export should be written."), 0);
        return;
    }
    if (password.isEmpty()) {
        emit exportFinished(false,
                            tr("Choose a password: an export without one is plain text."), 0);
        return;
    }

    setBusy(true);

    for (const Bookmark &bookmark : std::as_const(m_queued))
        m_awaiting.insert(bookmark.id);
    // Keychain answers every lookup on a queued connection, keyring or not, so
    // the whole batch is asked for before the first answer lands.
    for (const Bookmark &bookmark : std::as_const(m_queued))
        m_keychain->lookup(bookmark.id);
}

void BookmarkExport::finishExport() {
    QJsonArray array;
    for (const Bookmark &bookmark : std::as_const(m_queued)) {
        QJsonObject entry = bookmark.toJson();
        // The whole reason the file needs a password. Absent when there was
        // nothing in the keyring for this bookmark.
        const QString secret = m_secrets.value(bookmark.id);
        if (!secret.isEmpty())
            entry.insert(QStringLiteral("secret"), secret);
        array.append(entry);
    }

    const QJsonObject payload{
        {QStringLiteral("version"), PayloadVersion},
        {QStringLiteral("bookmarks"), array},
    };

    QString error;
    const QByteArray sealed = vault::seal(QJsonDocument(payload).toJson(QJsonDocument::Compact),
                                          m_password, &error);
    if (sealed.isEmpty()) {
        failExport(error);
        return;
    }

    if (!writePrivately(m_path, sealed, &error)) {
        failExport(error);
        return;
    }

    const int count = m_queued.size();
    m_queued.clear();
    m_secrets.clear();
    m_password.clear();
    setBusy(false);
    emit exportFinished(true, tr("Exported %n bookmark(s).", nullptr, count), count);
}

void BookmarkExport::failExport(const QString &message) {
    m_queued.clear();
    m_secrets.clear();
    m_awaiting.clear();
    m_password.clear();
    setBusy(false);
    emit exportFinished(false, message, 0);
}

void BookmarkExport::importFile(const QString &path, const QString &password) {
    if (m_busy) {
        emit importFinished(false, tr("Another export is still running."), 0);
        return;
    }

    QFile file(localPathOf(path));
    if (!file.open(QIODevice::ReadOnly)) {
        emit importFinished(false, tr("%1 could not be read.").arg(file.fileName()), 0);
        return;
    }
    // Bounded by the read rather than by the reported size alone: a character
    // device answers size() with 0 and then hands over bytes forever, so a
    // readAll() trusting that number never returns. One byte past the cap is
    // enough to tell "at the limit" from "over it".
    const QByteArray contents = file.read(MaxFileBytes + 1);
    const bool oversized = file.size() > MaxFileBytes || contents.size() > MaxFileBytes;
    file.close();
    if (oversized) {
        emit importFinished(false,
                            tr("%1 is larger than %2 MB, which no export should be.")
                                .arg(file.fileName())
                                .arg(MaxFileBytes / (qint64{1024} * 1024)),
                            0);
        return;
    }

    QString error;
    const QByteArray plain = vault::open(contents, password, &error);
    if (plain.isEmpty()) {
        emit importFinished(false, error, 0);
        return;
    }

    const QJsonObject payload = QJsonDocument::fromJson(plain).object();
    const QJsonArray array = payload.value(QStringLiteral("bookmarks")).toArray();
    if (array.isEmpty()) {
        emit importFinished(false, tr("That export has no bookmarks in it."), 0);
        return;
    }

    int imported = 0;
    for (const auto &value : array) {
        const QJsonObject entry = value.toObject();
        Bookmark bookmark = Bookmark::fromJson(entry);
        if (!bookmark.isValid())
            continue;

        // A fresh id, always: the import adds bookmarks, it never reaches into
        // one that is already here. It also means the password is filed under
        // an id nothing else is using.
        bookmark.id = QUuid::createUuid();
        // Whoever imports has not connected with it yet, so it does not belong
        // in their recents.
        bookmark.lastUsed = QDateTime();
        const QUuid id = m_bookmarks->put(bookmark);

        const QString secret = entry.value(QStringLiteral("secret")).toString();
        if (!secret.isEmpty())
            m_keychain->store(id, tr("omaport: %1").arg(bookmark.displayName()), secret);
        ++imported;
    }

    if (imported == 0) {
        emit importFinished(false, tr("Nothing in that export could be read as a bookmark."), 0);
        return;
    }
    emit importFinished(true, tr("Imported %n bookmark(s).", nullptr, imported), imported);
}

bool BookmarkExport::writePrivately(const QString &path, const QByteArray &bytes,
                                    QString *error) {
    QSaveFile file(path);
    // Atomic: QSaveFile writes a sibling and renames, so an interrupted write
    // leaves whatever was there before rather than a truncated export.
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = tr("%1 could not be written (%2).").arg(path, file.errorString());
        return false;
    }
    // The file holds passwords. It is nobody's business but its owner's, and
    // the permissions are set on the temp file before the rename, so there is
    // no instant where the finished file is world-readable.
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (error)
            *error = tr("%1 could not be written (%2).").arg(path, file.errorString());
        return false;
    }
    return true;
}

void BookmarkExport::setBusy(bool busy) {
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}
