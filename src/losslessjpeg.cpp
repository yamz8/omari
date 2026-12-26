#include "losslessjpeg.h"

#include <QtEndian>

#include <array>
#include <vector>

namespace {

struct Huffman {
    bool defined = false;
    // For each code length: the smallest and largest code, and where its
    // symbols start in `symbols`.
    std::array<int, 18> minCode{}, maxCode{}, firstSymbol{};
    std::vector<uchar> symbols;
};

class Bits {
public:
    Bits(const uchar *data, qsizetype size) : d(data), n(size) {}

    // The next bit, or -1 at the end of the data or at a marker.
    int bit() {
        if (m_left == 0) {
            if (m_at >= n)
                return -1;
            uchar byte = d[m_at++];
            if (byte == 0xff) {
                // 0xff is followed by a stuffed zero inside the data;
                // anything else there is a marker, which ends this run.
                if (m_at >= n || d[m_at] != 0x00) {
                    --m_at;
                    return -1;
                }
                ++m_at;
            }
            m_byte = byte;
            m_left = 8;
        }
        return (m_byte >> --m_left) & 1;
    }

    int bits(int count) {
        int value = 0;
        for (int i = 0; i < count; ++i) {
            const int b = bit();
            if (b < 0)
                return -1;
            value = (value << 1) | b;
        }
        return value;
    }

    // Steps over a restart marker, dropping the bits left before it.
    bool restart() {
        m_left = 0;
        if (m_at + 1 < n && d[m_at] == 0xff && d[m_at + 1] >= 0xd0 && d[m_at + 1] <= 0xd7) {
            m_at += 2;
            return true;
        }
        return false;
    }

private:
    const uchar *d;
    qsizetype n;
    qsizetype m_at = 0;
    int m_byte = 0;
    int m_left = 0;
};

int symbol(Bits &bits, const Huffman &table) {
    int code = 0;
    for (int length = 1; length <= 16; ++length) {
        const int b = bits.bit();
        if (b < 0)
            return -1;
        code = (code << 1) | b;
        if (table.maxCode[length] >= 0 && code <= table.maxCode[length]) {
            const size_t index = table.firstSymbol[length] + code - table.minCode[length];
            return index < table.symbols.size() ? table.symbols[index] : -1;
        }
    }
    return -1;
}

}

QByteArray decodeLosslessJpeg(const QByteArray &frame, qint64 pixels, int *precision) {
    const auto *b = reinterpret_cast<const uchar *>(frame.constData());
    const qsizetype n = frame.size();
    if (n < 4 || b[0] != 0xff || b[1] != 0xd8)
        return {};

    Huffman tables[4];
    int bitsPerSample = 0, width = 0, height = 0, restartEvery = 0;
    int predictor = 1, transform = 0, tableIndex = 0;
    qsizetype data = -1;
    for (qsizetype at = 2; at + 4 <= n && data < 0;) {
        if (b[at] != 0xff)
            return {};
        const int marker = b[at + 1];
        const qsizetype length = (b[at + 2] << 8) | b[at + 3];
        const qsizetype body = at + 4, end = at + 2 + length;
        if (end > n)
            return {};
        if (marker == 0xc3) {
            // Start of a lossless frame: depth, size, and one component.
            if (length < 11 || b[body + 5] != 1)
                return {};
            bitsPerSample = b[body];
            height = (b[body + 1] << 8) | b[body + 2];
            width = (b[body + 3] << 8) | b[body + 4];
        } else if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            return {};
        } else if (marker == 0xc4) {
            for (qsizetype p = body; p + 17 <= end;) {
                Huffman &table = tables[b[p] & 3];
                int code = 0, count = 0;
                for (int l = 1; l <= 16; ++l) {
                    const int codes = b[p + l];
                    table.firstSymbol[l] = count;
                    table.minCode[l] = code;
                    table.maxCode[l] = codes ? code + codes - 1 : -1;
                    code = (code + codes) << 1;
                    count += codes;
                }
                if (p + 17 + count > end)
                    return {};
                table.symbols.assign(b + p + 17, b + p + 17 + count);
                table.defined = true;
                p += 17 + count;
            }
        } else if (marker == 0xdd) {
            if (length < 4)
                return {};
            restartEvery = (b[body] << 8) | b[body + 1];
        } else if (marker == 0xda) {
            if (length < 8 || b[body] != 1)
                return {};
            tableIndex = (b[body + 2] >> 4) & 3;
            predictor = b[body + 3];
            transform = b[body + 5] & 0x0f;
            data = end;
        }
        at = end;
    }
    if (data < 0 || bitsPerSample < 2 || bitsPerSample > 16 || qint64(width) * height != pixels
        || !tables[tableIndex].defined || predictor < 1 || predictor > 7 || transform >= bitsPerSample)
        return {};

    std::vector<quint16> out(pixels);
    Bits bits(b + data, n - data);
    const Huffman &table = tables[tableIndex];
    const int start = 1 << (bitsPerSample - transform - 1);
    // The first line of the image, and of each restart interval, is
    // predicted from the left only, starting from the middle of the range.
    int lineOfInterval = 0;
    qint64 sinceRestart = 0;
    for (int y = 0; y < height; ++y, ++lineOfInterval) {
        for (int x = 0; x < width; ++x, ++sinceRestart) {
            if (restartEvery > 0 && sinceRestart == restartEvery) {
                if (!bits.restart())
                    return {};
                sinceRestart = 0;
                lineOfInterval = 0;
            }
            const int size = symbol(bits, table);
            if (size < 0 || size > 16)
                return {};
            int difference = 0;
            if (size == 16) {
                difference = 32768;
            } else if (size > 0) {
                difference = bits.bits(size);
                if (difference < 0)
                    return {};
                if (difference < (1 << (size - 1)))
                    difference -= (1 << size) - 1;
            }
            const qint64 i = qint64(y) * width + x;
            int predicted;
            if (lineOfInterval == 0) {
                predicted = (x == 0 || sinceRestart == 0) ? start : out[i - 1];
            } else if (x == 0) {
                predicted = out[i - width];
            } else {
                const int a = out[i - 1], above = out[i - width], c = out[i - width - 1];
                switch (predictor) {
                case 1: predicted = a; break;
                case 2: predicted = above; break;
                case 3: predicted = c; break;
                case 4: predicted = a + above - c; break;
                case 5: predicted = a + ((above - c) >> 1); break;
                case 6: predicted = above + ((a - c) >> 1); break;
                default: predicted = (a + above) >> 1; break;
                }
            }
            out[i] = quint16(predicted + difference);
        }
    }

    *precision = bitsPerSample;
    const int bytes = bitsPerSample <= 8 ? 1 : 2;
    QByteArray samples(pixels * bytes, '\0');
    for (qint64 i = 0; i < pixels; ++i) {
        const quint16 value = quint16(out[i] << transform);
        if (bytes == 1)
            samples[i] = char(value);
        else
            qToLittleEndian(value, samples.data() + i * 2);
    }
    return samples;
}
