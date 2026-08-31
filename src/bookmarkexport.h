#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVector>

#include "bookmarks.h"

class Keychain;

// Moving bookmarks between machines: a chosen few, or all of them, sealed into
// one password-protected file together with their saved passwords, and read
// back again.
//
// A plain copy of bookmarks.json would arrive password-less, because the
// passwords are not in it — they are in the Secret Service. So an export has to
// go and fetch them, which is what makes this asynchronous: `Keychain::lookup()`
// answers on a signal, and the file cannot be written until every answer is in.
//
// The file itself is vault::seal()'s envelope. The password never reaches argv,
// a temp file or a log; the export is written 0600 and atomically, so a crash
// mid-write leaves the previous file rather than half of a new one.
class BookmarkExport : public QObject {
    Q_OBJECT
    // True while an export or an import is in flight. The dialog binds its
    // buttons to this rather than tracking the state itself.
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)

public:
    BookmarkExport(BookmarkModel *bookmarks, Keychain *keychain, QObject *parent = nullptr);

    bool isBusy() const { return m_busy; }

    // The chosen bookmarks — one, two, or every id in the model — into `path`.
    // Ids cross as strings because QML has no QUuid; `path` may be a plain path
    // or the file:// URL a FileDialog hands over.
    //
    // Exactly one of exportFinished() follows, always asynchronously.
    Q_INVOKABLE void exportBookmarks(const QStringList &ids, const QString &path,
                                     const QString &password);

    // Reads a file this wrote and adds what is in it. Every imported bookmark
    // gets a **fresh id**: an import adds, it never overwrites, so importing the
    // same file twice gives you two copies rather than silently replacing a
    // bookmark you had edited since.
    Q_INVOKABLE void importFile(const QString &path, const QString &password);

    // A plain path out of whatever a file chooser handed over.
    static QString localPathOf(const QString &pathOrUrl);

signals:
    void busyChanged();
    // `count` is how many bookmarks reached the file, `message` says what went
    // wrong when `ok` is false.
    void exportFinished(bool ok, const QString &message, int count);
    void importFinished(bool ok, const QString &message, int count);

private:
    void finishExport();
    void failExport(const QString &message);
    void setBusy(bool busy);
    // Writes `bytes` to `path` through a temp file in the same directory, at
    // mode 0600 — the file holds passwords, so it is never world-readable, not
    // even for the instant between create and chmod.
    static bool writePrivately(const QString &path, const QByteArray &bytes, QString *error);

    BookmarkModel *m_bookmarks = nullptr;
    Keychain *m_keychain = nullptr;
    bool m_busy = false;

    // The export in flight: what to write, where, under what password, and
    // which keyring answers are still outstanding.
    QVector<Bookmark> m_queued;
    QHash<QUuid, QString> m_secrets;
    QSet<QUuid> m_awaiting;
    QString m_path;
    QString m_password;
};
