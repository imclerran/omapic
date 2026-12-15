// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QFileInfo>
#include <QList>
#include <QMetaType>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

#include "fingerprint.h"
#include "oql.h"

// True when `path` names a video file we treat as playable. Keep this list in
// sync with the scanner globs (libraryworker.cpp) and SlideshowView.qml.
inline bool isVideoPath(const QString &path)
{
    static const QSet<QString> kVideoSuffixes = {
        QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("webm"),
        QStringLiteral("mkv"), QStringLiteral("mov"), QStringLiteral("avi"),
    };
    // Extract the suffix directly instead of constructing a QFileInfo per call —
    // this runs for every photo on load. A dot at or before the last '/' (or
    // none) means no extension, matching QFileInfo::suffix for dotfiles.
    const int dot = path.lastIndexOf(QLatin1Char('.'));
    if (dot <= path.lastIndexOf(QLatin1Char('/')) + 1)
        return false;
    return kVideoSuffixes.contains(path.mid(dot + 1).toLower());
}

struct Photo {
    int id = -1;
    QString path;
    QString fileName;
    bool isVideo = false;
    // Capture time in Unix seconds: EXIF date taken when available, else the file
    // mtime. 0 when unknown (not yet backfilled). Drives the timeline grouping.
    qint64 takenAt = 0;
    // True when this is a non-representative duplicate: another active photo with
    // the same content hash was added earlier. Hidden only in the ungrouped view
    // (timeline and folder views show every copy). See Database::loadPhotos.
    bool isDuplicate = false;
    // True when this photo carries the hidden Favorites tag. Drives the thumbnail
    // star; favorites are a reserved album (see AlbumInfo / Database album APIs).
    bool favorite = false;
    // Every tag id on the photo, including the hidden album/favorites tags (the
    // album filter and the star need them); tagNames carries only the user-visible
    // (non-system) names, so album membership never shows as a chip or tag badge.
    // The automatic tags (photo/video, orientation) are in tagIds too; their
    // display names go to autoTagNames (in autotags::all() order), never tagNames.
    QSet<int> tagIds;
    QStringList tagNames;
    QStringList autoTagNames;
    // The perceptual fingerprint set behind OQL's like: (schema v19). Empty
    // until the worker's fingerprint pass reaches the photo, or when its file
    // was unreadable; either way the photo matches no like: term.
    fingerprint::Set fingerprints;
    // Accent-/case-folded concatenation of the file name and tag names, built by
    // PhotoModel for the gallery search so filtering doesn't re-fold every row on
    // every keystroke. Not populated by the database layer.
    QString searchFold;

    // Every field the gallery/model reads, so PhotoModel::setPhotos can detect a
    // reload that wouldn't change anything on screen and skip the model reset.
    // searchFold is intentionally excluded: it's derived from fileName + tagNames
    // (already compared) and isn't populated on the incoming database rows, so
    // comparing it would always differ and defeat the guard.
    bool operator==(const Photo &o) const
    {
        return id == o.id && path == o.path && fileName == o.fileName
            && isVideo == o.isVideo && takenAt == o.takenAt
            && isDuplicate == o.isDuplicate && favorite == o.favorite
            && tagIds == o.tagIds && tagNames == o.tagNames
            && autoTagNames == o.autoTagNames && fingerprints == o.fingerprints;
    }
    bool operator!=(const Photo &o) const { return !(*this == o); }
};

struct TagInfo {
    int id = -1;
    QString name;
    int count = 0;
    // The category this tag belongs to, if any (-1 / empty when uncategorized).
    // colorSlot indexes the category palette (see OmarchyTheme::categoryPalette).
    int categoryId = -1;
    QString categoryName;
    int colorSlot = -1;
    // An app-assigned automatic tag (see autotags.h): visible but read-only. name
    // is then the display name, categoryName empty and colorSlot -1.
    bool automatic = false;
};

// A user-defined grouping of tags (place, event, artist, ...). Tags inherit the
// category's palette slot for color coding in the chips.
struct CategoryInfo {
    int id = -1;
    QString name;
    int colorSlot = 0;
    int tagCount = 0; // tags assigned to this category
};

// A tag implication: every photo carrying the antecedent tag also gets the
// consequent tag ("if this tag, then that tag"). Carries both tags' names and
// palette slots so the manager can render them as color-coded chips.
struct ImplicationInfo {
    int antecedentId = -1;
    QString antecedentName;
    int antecedentColorSlot = -1;
    QString antecedentCategoryName;
    int consequentId = -1;
    QString consequentName;
    int consequentColorSlot = -1;
    QString consequentCategoryName; // empty when uncategorized
};

// A tag alias: an alternate name that resolves to a canonical tag. Aliases never
// appear as tags themselves (not in the sidebar, counts, chips, smart albums,
// implications, or sidecar export) — they only redirect a typed or imported name
// to the canonical tag. tagName/colorSlot describe the canonical tag, for
// grouping and coloring the alias list in the manager.
struct AliasInfo {
    QString aliasName;
    int tagId = -1;
    QString tagName;
    QString categoryName; // canonical tag's category, for the autocomplete row
    int colorSlot = -1;
};

// An album: a tag in the reserved (hidden) "Albums" category. Favorites is the
// one album with favorite == true, always sorted first.
struct AlbumInfo {
    int id = -1;
    QString name;
    bool favorite = false;
};

// A smart album: a saved OQL query (see oql.h) that auto-populates in the
// Albums view. Unlike a regular album it has no stored membership — a photo
// belongs iff its tags currently match the query. `query` is the stored,
// unexpanded tree (an album:<smart album> term is a reference node, expanded at
// evaluation time); `tagIds` is the denormalized index of every tag id the
// query mentions, kept in smart_album_tags so tag merges and deletions can find
// the albums they affect.
struct SmartAlbumInfo {
    int id = -1;
    QString name;
    oql::Node query;
    QList<int> tagIds;
};

// What one tag application changed, so it can be undone exactly. Applying a
// tag by content links it onto every live copy of the photo's hash, archives it
// in content_tags, and materializes the tag's implication closure the same way
// — but only rows that weren't already there count as "added". Reverting removes
// precisely those rows, so an implied tag that was already present (put there by
// another tag, or by hand) survives the undo. Produced by
// Database::applyTagRecorded, consumed by Database::revertTagApply.
struct TagApplyRecord {
    int photoId = -1;
    int tagId = -1;   // the tag that was applied (alias-resolved)
    QString hash;     // the photo's content hash ("" when not yet hashed)
    QList<QPair<int, int>> photoLinks; // (photo_id, tag_id) rows inserted into photo_tags
    QList<int> contentLinks;           // tag_ids inserted into content_tags for `hash`
    bool changedAnything() const { return !photoLinks.isEmpty() || !contentLinks.isEmpty(); }
};

// The columns needed to put a deleted photo row back (triage's trash undo):
// insertPhoto() recreates it under a new id and the content archive reattaches
// its tags by hash. Captured by Database::photoRow before the delete.
struct PhotoRowSnapshot {
    int id = -1;
    QString path;
    QString hash;
    qint64 takenAt = 0;
    qint64 mtime = 0;
    qint64 size = 0;
    int width = -1;  // display size; -1 = column NULL (not yet read)
    int height = -1;
    // The fingerprint columns as stored: hasPhash false = both NULL (pending);
    // phash 0 with an empty phashSet = the file was unreadable.
    bool hasPhash = false;
    quint64 phash = 0;
    QByteArray phashSet;
};

// One photo carrying a tag, as a candidate for that tag's sample thumbnails
// (see Database::tagSampleCandidates / pickTagSamples). tagIds holds its
// user-visible tags other than the sampled tag itself, which every candidate
// shares and so says nothing about how the photos differ.
struct TagSampleCandidate {
    int id = -1;
    QString path;
    QString hash;       // content hash ("" when not yet hashed), to drop duplicate copies
    qint64 takenAt = 0; // capture time, 0 = unknown
    bool favorite = false;
    QSet<int> tagIds;
};

struct FolderInfo {
    int id = -1;
    QString path;
    int count = 0;        // photos currently in the library under this folder
    bool enabled = true;  // whether its photos are shown in the gallery
};

// Minimal row view used by the rescan reconciliation (id, path, content hash),
// plus the file stats and sidecar sync marker rescan needs to detect in-place
// edits and externally-changed sidecars. mtime/size/sidecarWrittenAt are -1 when
// the stored column is NULL (e.g. a row from before schema v10).
struct PhotoRef {
    int id = -1;
    QString path;
    QString hash;
    qint64 mtime = -1;
    qint64 size = -1;
    qint64 sidecarWrittenAt = -1;
};

// Passed across the worker↔GUI thread boundary by the async tag-sidebar refresh.
Q_DECLARE_METATYPE(TagInfo)
