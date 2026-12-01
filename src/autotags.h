// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// App-assigned "automatic" tags: every photo or video gets a media-type tag
// (photo/video) and, when its size is known, an orientation tag
// (portrait/landscape/square). They are stored with a reserved "_auto:" prefix
// so they can be told apart from user tags and kept out of the user's tag
// vocabulary.
//
// This header is part of the core library (no GUI/QML/database dependency).
namespace autotags {

enum class Kind { Photo, Video, Portrait, Landscape, Square };

// Two sides count as square when the shorter is within this fraction of the
// longer (0.03: a 1000x970 image is square, 1000x969 is landscape).
constexpr double kSquareTolerance = 0.03;

// Every kind, in the declaration order above.
const QVector<Kind> &all();

// The user-facing name, e.g. "photo", "portrait".
QString displayName(Kind kind);

// The name stored in the tag table, e.g. "_auto:photo", "_auto:portrait".
QString storedName(Kind kind);

// True when a stored tag name carries the "_auto:" prefix.
bool isStoredName(const QString &name);

// Strip the "_auto:" prefix from a stored name; other names are returned as-is.
QString displayFromStored(const QString &name);

// Match a display name (case-insensitively) against the kinds. Returns true and
// sets out on a match, false otherwise.
bool kindFromDisplayName(const QString &folded, Kind &out);

// The automatic tags for a media item. Display size width x height (0,0 =
// unknown). Always contains exactly one of Photo/Video; plus one orientation
// when both sides are > 0.
QVector<Kind> classify(bool isVideo, int width, int height);

// The orientation display name ("portrait", "landscape" or "square") present in
// autoNames, or an empty string when none is. autoNames are display names.
QString orientationName(const QStringList &autoNames);

} // namespace autotags
