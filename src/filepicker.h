#pragma once

#include <QObject>
#include <QUrl>

// The open dialog, behind an interface so that tests can put a fake in its
// place.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    virtual void openScan() = 0;

signals:
    void openSelected(const QUrl &url);
    void failed(const QString &message);
};
