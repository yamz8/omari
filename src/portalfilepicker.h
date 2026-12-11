#pragma once

#include <QVariantMap>

#include "filepicker.h"

class QDBusPendingCallWatcher;

// The xdg-desktop-portal file chooser, adapted from Omacut's
// src/portalfilepicker.{h,cpp} (https://github.com/omacom/omacut).
class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void openScan() override;
    void openSecondScan() override;
    void saveImage(const QUrl &suggestedUrl) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    // What a request is for, so that its answer goes where it was asked from.
    enum Purpose { Opening, OpeningSecond, Saving };
    void requestFile(const QString &method, const QString &title, QVariantMap options, Purpose purpose);
    void openFile(const QString &title, Purpose purpose);
    bool connectToRequestPath(const QString &path);
    void clearPending();
    // Best-effort Close of the pending portal request, if there is one.
    void closePendingRequest();

    QString m_pendingPath;
    bool m_pending = false;
    Purpose m_purpose = Opening;
    // Bumped per request, so a late reply for a replaced request is ignored.
    int m_pendingGeneration = 0;
    QDBusPendingCallWatcher *m_pendingWatcher = nullptr;
};
