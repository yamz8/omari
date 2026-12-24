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
            // How far into its window the value is; a scan stored with its
            // lowest value white is turned over, as renderSlice does.
            const double along = (double(value) - low) / width;
            const double t = top.inverted ? 1 - along : along;
            // Where the second has no value (outside what it covers) the
            // first shows as it is, in either way of showing; in colour, so
            // does the second's low end.
            if (std::isnan(value) || (colored && !(t > 0))) {
                line[column] = qRgb(g, g, g);
                continue;
            }
            if (colored) {
                const QRgb c = hot(std::min(t, 1.0));
                line[column] = qRgb(mix(g, qRed(c), strength), mix(g, qGreen(c), strength), mix(g, qBlue(c), strength));
            } else {
                // The same gray renderSlice would give the second alone.
                const double shown = std::clamp((value - low) * scale, 0.0, 255.0);
                const int second = int(top.inverted ? 255.0 - shown : shown);
                const int v = mix(g, second, strength);
                line[column] = qRgb(v, v, v);
            }
        }
    }
    return out;
}

}
