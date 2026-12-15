// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "libraryworker.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QSize>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent>

#include "fingerprint.h"
#include "mediascan.h"
#include "perceptualhash.h"
#include "photo.h"
#include "photometadata.h"
#include "sidecar.h"
#include "thumbcache.h"

namespace {

// Collect every media file under `root` (mapped to its mtime/size), .nomedia-
// aware. Thin alias over the shared scanner so the library and the standalone
// viewer stay in step.
void collectImages(const QString &root, QHash<QString, mediascan::FileEntry> &out)
{
    mediascan::collect(root, out);
}

} // namespace

LibraryWorker::LibraryWorker(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_dbPath(dbPath)
{
}

void LibraryWorker::initialize()
{
    // Must run in the worker's own thread: QSqlDatabase connections belong to
    // the thread that created them.
    m_db.open(m_dbPath, QStringLiteral("omapic_worker"));
}

void LibraryWorker::loadFacetTags(const QString &folderScope, const QList<int> &selected,
                                  bool matchAll, const QList<int> &scopeIds, bool scoped)
{
    emit facetTagsReady(m_db.facetTags(folderScope, selected, matchAll, scopeIds, scoped));
}

void LibraryWorker::runMigration()
{
    const QVector<QPair<int, QString>> todo = m_db.photosMissingHash();
    const int total = todo.size();

    if (total > 0) {
        emit progress(tr("Preparing library…"), 0, total);
        const int step = qMax(1, total / 100);
        int done = 0;
        for (const auto &pr : todo) {
            const QString hash = Database::hashFile(pr.second);
            if (!hash.isEmpty())
                m_db.setPhotoHash(pr.first, hash);
            ++done;
            if (done % step == 0 || done == total)
                emit progress(tr("Preparing library…"), done, total);
        }
    }

    // Seed the content-tag archive from whatever tags already exist (now that
    // the photos carrying them have hashes). Idempotent on later runs.
    m_db.backfillContentTags();

    // Backfill the capture time (timeline view) for rows that predate the
    // taken_at column — reads EXIF/mtime once per legacy photo, here on the
    // worker thread. Idempotent: only NULL rows are revisited.
    const QVector<QPair<int, QString>> takenTodo = m_db.photosMissingTakenAt();
    const int takenTotal = takenTodo.size();
    if (takenTotal > 0) {
        emit progress(tr("Preparing library…"), 0, takenTotal);
        const int takenStep = qMax(1, takenTotal / 100);
        int done = 0;
        for (const auto &pr : takenTodo) {
            m_db.setPhotoTakenAt(pr.first, capturedAtEpoch(pr.second, isVideoPath(pr.second)));
            ++done;
            if (done % takenStep == 0 || done == takenTotal)
                emit progress(tr("Preparing library…"), done, takenTotal);
        }
    }

    // Backfill the display size (and so the automatic tags) for rows that
    // predate the width/height columns. Idempotent: only NULL rows are revisited;
    // an unreadable file is stored as 0x0 and retried by rescan instead.
    const QVector<QPair<int, QString>> dimsTodo = m_db.photosMissingDimensions();
    const int dimsTotal = dimsTodo.size();
    if (dimsTotal > 0) {
        emit progress(tr("Preparing library…"), 0, dimsTotal);
        const int dimsStep = qMax(1, dimsTotal / 100);
        // Each row is several writes (tag relinks, then the size); batch them so
        // a large legacy library isn't one fsync per statement.
        constexpr int kDimsBatch = 200;
        int done = 0;
        m_db.beginTransaction();
        for (const auto &pr : dimsTodo) {
            const QSize sz = readDisplaySize(pr.second, isVideoPath(pr.second));
            m_db.setPhotoDimensions(pr.first, sz.isValid() ? sz.width() : 0,
                                    sz.isValid() ? sz.height() : 0);
            ++done;
            if (done % kDimsBatch == 0) {
                m_db.commitTransaction();
                m_db.beginTransaction();
            }
            if (done % dimsStep == 0 || done == dimsTotal)
                emit progress(tr("Preparing library…"), done, dimsTotal);
        }
        m_db.commitTransaction();
    }

    // Only the hash, capture-time and dimension backfills touch what the gallery
    // shows (duplicate collapse, timeline grouping, automatic tags).
    // backfillContentTags only seeds the hash-keyed archive, which no visible row
    // reads, so a steady-state launch where every backlog is empty changed nothing
    // and needs no model reload.
    emit migrationFinished(total > 0 || takenTotal > 0 || dimsTotal > 0);
}

void LibraryWorker::resampleHashes()
{
    // Re-fingerprint large files that still carry a whole-file hash with the
    // cheaper sampled scheme, carrying their archived tags forward. Sampling only
    // reads each file's head and tail, so this is fast even on a big video
    // library. Idempotent: once a file is "s1:", it's no longer a candidate. Runs
    // as a non-blocking background job (reported in the status bar).
    const QVector<QPair<int, QString>> todo = m_db.photosNeedingResample();
    bool changed = false;
    if (!todo.isEmpty()) {
        emit progress(tr("Optimizing media hashes…"), 0, todo.size());
        const int step = qMax(1, todo.size() / 100);
        int done = 0;
        for (const auto &pr : todo) {
            const QString newHash = Database::hashFile(pr.second);
            const QString oldHash = m_db.photoHash(pr.first);
            if (!newHash.isEmpty() && newHash != oldHash) {
                m_db.supersedeHash(oldHash, newHash); // carry archived tags forward
                m_db.setPhotoHash(pr.first, newHash);
                changed = true; // a hash changed → duplicate grouping may shift
            }
            ++done;
            if (done % step == 0 || done == todo.size())
                emit progress(tr("Optimizing media hashes…"), done, todo.size());
        }
    }
    emit resampleFinished(changed);
}

void LibraryWorker::fingerprintPass()
{
    const QVector<QPair<int, QString>> todo = m_db.photosMissingFingerprints();
    if (todo.isEmpty()) {
        emit fingerprintPassFinished(false);
        return;
    }
    const int total = todo.size();
    emit progress(tr("Fingerprinting photos…"), 0, total);

    // Decoding dominates, so it runs on every core (the thumbnail provider's
    // pattern) while this thread only writes. The cached grid thumbnail is read
    // in preference to the original when it is large enough. Results land in
    // one transaction per chunk, so a like: query mid-pass sees the photos done
    // so far and a crash costs at most one chunk.
    const QString cacheDir = thumbcache::defaultDir();
    QThreadPool pool;
    pool.setMaxThreadCount(qMax(1, QThread::idealThreadCount()));
    constexpr int kChunk = 64;
    int done = 0;
    for (int start = 0; start < total; start += kChunk) {
        const QVector<QPair<int, QString>> chunk = todo.mid(start, kChunk);
        const QVector<QPair<int, fingerprint::Set>> results = QtConcurrent::blockingMapped(
            &pool, chunk, [cacheDir](const QPair<int, QString> &pr) {
                const QImage img = perceptualhash::decodeForFingerprint(pr.second, isVideoPath(pr.second), cacheDir);
                return qMakePair(pr.first, img.isNull() ? fingerprint::Set() : perceptualhash::hashSet(img));
            });
        m_db.beginTransaction();
        for (const auto &r : results)
            m_db.setPhotoFingerprints(r.first, r.second); // an empty set stores the unreadable sentinel
        m_db.commitTransaction();
        done += chunk.size();
        emit progress(tr("Fingerprinting photos…"), done, total);
    }
    emit fingerprintPassFinished(true);
}

void LibraryWorker::importDirectory(const QString &root)
{
    if (root.isEmpty()) {
        emit importFinished(root);
        return;
    }

    QHash<QString, mediascan::FileEntry> files;
    collectImages(root, files);

    const int total = files.size();
    emit progress(tr("Importing folder…"), 0, total);
    const int step = qMax(1, total / 100);
    int done = 0;

    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        const QString &file = it.key();
        const mediascan::FileEntry &fe = it.value();
        const QString hash = Database::hashFile(file);
        const ImportMetadata meta = readImportMetadata(file, isVideoPath(file));
        const int id = m_db.insertPhoto(file, hash, meta.takenAt, fe.mtime, fe.size);
        if (id >= 0) {
            m_db.setPhotoDimensions(id, meta.width, meta.height); // and the automatic tags
            m_db.applyContentTags(id, hash); // reattach any archived tags for this content
            const qint64 sidecarMtime = applyImportedTags(id, file, hash, meta);
            if (sidecarMtime > 0)
                m_db.setSidecarWrittenAt(id, sidecarMtime);
        }

        ++done;
        if (done % step == 0 || done == total)
            emit progress(tr("Importing folder…"), done, total);
    }

    m_db.insertFolder(root);
    emit importFinished(root);
}

void LibraryWorker::rescan(int retentionDays)
{
    emit progress(tr("Scanning folders…"), 0, 0); // indeterminate during the walk

    const QVector<FolderInfo> folders = m_db.loadFolders();

    // What's on disk now (non-excluded images, with mtime/size) under every
    // registered folder.
    QHash<QString, mediascan::FileEntry> onDisk;
    for (const FolderInfo &f : folders)
        collectImages(f.path, onDisk);

    auto underAnyFolder = [&](const QString &p) -> bool {
        for (const FolderInfo &f : folders) {
            if (p == f.path || p.startsWith(f.path + QLatin1Char('/')))
                return true;
        }
        return false;
    };

    // Classify existing rows. A row under a registered folder whose file is no
    // longer part of the on-disk set is "missing" (moved, deleted, or newly
    // .nomedia-excluded). Rows still on disk are kept for the second pass below
    // (detecting in-place edits and externally-changed sidecars). Orphan rows
    // (under no folder) are left untouched.
    const QVector<PhotoRef> rows = m_db.allPhotoRefs();
    QSet<QString> knownPaths;
    QVector<int> missingIds;
    QHash<QString, QList<int>> missingByHash;
    QVector<PhotoRef> knownOnDisk;
    for (const PhotoRef &r : rows) {
        knownPaths.insert(r.path);
        if (!underAnyFolder(r.path))
            continue;
        if (onDisk.contains(r.path))
            knownOnDisk.append(r);
        else {
            missingIds.append(r.id);
            if (!r.hash.isEmpty())
                missingByHash[r.hash].append(r.id);
        }
    }

    // Files on disk we don't yet have a row for: new imports or move targets.
    QStringList newPaths;
    for (auto it = onDisk.constBegin(); it != onDisk.constEnd(); ++it) {
        if (!knownPaths.contains(it.key()))
            newPaths.append(it.key());
    }

    const int total = newPaths.size();
    emit progress(tr("Rescanning…"), 0, total);
    const int step = qMax(1, total / 100);
    int done = 0;

    // Track whether anything the gallery shows actually moved. A steady-state
    // launch (nothing added/moved/removed, no edits or external sidecars) makes
    // no displayable change, so the caller can skip the model reload that would
    // otherwise reset every delegate and blink the thumbnails. Pure bookkeeping —
    // recording file stats on pre-v10 rows, or pruning archived tags of
    // long-gone files — doesn't count.
    bool changed = false;

    QSet<int> relocated;
    for (const QString &p : newPaths) {
        const mediascan::FileEntry fe = onDisk.value(p);
        const QString hash = Database::hashFile(p);

        // A move: exactly one missing row has this content. Relocate it in place
        // so its id and live tags are preserved — no duplicate, no re-tagging.
        bool didRelocate = false;
        if (!hash.isEmpty()) {
            auto it = missingByHash.constFind(hash);
            if (it != missingByHash.constEnd()) {
                int candidate = -1;
                int availCount = 0;
                for (int id : it.value()) {
                    if (!relocated.contains(id)) {
                        candidate = id;
                        ++availCount;
                    }
                }
                if (availCount == 1) {
                    m_db.relocatePhoto(candidate, p, fe.mtime, fe.size);
                    relocated.insert(candidate);
                    didRelocate = true;
                    changed = true; // a row's path moved
                }
            }
        }

        if (!didRelocate) {
            const ImportMetadata meta = readImportMetadata(p, isVideoPath(p));
            const int id = m_db.insertPhoto(p, hash, meta.takenAt, fe.mtime, fe.size);
            if (id >= 0) {
                m_db.setPhotoDimensions(id, meta.width, meta.height); // and the automatic tags
                m_db.applyContentTags(id, hash);
                const qint64 sidecarMtime = applyImportedTags(id, p, hash, meta);
                if (sidecarMtime > 0)
                    m_db.setSidecarWrittenAt(id, sidecarMtime);
                changed = true; // a new row appeared
            }
        }

        ++done;
        if (done % step == 0 || done == total)
            emit progress(tr("Rescanning…"), done, total);
    }

    // Second pass over files still in place: pick up in-place edits (the file's
    // mtime/size changed → rehash and rekey the archive) and sidecars another
    // app wrote (newer than our last sync → import their keywords).
    for (const PhotoRef &r : knownOnDisk) {
        const mediascan::FileEntry fe = onDisk.value(r.path);

        if (r.mtime < 0 || r.size < 0) {
            // Pre-v10 row with no stats yet: record them without rehashing, so a
            // real edit is detected next time (avoids a mass rehash on upgrade).
            m_db.setPhotoFileStats(r.id, fe.mtime, fe.size);
        } else if (fe.mtime != r.mtime || fe.size != r.size) {
            const QString newHash = Database::hashFile(r.path);
            if (!newHash.isEmpty() && newHash != r.hash) {
                m_db.supersedeHash(r.hash, newHash); // carry archived tags forward
                m_db.setPhotoHash(r.id, newHash);
                m_db.applyContentTags(r.id, newHash);
                m_db.clearPhotoFingerprints(r.id); // new pixels: the pass that follows recomputes them
                // An edit (a crop or rotation) can change the orientation.
                const QSize sz = readDisplaySize(r.path, isVideoPath(r.path));
                m_db.setPhotoDimensions(r.id, sz.isValid() ? sz.width() : 0,
                                        sz.isValid() ? sz.height() : 0);
                changed = true; // in-place edit may have re-keyed this photo's tags
            }
            m_db.setPhotoFileStats(r.id, fe.mtime, fe.size);
        }

        // An externally-changed sidecar (or a first-seen one): import its tags.
        const QString side = sidecar::sidecarPath(r.path);
        if (!side.isEmpty()) {
            const qint64 sideMtime = QFileInfo(side).lastModified().toSecsSinceEpoch();
            const qint64 lastSync = r.sidecarWrittenAt < 0 ? 0 : r.sidecarWrittenAt;
            if (sideMtime > lastSync) {
                const QString hash = m_db.photoHash(r.id);
                applyImportedTags(r.id, r.path, hash, ImportMetadata{});
                m_db.setSidecarWrittenAt(r.id, sideMtime);
                changed = true; // an external sidecar's keywords were imported
            }
        }
    }

    // Retry files whose size couldn't be read before (e.g. still being written,
    // or a video before ffprobe was installed): once readable, they gain their
    // orientation tag.
    for (const auto &pr : m_db.photosWithUnreadableDimensions()) {
        if (!QFile::exists(pr.second))
            continue;
        const QSize sz = readDisplaySize(pr.second, isVideoPath(pr.second));
        if (sz.isValid()) {
            m_db.setPhotoDimensions(pr.first, sz.width(), sz.height());
            changed = true; // an orientation tag appeared
        }
    }
    // Likewise a file the fingerprint pass could not decode: once it exists
    // again, hand it back to the pass. Nothing visible changes here.
    for (const auto &pr : m_db.photosWithUnreadableFingerprints()) {
        if (QFile::exists(pr.second))
            m_db.clearPhotoFingerprints(pr.first);
    }

    // Whatever stayed missing (not a move) is gone: drop the row. Tags remain in
    // the content archive, so they return if the file ever reappears.
    for (int id : missingIds) {
        if (!relocated.contains(id)) {
            m_db.deletePhoto(id);
            changed = true; // a row was dropped
        }
    }

    // Retention: forget archived tags of files removed longer ago than the policy
    // (0 = keep forever, the default).
    if (retentionDays > 0) {
        const qint64 cutoff = QDateTime::currentSecsSinceEpoch()
                              - qint64(retentionDays) * 24 * 60 * 60;
        m_db.pruneOrphanedTags(cutoff);
    }

    emit rescanFinished(changed);
}

qint64 LibraryWorker::applyImportedTags(int photoId, const QString &path,
                                        const QString &hash, const ImportMetadata &embedded)
{
    const std::optional<sidecar::ParsedTags> side = sidecar::readSidecar(path);
    const bool haveEmbedded = !embedded.flat.isEmpty() || !embedded.categorized.isEmpty();
    if (!side && !haveEmbedded)
        return 0;

    qint64 sidecarMtime = 0;
    if (side) {
        const QString sp = sidecar::sidecarPath(path);
        if (!sp.isEmpty())
            sidecarMtime = QFileInfo(sp).lastModified().toSecsSinceEpoch();
    }

    m_db.beginTransaction();

    // Hash link: a sidecar recording a different content hash means the file was
    // edited after omapic last tagged it; carry that content's archive forward to
    // the current hash so its tags aren't lost.
    if (side && !side->contentHash.isEmpty() && !hash.isEmpty()) {
        QString recorded = side->contentHash;
        const int colon = recorded.indexOf(QLatin1Char(':'));
        if (colon >= 0)
            recorded = recorded.mid(colon + 1); // drop the "sha256:" prefix
        if (!recorded.isEmpty() && recorded != hash) {
            m_db.supersedeHash(recorded, hash);
            m_db.applyContentTags(photoId, hash);
        }
    }

    const auto linkTag = [&](int tagId) {
        if (tagId < 0)
            return;
        m_db.linkTagToContent(photoId, tagId); // every copy of this content
        m_db.rememberContentTag(hash, tagId);
        m_db.applyImplications(hash, tagId);
    };
    const auto applyFlat = [&](const QStringList &names) {
        for (const QString &n : names) {
            const QString t = n.trimmed();
            if (!t.isEmpty())
                linkTag(m_db.ensureTag(t));
        }
    };
    const auto applyCategorized = [&](const QList<QPair<QString, QString>> &pairs) {
        for (const auto &pr : pairs) {
            const QString tagName = pr.second.trimmed();
            if (tagName.isEmpty())
                continue;
            // Only categorize a freshly-created tag — never move an existing one,
            // which the user may have filed deliberately. Imports stay additive.
            // resolveTagName maps an imported alias onto its canonical tag, so an
            // alias is treated as the existing tag it points at (not re-categorized).
            const int existing = m_db.resolveTagName(tagName);
            const int tagId = existing >= 0 ? existing : m_db.ensureTag(tagName);
            const QString cat = pr.first.trimmed();
            if (existing < 0 && !cat.isEmpty() && tagId >= 0) {
                const int catId = m_db.ensureCategory(cat);
                if (catId >= 0)
                    m_db.setTagCategory(tagId, catId);
            }
            linkTag(tagId);
        }
    };

    applyFlat(embedded.flat);
    applyCategorized(embedded.categorized);
    if (side) {
        applyFlat(side->flat);
        applyCategorized(side->categorized);
        // Trust omapic-private fields only in a sidecar that is recognisably ours
        // (its contentHash is present).
        if (side->hasOmapicData && !side->contentHash.isEmpty()) {
            for (const QString &album : side->albums) {
                const QString a = album.trimmed();
                if (!a.isEmpty())
                    linkTag(m_db.createAlbum(a));
            }
            if (side->favorite)
                linkTag(m_db.favoritesTagId());
        }
    }

    m_db.commitTransaction();
    return sidecarMtime;
}

void LibraryWorker::addTagToPhotos(const QList<int> &photoIds, const QString &name)
{
    const QString trimmed = name.trimmed();
    const int tagId = trimmed.isEmpty() ? -1 : m_db.ensureTag(trimmed);
    if (tagId < 0 || photoIds.isEmpty()) {
        emit tagJobFinished();
        return;
    }

    const int total = photoIds.size();
    emit progress(tr("Applying tag…"), 0, total);
    const int step = qMax(1, total / 100);

    m_db.beginTransaction();
    int done = 0;
    for (int pid : photoIds) {
        if (pid >= 0) {
            const QString hash = m_db.photoHash(pid);
            m_db.linkTagToContent(pid, tagId); // every copy of this content
            m_db.rememberContentTag(hash, tagId);
            m_db.applyImplications(hash, tagId); // and any tags this one implies
        }
        ++done;
        if (done % step == 0 || done == total)
            emit progress(tr("Applying tag…"), done, total);
    }
    m_db.commitTransaction();

    emit tagJobFinished();
}

void LibraryWorker::expandImplications()
{
    // Materialize every implication across the whole library in one transaction
    // (closure pass over content_tags + photo_tags). Indeterminate progress — the
    // pass is a handful of set-based statements, not a per-row loop.
    emit progress(tr("Applying associations…"), 0, 0);
    m_db.beginTransaction();
    m_db.expandAllImplications();
    m_db.commitTransaction();
    emit implicationsExpanded();
}

void LibraryWorker::createAlias(const QString &name, int tagId)
{
    // Folding the colliding tag into the canonical one moves photo_tags /
    // content_tags / implications; do it in one transaction, then let the Library
    // reload the models. Indeterminate progress — a handful of set-based statements.
    emit progress(tr("Merging tags…"), 0, 0);
    m_db.beginTransaction();
    m_db.createAlias(name, tagId);
    m_db.commitTransaction();
    emit aliasCreated();
}

void LibraryWorker::removeTagFromPhotos(const QList<int> &photoIds, int tagId)
{
    if (tagId < 0 || photoIds.isEmpty()) {
        emit tagJobFinished();
        return;
    }

    const int total = photoIds.size();
    emit progress(tr("Removing tag…"), 0, total);
    const int step = qMax(1, total / 100);

    m_db.beginTransaction();
    int done = 0;
    for (int pid : photoIds) {
        if (pid >= 0) {
            m_db.unlinkTagFromContent(pid, tagId); // every copy of this content
            m_db.forgetContentTag(m_db.photoHash(pid), tagId);
        }
        ++done;
        if (done % step == 0 || done == total)
            emit progress(tr("Removing tag…"), done, total);
    }
    m_db.commitTransaction();

    emit tagJobFinished();
}

void LibraryWorker::flushSidecars()
{
    const QList<int> ids = m_db.sidecarDirtyIds();
    const int total = ids.size();
    emit progress(tr("Exporting tags…"), 0, total);
    const int step = qMax(1, total / 100);

    int done = 0, written = 0, failed = 0;
    for (int id : ids) {
        const QString path = m_db.photoPath(id);
        if (path.isEmpty()) {
            m_db.dequeueSidecarDirty(id); // photo gone; drop the stale entry
            ++done;
            continue;
        }

        // Never write into a disabled folder. Leave the entry queued so it's
        // written if the folder is re-enabled later.
        if (!m_db.isPhotoActive(id)) {
            ++done;
            continue;
        }

        // If another app changed the sidecar since we last synced it, import those
        // keywords first so the rewrite below doesn't drop them.
        const QString side = sidecar::sidecarPath(path);
        if (!side.isEmpty()) {
            const qint64 sideMtime = QFileInfo(side).lastModified().toSecsSinceEpoch();
            const qint64 lastSync = m_db.sidecarWrittenAt(id);
            if (sideMtime > (lastSync < 0 ? 0 : lastSync))
                applyImportedTags(id, path, m_db.photoHash(id), ImportMetadata{});
        }

        sidecar::WriteTags tags;
        m_db.sidecarTagsForPhoto(id, tags.contentHash, tags.flat, tags.categorized,
                                 tags.albums, tags.favorite);
        const sidecar::WriteResult res = sidecar::writeSidecar(path, tags);

        if (res == sidecar::WriteResult::Failed) {
            ++failed; // leave the dirty row so a later flush retries
        } else {
            if (res == sidecar::WriteResult::Written || res == sidecar::WriteResult::Removed)
                ++written;
            // Record the sync marker from the file we just wrote (or now, if the
            // empty case removed it), so a later rescan won't re-import our own write.
            const QString after = sidecar::sidecarPath(path);
            const qint64 mtime = after.isEmpty()
                                     ? QDateTime::currentSecsSinceEpoch()
                                     : QFileInfo(after).lastModified().toSecsSinceEpoch();
            m_db.setSidecarWrittenAt(id, mtime);
            m_db.dequeueSidecarDirty(id);
        }

        ++done;
        if (done % step == 0 || done == total)
            emit progress(tr("Exporting tags…"), done, total);
    }

    emit sidecarFlushFinished(written, failed);
}
