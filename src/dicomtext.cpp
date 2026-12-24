#include "dicomtext.h"

#include <QList>
#include <QStringDecoder>

#include <algorithm>
#include <iterator>

namespace {

// How a run of bytes is read: `codec` as Qt names it, after `lead` is put
// before each character of `width` bytes. With `lift`, the bytes are written
// in seven bits and the codec wants the eighth set.
struct Set {
    const char *codec = nullptr;
    int width = 1;
    bool lift = false;
    const char *lead = "";
};

// The sets a file can name for its whole text, by the number both spellings
// share ("ISO_IR 144" and "ISO 2022 IR 144").
struct Named {
    int number;
    Set set;
};
const Named named[] = {
    {100, {"ISO-8859-1"}},  {101, {"ISO-8859-2"}},  {109, {"ISO-8859-3"}},  {110, {"ISO-8859-4"}},
    {144, {"ISO-8859-5"}},  {127, {"ISO-8859-6"}},  {126, {"ISO-8859-7"}},  {138, {"ISO-8859-8"}},
    {148, {"ISO-8859-9"}},  {203, {"ISO-8859-15"}}, {166, {"TIS-620"}},     {13, {"Shift_JIS"}},
    {149, {"EUC-KR", 2}},   {58, {"GB18030", 2}},   {192, {"UTF-8"}},
};

// The escape sequences that switch sets, after the escape itself. Those with
// `high` name what bytes with the eighth bit set mean from there on, the
// others what plain bytes do.
struct Escape {
    const char *bytes;
    bool high;
    Set set;
};
const Escape escapes[] = {
    {"(B", false, {}},
    {"(J", false, {}},
    {")I", true, {"EUC-JP", 1, false, "\x8e"}},
    {"$B", false, {"EUC-JP", 2, true}},
    {"$@", false, {"EUC-JP", 2, true}},
    {"$(D", false, {"EUC-JP", 2, true, "\x8f"}},
    {"$)C", true, {"EUC-KR", 2}},
    {"$)A", true, {"GB18030", 2}},
    {"-A", true, {"ISO-8859-1"}},
    {"-B", true, {"ISO-8859-2"}},
    {"-C", true, {"ISO-8859-3"}},
    {"-D", true, {"ISO-8859-4"}},
    {"-L", true, {"ISO-8859-5"}},
    {"-G", true, {"ISO-8859-6"}},
    {"-F", true, {"ISO-8859-7"}},
    {"-H", true, {"ISO-8859-8"}},
    {"-M", true, {"ISO-8859-9"}},
    {"-b", true, {"ISO-8859-15"}},
    {"-T", true, {"TIS-620"}},
};

// The text, or nothing at all when it isn't in that set.
QString decode(const char *codec, const QByteArray &bytes) {
    QStringDecoder decoder(codec);
    if (!decoder.isValid())
        return {};
    const QString text = decoder(bytes);
    return decoder.hasError() ? QString() : text;
}

// Without a set, or in one that doesn't fit what is there.
QString guess(const QByteArray &bytes) {
    const QString text = decode("UTF-8", bytes);
    return text.isNull() ? QString::fromLatin1(bytes) : text;
}

QString run(const QByteArray &bytes, const Set &set) {
    if (!set.codec)
        return guess(bytes);
    QByteArray ready;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if (i % set.width == 0)
            ready += set.lead;
        ready += set.lift ? char(uchar(bytes[i]) | 0x80) : bytes[i];
    }
    const QString text = decode(set.codec, ready);
    return text.isNull() ? guess(bytes) : text;
}

}

QString decodeDicomText(const QByteArray &raw, const QByteArray &charset) {
    // The first set named holds from the start; the others are only switched
    // to by escapes, which say themselves what they switch to. Files that
    // leave the first empty and yet use another without an escape mean that.
    Set high;
    bool whole = false;
    for (const QByteArray &part : charset.split('\\')) {
        const QByteArray name = part.trimmed().toUpper().replace('_', ' ');
        if (name == "GB18030" || name == "GBK") {
            // Its second bytes may look like plain ones, so it is read whole.
            high = {"GB18030"};
            whole = true;
        } else {
            const int number = name.mid(name.lastIndexOf(' ') + 1).toInt();
            const auto *found = std::find_if(std::begin(named), std::end(named),
                                             [&](const Named &n) { return n.number == number; });
            if (found == std::end(named))
                continue;
            high = found->set;
            whole = number == 192;
        }
        break;
    }
    if (whole || !raw.contains('\x1b')) {
        // One set for all of it. Plain bytes are the same in every one.
        const QString text = high.codec ? decode(high.codec, raw) : QString();
        return (text.isNull() ? guess(raw) : text).trimmed();
    }

    QString out;
    Set low;
    QByteArray bytes;
    bool bytesHigh = false;
    auto flush = [&] {
        if (!bytes.isEmpty())
            out += run(bytes, bytesHigh ? high : low);
        bytes.clear();
    };
    for (qsizetype i = 0; i < raw.size();) {
        if (raw[i] == '\x1b') {
            const auto *found = std::find_if(std::begin(escapes), std::end(escapes),
                                             [&](const Escape &e) { return raw.mid(i + 1).startsWith(e.bytes); });
            flush();
            if (found == std::end(escapes)) {
                // An escape no one here knows: only its first byte is left
                // out, as nothing says how long it is.
                ++i;
                continue;
            }
            (found->high ? high : low) = found->set;
            i += 1 + qstrlen(found->bytes);
            continue;
        }
        const bool isHigh = uchar(raw[i]) >= 0x80;
        if (isHigh != bytesHigh)
            flush();
        bytesHigh = isHigh;
        bytes += raw[i++];
    }
    flush();
    return out.trimmed();
}
