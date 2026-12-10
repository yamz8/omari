#pragma once

#include <QByteArray>

// Decodes one lossless JPEG image (process 14, the kind most compressed MRI
// is stored in) of a single component. ffmpeg's decoder gets 16-bit ones
// wrong, so this is Omari's own. Returns the samples as they were stored,
// one byte each for up to 8 bits and two, little endian, above that; empty
// when the bytes aren't such an image. `precision` gets the bits a sample has.
QByteArray decodeLosslessJpeg(const QByteArray &frame, qint64 pixels, int *precision);
