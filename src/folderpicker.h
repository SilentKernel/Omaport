#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

// The xdg-desktop-portal folder chooser, for "Download to…".
//
// A portal rather than QFileDialog because Omaport is expected to run
// sandboxed one day and because the portal is what gives an Omarchy user the
// file manager they actually configured. It is a runtime dependency we do not
// control, so an absent portal is a state — `failed` with a message — rather
// than a crash.
//
// Trimmed from ../omacut/src/portalfilepicker.cpp: same handle-token
// prediction, same fallback for portals that hand back a different request
// path, without the filters and choices a video export needed.
class FolderPicker : public QObject {
    Q_OBJECT

public:
    explicit FolderPicker(QObject *parent = nullptr);

    // Opens the chooser. `startIn` is a hint, not a guarantee — the portal is
    // free to ignore it. A second call while one is open is a no-op.
    Q_INVOKABLE void chooseFolder(const QString &title, const QString &startIn = QString());
    bool isBusy() const { return m_pending; }

signals:
    // An absolute local directory. Never emitted when the user cancels.
    void folderChosen(const QString &path);
    // The user closed the chooser without picking. Distinct from failed(): one
    // is a decision, the other is a broken desktop.
    void cancelled();
    void failed(const QString &message);

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    bool connectToRequestPath(const QString &path);
    void clearPending();

    QString m_pendingPath;
    bool m_pending = false;
};
