#pragma once

#include <QColor>
#include <QImage>
#include <QStringList>
#include <QVariantList>

// A slice as a picture to show someone: large enough for its labels to read,
// with the measurements made on it and the sides of the patient, drawn as
// the window draws them. Text needs a QGuiApplication, on any platform.
struct Picture {
    // The slice, one pixel per voxel, and its width over its height as it
    // lies in the patient.
    QImage slice;
    double aspect = 1;
    // As SliceItem takes them, each with its label.
    QVariantList annotations;
    QColor color;
    double labelRadius = 0;
    // The side at the left, right, top and bottom, each empty when unknown.
    QStringList edges;
};

QImage drawPicture(const Picture &picture);
