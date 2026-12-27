#pragma once

#include <QObject>
#include <QUrl>

// The open and save dialogs, behind an interface so that tests can put a fake in its
// place.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    virtual void openScan() = 0;
    // Asks for a second scan to compare with the open one; what is picked
    // comes back through secondSelected, so it is never taken for the first.
    virtual void openSecondScan() = 0;
    // Asks where to save a picture of the slice, offering this name and folder.
    virtual void saveImage(const QUrl &suggestedUrl) = 0;

signals:
    void openSelected(const QUrl &url);
    void secondSelected(const QUrl &url);
    void saveSelected(const QUrl &url);
    void saveCancelled();
    void failed(const QString &message);
};
