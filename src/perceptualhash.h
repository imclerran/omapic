// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QImage>
#include <QString>

#include "fingerprint.h"

// Computing perceptual fingerprints from pixels: the DCT pHash of an image,
// the six-window set the library stores per photo, and decoding a library
// file into something worth hashing. Needs Qt Gui; the arithmetic over stored
// fingerprints is in fingerprint.h so the core library stays GUI-free.
namespace perceptualhash {

// The short side an input must have for the hash to be stable: a thumbnail
// below this is passed over for a fresh scaled decode.
constexpr int kMinSourcePx = 128;

// pHash: luminance, smooth-scaled to 32x32, 2-D DCT, the 8x8 low-frequency
// block with its DC term dropped, each bit set when its coefficient is above
// the block's median. The image must already have its EXIF orientation
// applied. Returns 0 for a null image.
quint64 hash(const QImage &oriented);

// The six fingerprints of fingerprint::Set, in order, from one decoded image:
// full frame, horizontal mirror, center square, center 4:5 and 16:9 windows
// (in the image's own orientation), an 85 % centered inset. Null image -> an
// empty set.
fingerprint::Set hashSet(const QImage &oriented);

// Decode a library file for fingerprinting: the cached grid thumbnail when one
// exists with at least kMinSourcePx on the short side, else a scaled decode
// of the original (images) or an ffmpegthumbnailer frame (videos, which also
// seeds the grid's cache). Null when the file is missing or unreadable.
QImage decodeForFingerprint(const QString &path, bool isVideo, const QString &thumbCacheDir);

} // namespace perceptualhash
