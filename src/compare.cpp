// Shows one scan over another. Both are on the same grid by now: the second
// was resampled onto the first, so a pixel of a slice is the same place in
// the patient in each.

#include "volume.h"

#include <algorithm>
#include <cmath>

namespace {

// Black through red and yellow to white as `t` goes from 0 to 1, each
// channel rising in turn, so brighter always reads as more.
QRgb hot(double t) {
    auto channel = [&](double from) { return qRound(std::clamp(3 * t - from, 0.0, 1.0) * 255); };
    return qRgb(channel(0), channel(1), channel(2));
}

int mix(int a, int b, double weight) {
    return qRound(a + (b - a) * weight);
}

}

namespace scan {

QImage overlay(const QImage &base, const Volume &top, int plane, int slice, double level, double width, double opacity,
               bool colored) {
    const QImage gray = base.convertToFormat(QImage::Format_Grayscale8);
    QImage out(gray.size(), QImage::Format_RGB32);
    const double strength = std::clamp(opacity, 0.0, 1.0);
    const double low = level - width / 2;
    const double scale = 255.0 / width;
    for (int row = 0; row < out.height(); ++row) {
        const uchar *under = gray.constScanLine(row);
        auto *line = reinterpret_cast<QRgb *>(out.scanLine(row));
        for (int column = 0; column < out.width(); ++column) {
            // Laid out as renderSlice lays a slice out: the head at the top
            // of a coronal or sagittal one.
            const float value = plane == 0   ? top.at(column, row, slice)
                                : plane == 1 ? top.at(column, slice, top.nz - 1 - row)
                                             : top.at(slice, column, top.nz - 1 - row);
            const int g = under[column];
            // Written so that a value that isn't a number fails it too, and
            // lets the first scan show through.
            if (colored && !(value > low)) {
                line[column] = qRgb(g, g, g);
                continue;
            }
            if (colored) {
                const QRgb c = hot(std::isfinite(value) ? (value - low) / width : 1.0);
                line[column] = qRgb(mix(g, qRed(c), strength), mix(g, qGreen(c), strength), mix(g, qBlue(c), strength));
            } else {
                // The same gray renderSlice would give the second alone.
                const int second = std::isfinite(value) ? int(std::clamp((value - low) * scale, 0.0, 255.0)) : 0;
                const int v = mix(g, second, strength);
                line[column] = qRgb(v, v, v);
            }
        }
    }
    return out;
}

}
