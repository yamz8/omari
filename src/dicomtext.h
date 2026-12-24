#pragma once

#include <QByteArray>
#include <QString>

// The text of a DICOM element in the character sets the file names in its
// SpecificCharacterSet (0008,0005), as raw bytes: a set for the whole text,
// or several that escape sequences inside the text switch between, as
// Japanese and Korean files do. Without one, DICOM means ASCII, but files in
// the wild often carry UTF-8 or Latin-1 regardless, so those are tried.
QString decodeDicomText(const QByteArray &raw, const QByteArray &charset);
