// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>

// The on-disk thumbnail cache the grid's image provider fills and the
// fingerprint pass reads: where it lives and how a file's entry is named.
// Shared so the two never disagree on a key. Core library (no GUI).
namespace thumbcache {

// Generated thumbnail boxes (longest edge, physical px), smallest first. The
// provider snaps every request up to one of these; see thumbnailprovider.cpp.
constexpr int kLadder[] = {384, 768, 1024};
constexpr int kMaxBox = 1024;

// The smallest ladder box at or above px, or kMaxBox.
int snapToLadder(int px);

// ~/.cache/omapic/thumbnails, created if missing.
QString defaultDir();

// The cache file for `path` at `box`, keyed on path + mtime + box so edited
// files regenerate and each size gets its own entry.
QString entryPath(const QString &cacheDir, const QString &path, qint64 mtimeSecs, int box);

} // namespace thumbcache
