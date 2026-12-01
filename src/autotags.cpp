// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "autotags.h"

#include <algorithm>

namespace autotags {

namespace {

const QString kStoredPrefix = QStringLiteral("_auto:");

} // namespace

const QVector<Kind> &all()
{
    static const QVector<Kind> kinds{Kind::Photo, Kind::Video, Kind::Portrait, Kind::Landscape, Kind::Square};
    return kinds;
}

QString displayName(Kind kind)
{
    switch (kind) {
    case Kind::Photo:
        return QStringLiteral("photo");
    case Kind::Video:
        return QStringLiteral("video");
    case Kind::Portrait:
        return QStringLiteral("portrait");
    case Kind::Landscape:
        return QStringLiteral("landscape");
    case Kind::Square:
        return QStringLiteral("square");
    }
    return QString();
}

QString storedName(Kind kind)
{
    return kStoredPrefix + displayName(kind);
}

bool isStoredName(const QString &name)
{
    return name.startsWith(kStoredPrefix);
}

QString displayFromStored(const QString &name)
{
    return isStoredName(name) ? name.mid(kStoredPrefix.size()) : name;
}

bool kindFromDisplayName(const QString &folded, Kind &out)
{
    for (const Kind kind : all()) {
        if (displayName(kind).compare(folded, Qt::CaseInsensitive) == 0) {
            out = kind;
            return true;
        }
    }
    return false;
}

QVector<Kind> classify(bool isVideo, int width, int height)
{
    QVector<Kind> tags{isVideo ? Kind::Video : Kind::Photo};
    if (width <= 0 || height <= 0)
        return tags;

    // Square when the sides differ by no more than the tolerance share of the
    // longer side; otherwise the longer side picks the orientation.
    const int longer = std::max(width, height);
    const int shorter = std::min(width, height);
    if (longer - shorter <= kSquareTolerance * longer)
        tags.append(Kind::Square);
    else
        tags.append(width > height ? Kind::Landscape : Kind::Portrait);
    return tags;
}

QString orientationName(const QStringList &autoNames)
{
    for (const Kind kind : {Kind::Portrait, Kind::Landscape, Kind::Square}) {
        const QString name = displayName(kind);
        if (autoNames.contains(name))
            return name;
    }
    return QString();
}

} // namespace autotags
