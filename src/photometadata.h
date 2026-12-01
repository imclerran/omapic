// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QList>
#include <QPair>
#include <QSize>
#include <QString>
#include <QStringList>

// Basic, display-ready metadata for the details pane: image dimensions, file
// size, and a few EXIF fields. Every field is a formatted string, left empty
// when unavailable (missing tag, a video, an unreadable file), so the pane can
// simply hide the empty rows. Reads straight from the file on disk, so call it
// off the UI hot path (it's used only for the single-selection details).
struct PhotoMetadata {
    QString dimensions; // e.g. "4032 × 3024"
    QString size;       // e.g. "3.8 MB"
    QString taken;      // capture time (EXIF for images, creation_time for videos)
    QString camera;     // EXIF make + model, e.g. "FUJIFILM X-T30"
    QString duration;   // videos only, e.g. "2:34"
    QString modified;   // file mtime, e.g. "2026-05-12 14:22"
};

PhotoMetadata readPhotoMetadata(const QString &path, bool isVideo);

// The photo's capture time in Unix seconds, for grouping in the timeline view:
// EXIF DateTimeOriginal, then the generic DateTime tag, then the file's mtime.
// Videos and EXIF-less images fall back to mtime. Returns 0 only when the file
// can't be stat'd at all. Reads straight from disk; call it off the UI thread.
qint64 capturedAtEpoch(const QString &path, bool isVideo);

// Metadata read in a single exiv2 pass on import: the capture time plus the
// file's embedded keyword tags (XMP dc:subject / lr:hierarchicalSubject and
// IPTC Keywords). Sharing one open with the date read keeps import cheap.
// `categorized` entries are {category, tag}; `flat` are uncategorised keywords.
struct ImportMetadata {
    qint64 takenAt = 0;
    QStringList flat;
    QList<QPair<QString, QString>> categorized;
    int width = 0;  // display size (after orientation/rotation); 0 = unknown
    int height = 0;
};

ImportMetadata readImportMetadata(const QString &path, bool isVideo);

// The display size after EXIF orientation (images) or stream rotation (videos).
// Invalid QSize when unreadable or ffprobe is unavailable.
QSize readDisplaySize(const QString &path, bool isVideo);
