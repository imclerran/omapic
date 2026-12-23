// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QList>
#include <QPair>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "autotags.h"
#include "oql.h"
#include "photo.h"

// Thin SQLite wrapper. Holds the persistent library; all persistence lives here
// so the models can stay pure in-memory views.
class Database {
public:
    // connectionName lets a second thread open its own connection to the same
    // file (QSqlDatabase connections are per-thread). Returns false when the file
    // can't be opened OR when the library was written by a newer Omapic (see
    // schemaTooNew); in the latter case the connection is closed, not left
    // partially open. On success the schema is migrated up to kSchemaVersion.
    bool open(const QString &path, const QString &connectionName = {});

    // Open an existing library for reading only, for the command-line tool: no
    // schema migration, no reserved-row creation, and the connection refuses
    // every write (PRAGMA query_only). WAL mode means this is safe alongside a
    // running gallery. SchemaOlder means the library is behind this build (launch
    // the app once to upgrade it); SchemaNewer means it is ahead (update Omapic).
    enum class OpenStatus { Ok, CannotOpen, SchemaOlder, SchemaNewer };
    OpenStatus openReadOnly(const QString &path, const QString &connectionName = {});
    // Open an existing library for writing, for the command-line tool's tag and
    // untag: the same refusals as openReadOnly (a missing file is never created,
    // an older or newer schema is refused rather than migrated), foreign keys
    // and the busy timeout set as the app sets them, and the reserved ids
    // resolved. No rows are created and the journal mode is left alone.
    OpenStatus openReadWrite(const QString &path, const QString &connectionName = {});

    // True when the most recent open() refused because the library's schema
    // version is newer than this build understands. Lets the UI show a clear
    // "update Omapic" message instead of a generic failure.
    bool schemaTooNew() const { return m_schemaTooNew; }
    // Why the most recent open() failed to upgrade the library (the SQLite
    // error of the statement or backup that failed), empty otherwise.
    QString lastError() const { return m_lastError; }
    // The schema version this build writes (PRAGMA user_version). Exposed so tests
    // can assert an upgraded library lands on it.
    static int currentSchemaVersion();

    bool beginTransaction();  // wrap many writes in one commit (much faster); deferred, as the app wants
    // BEGIN IMMEDIATE: take the write lock now, or fail (lastError set) once the
    // busy timeout passes with another writer holding it. The command line uses
    // this so a write either happens whole or not at all.
    bool beginImmediateTransaction();
    bool commitTransaction();
    bool rollbackTransaction();

    // Photos in the active (shown) set — or, with activeOnly false, every photo
    // including those under disabled folders (the CLI's --include-disabled).
    // A non-empty folderScope restricts to photos at or under any of those
    // directories *in place of* the active-folder rule (activeOnly is then
    // ignored), so a folder named explicitly is read whether or not its root is
    // enabled, and duplicates are judged among the photos in scope (the CLI's
    // --folder).
    QVector<Photo> loadPhotos(bool activeOnly = true, const QStringList &folderScope = {});
    QVector<TagInfo> loadTags();         // tags with >=1 active-folder photo, total count (tag manager)
    // Tags applying to >=1 active photo, with active counts. When folderScope is
    // non-empty, restricts to photos at or under that directory (the folder-view
    // tag filter, scoped to the current folder and its subfolders). With `scoped`,
    // further restricts to the photos in `scopeIds` (the gallery's applied
    // advanced query; an empty scoped list means no photo at all).
    QVector<TagInfo> activeTags(const QString &folderScope = {}, const QList<int> &scopeIds = {},
                                bool scoped = false);
    // Tags on the active photos that carry ALL of `selected` (faceted drill-down),
    // counted over that matching set. Used for the "match all" filter sidebar.
    QVector<TagInfo> coOccurringTags(const QList<int> &selected, const QString &folderScope = {},
                                     const QList<int> &scopeIds = {}, bool scoped = false);
    // The finished filter-sidebar tag list: the active (or match-all co-occurring)
    // set, with any still-selected tag kept visible, sorted by name. Wraps the two
    // queries above so the same computation can run on the GUI or the worker thread
    // (the latter keeps the ~150ms DB work off the launch path).
    QVector<TagInfo> facetTags(const QString &folderScope, const QList<int> &selected, bool matchAll,
                               const QList<int> &scopeIds = {}, bool scoped = false);
    QStringList allTagNames();           // tag names relevant to the active set, for autocomplete
    QVector<FolderInfo> loadFolders(); // registered library folders, with photo counts + enabled

    int insertFolder(const QString &path);         // returns id (existing or new), -1 on error
    QString folderPath(int folderId);              // path for a folder id, empty if unknown
    void removeFolder(int folderId);               // drop the folder row (not its photos)
    void setFolderEnabled(int folderId, bool enabled); // show/hide its photos
    void deletePhotosUnderPath(const QString &folderPath); // delete photos in/under a folder

    int orphanPhotoCount();   // photos not under any registered folder
    void deleteOrphanPhotos(); // remove them (content-tag archive is kept)

    // id (existing or new), -1 on error. takenAt is the capture time in Unix
    // seconds (0 = unknown; stored as NULL), used by the timeline view.
    int insertPhoto(const QString &path, const QString &hash, qint64 takenAt = 0,
                    qint64 mtime = 0, qint64 size = 0);
    void relocatePhoto(int photoId, const QString &newPath,
                       qint64 mtime = 0, qint64 size = 0);     // move a row to a new path (rescan)
    void setPhotoFileStats(int photoId, qint64 mtime, qint64 size); // refresh mtime/size (rescan)
    void deletePhoto(int photoId);                 // delete one photo row (cascades photo_tags)
    QVector<PhotoRef> allPhotoRefs();              // id/path/hash/stats of every row, for rescan
    int ensureTag(const QString &name);            // returns tag id, creating if needed
    int tagIdByName(const QString &name);          // case-insensitive lookup, -1 if none
    // True for a name in any internal namespace (_auto:, _album:, _system:),
    // case-insensitively after trimming: never a name a user may give a tag.
    static bool isReservedTagName(const QString &name);
    // The stored form of a typed tag name, as ensureTag stores it: `|` → `/`,
    // straight quotes → typographic, whitespace simplified. Lookups that must
    // find what ensureTag created (the command line's untag) go through this.
    static QString sanitizeTagName(const QString &name);
    QString tagName(int tagId);                    // current name, empty if unknown
    void renameTag(int tagId, const QString &newName);
    bool linkPhotoTag(int photoId, int tagId);
    bool unlinkPhotoTag(int photoId, int tagId);
    // Link/unlink a tag on every photo row sharing this photo's content hash, so
    // duplicates collapsed out of the gallery stay in lockstep with the visible
    // copy. Falls back to the single row when the hash isn't computed yet.
    void linkTagToContent(int photoId, int tagId);
    void unlinkTagFromContent(int photoId, int tagId);
    // The gallery's tag application / removal for one photo, as one call, so
    // Library, LibraryWorker and the command line run identical code: apply
    // links every live copy of the content, archives the tag against the hash
    // and materialises its implications; remove unlinks every copy and drops
    // the archive row once no live copy carries the tag. Neither opens a
    // transaction; callers wrap many in one.
    void applyTagToPhoto(int photoId, int tagId);
    void removeTagFromPhoto(int photoId, int tagId);
    void deleteTag(int tagId); // delete a tag and all its photo links

    // Apply `tagId` to a photo exactly as the gallery does (link every live copy
    // of its content, archive it, materialize its implication closure), but
    // report which photo_tags / content_tags rows the operation actually inserted,
    // so revertTagApply can take back only those. Rows already present — the tag
    // itself, or an implied tag another rule had already put there — are left
    // out of the record and so survive the undo.
    TagApplyRecord applyTagRecorded(int photoId, int tagId);
    void revertTagApply(const TagApplyRecord &record);

    // Snapshot a photo row so it can be recreated after a delete (the triage trash
    // undo). restorePhotoRow re-inserts it (a new id) and replays the content
    // archive onto it, so its tags come back; returns the new id, or -1.
    PhotoRowSnapshot photoRow(int photoId);
    int restorePhotoRow(const PhotoRowSnapshot &row);

    // Tags on one photo (with category info; count is unused), sorted by name.
    // Excludes reserved/system tags (album membership, favorites), so the detail
    // panel never shows them as chips.
    QVector<TagInfo> photoTags(int photoId);
    // Every tag id on a photo, including reserved/system ones — used to refresh the
    // in-memory model (the album filter and the favorite star need them).
    QSet<int> photoTagIds(int photoId);

    // --- Albums (reserved hidden "Albums" tag-category; Favorites is one album) ---
    // The reserved ids, resolved/created in open(). favoritesTagId's album is
    // always listed first and can't be renamed or deleted.
    int albumCategoryId() const { return m_albumCategoryId; }
    int favoritesTagId() const { return m_favoritesTagId; }

    // --- Automatic tags (reserved hidden "_system:Automatic" category) ---
    // The reserved ids, resolved/created in open(); -1 before open.
    int autoCategoryId() const { return m_autoCategoryId; }
    int autoTagId(autotags::Kind kind) const { return m_autoTagIds[int(kind)]; }
    const QSet<int> &autoTagIds() const { return m_autoTagIdSet; }
    bool isAutoTag(int tagId) const;
    // Store the display size and replace the photo's automatic tags to match
    // (media type from isVideoPath(path), orientation from w/h). 0,0 = unreadable.
    // Writes photo_tags only, never content_tags.
    void setPhotoDimensions(int photoId, int width, int height);
    QVector<QPair<int, QString>> photosMissingDimensions();        // (id, path), width IS NULL
    QVector<QPair<int, QString>> photosWithUnreadableDimensions(); // (id, path), width = 0
    // Album tags as {id, name, favorite}, Favorites first then by name. Metadata
    // only — per-album counts/covers are computed from the active photo set in
    // Library, so they honor the current tag filter (exactly like folders).
    QVector<AlbumInfo> albumTags();
    QList<int> albumTagIds();          // ids of every album tag (incl. Favorites)
    int tagCategoryId(int tagId);      // a tag's category id, -1 if none/unknown
    // Create an album (a tag in the Albums category). Returns its id; reuses an
    // existing album of the same name (even a hidden/empty one). Returns -1 when
    // the name is blank or already belongs to a non-album tag.
    int createAlbum(const QString &name);
    // The album whose display name is `name` (sanitised, case-insensitive), or
    // -1 when there is none or the stored name belongs to a non-album tag.
    int albumIdByDisplayName(const QString &name);

    // --- Smart albums (saved OQL queries) ---
    // A smart album is a stored query tree (schema v17+: JSON in smart_albums.query,
    // see oql::toJson), kept in its own tables, not in the tag system. Membership
    // is evaluated live against a photo's tags, so there is nothing in photo_tags.
    // smart_album_tags is a denormalised index of the tag ids each query mentions,
    // so mergeTagInto / deleteTag can find the queries they must rewrite.
    QVector<SmartAlbumInfo> smartAlbums();        // all, by name
    SmartAlbumInfo smartAlbum(int id);            // one row (for the edit dialog)
    // Create/update return the id (or true) on success, -1/false when the name is
    // blank or duplicates another smart album, the query is empty, or (update) the
    // query would make the album reach itself through album: references.
    int createSmartAlbum(const QString &name, const oql::Node &query);
    bool updateSmartAlbum(int id, const QString &name, const oql::Node &query);
    // The tag-set forms: `a b c` (matchAll) or `a | b | c`. An empty set is rejected.
    int createSmartAlbum(const QString &name, const QList<int> &tagIds, bool matchAll);
    bool updateSmartAlbum(int id, const QString &name, const QList<int> &tagIds, bool matchAll);
    // Delete the album; any other smart album referencing it keeps a "missing"
    // node with its last known name rather than silently losing the term.
    void deleteSmartAlbum(int id);
    // Every smart album's stored (unexpanded) tree by id, for oql::expand /
    // oql::wouldCycle via smartAlbumLookup.
    QHash<int, oql::Node> smartAlbumQueries();
    // True when saving `query` as album `id` would let it reach itself.
    bool smartAlbumWouldCycle(int id, const oql::Node &query);

    // --- OQL support ---
    // Fill a vocabulary with every name a query can mention: tags (user-visible
    // ones, by canonical name) and their aliases, albums (display names, Favorites
    // included), smart albums and user categories.
    void fillVocabulary(oql::MapVocabulary &vocab);
    // The library facts evaluation needs: the Favorites id, every album tag id,
    // and the tag -> category map.
    oql::EvalContext evalContext();

    // --- Tag implications ("if this tag, then that tag") ---
    // Every implication with both tags' names/colors, for the manager. Sorted by
    // antecedent then consequent name.
    QVector<ImplicationInfo> implications();
    void addImplication(int antecedentId, int consequentId);    // INSERT OR IGNORE
    void removeImplication(int antecedentId, int consequentId); // stops future propagation only
    // True when antecedent already belongs to consequent's downstream closure, so
    // adding antecedent -> consequent would close a cycle (blocked in the UI).
    bool implicationWouldCycle(int antecedentId, int consequentId);
    // Materialize the consequent closure of `tagId` onto one content hash: write
    // every downstream-implied tag into content_tags and onto every live photo of
    // that hash. Called right after a tag is applied, so implications hold going
    // forward without a full re-scan.
    void applyImplications(const QString &hash, int tagId);
    // Full-library closure pass used when an implication is added: propagate every
    // antecedent's consequents across content_tags and photo_tags until stable
    // (handles chains; terminates on cycles). Returns rows added.
    int expandAllImplications();

    // --- Tag aliases (schema v15+) ---
    // An alias is an alternate name that resolves to a canonical tag, so typing or
    // importing it applies the canonical tag instead of making a new one. Aliases
    // are never themselves tags: they don't appear in any tag list, count, chip,
    // smart album, implication, or sidecar export.
    //
    // resolveTagName is the single resolver every name entry point funnels through:
    // it returns the alias's canonical tag id when `name` is an alias, else the
    // tag's own id, else -1. ensureTag and the import path consult aliases too, so
    // an alias never creates a tag.
    int resolveTagName(const QString &name);
    // Every alias, ordered by canonical name then alias; with activeOnly, only
    // those whose tag applies to a photo in an active folder (the tag manager's
    // list, which drops inactive tags like the tag list itself).
    QVector<AliasInfo> loadAliases(bool activeOnly = false);
    bool aliasExists(const QString &name);  // case-insensitive: is `name` already an alias?
    // Create an alias `name` -> canonical tag `tagId`. When `name` is also an
    // existing tag, that tag is first merged into the canonical one (its photo,
    // content, album, and implication links move over and dedupe, self-implications
    // are dropped, and the tag row is deleted), so the alias is a true merge rather
    // than a dangling redirect; the merged photos are queued for sidecar rewrite.
    // Returns false when the name is blank, equals the canonical tag's own name, or
    // is already an alias. Caller wraps the merge case in a transaction.
    bool createAlias(const QString &name, int tagId);
    void removeAlias(const QString &name);  // drop the alias row only; photos keep the canonical tag

    // --- Tag categories ---
    // All categories sorted by name. With activeOnly, drop categories whose tags
    // are all in hidden/removed folders (no tag applies to any active photo),
    // keeping still-empty categories visible so they can be populated. tagCount
    // is always the category's total tag count.
    QVector<CategoryInfo> loadCategories(bool activeOnly = false);
    int insertCategory(const QString &name, int colorSlot); // new id, -1 on error/duplicate
    // Resolve a user category by name, creating it with a spread-out color slot
    // if absent. For tag import, which has no palette size to work from.
    int ensureCategory(const QString &name);
    int categoryIdByName(const QString &name);         // case-insensitive lookup of a user category, -1 if none
    QString categoryName(int categoryId);              // current display name, empty if unknown
    // The three below never touch reserved (system) categories.
    void renameCategory(int categoryId, const QString &newName);
    void setCategoryColor(int categoryId, int colorSlot);
    void deleteCategory(int categoryId);               // its tags become uncategorized
    void setTagCategory(int tagId, int categoryId);    // categoryId < 0 clears it

    // Content-addressed tags: tags are archived against a file's content hash so
    // they survive re-import, restore, move, or an identical copy.
    //
    // Files at or under kFullHashMaxBytes are SHA-256'd whole (bare hex). Larger
    // files — videos, big RAWs — are fingerprinted from the first and last
    // kSampleChunk bytes plus the exact size, which is ~constant-time regardless
    // of length; the result is prefixed "s1:" so the two schemes never collide
    // and the sampled ones are recognisable. A byte-identical file always yields
    // the same fingerprint, so content matching (moves, re-adds, dedup) is
    // preserved; only an edit confined to the middle of a huge file that keeps
    // the head, tail, and size identical could go unnoticed — unreachable for
    // real media. The thresholds are parameters so tests can exercise sampling
    // without multi-megabyte fixtures.
    static constexpr qint64 kFullHashMaxBytes = 32LL * 1024 * 1024;
    static constexpr qint64 kSampleChunk = 4LL * 1024 * 1024;
    static QString hashFile(const QString &path, qint64 fullHashMaxBytes = kFullHashMaxBytes,
                            qint64 sampleChunk = kSampleChunk);
    QString photoHash(int photoId);                // stored hash for a photo, empty if none
    // Every photo sharing this photo's content hash, itself included, by id —
    // just itself when it has no hash yet. The rows a by-content tag change
    // touched, for refreshing them all in the model.
    QList<int> contentCopyIds(int photoId);
    void applyContentTags(int photoId, const QString &hash); // link archived tags onto a photo
    void rememberContentTag(const QString &hash, int tagId); // archive a tag for this content
    void forgetContentTag(const QString &hash, int tagId);   // drop from archive if no live photo uses it
    // Move a content archive from oldHash to newHash: copy its content_tags rows
    // forward, then drop the old hash's rows only if no photo still references it
    // (protects the untouched twin of an edited duplicate). Used by the rescan
    // rekey (an in-place edit changed the hash) and the sidecar hash link.
    void supersedeHash(const QString &oldHash, const QString &newHash);

    // Migration helpers. Hashing is slow, so it runs on a worker thread in
    // bite-sized steps instead of all at once inside open().
    int unhashedPhotoCount();                             // photos still missing a hash
    QVector<QPair<int, QString>> photosMissingHash();     // (id, path) of those photos
    // (id, path) of large files that still carry a whole-file hash — candidates to
    // re-fingerprint with the sampled scheme. Small files keep their full hash
    // unchanged by the new scheme, so they never appear here.
    QVector<QPair<int, QString>> photosNeedingResample(qint64 fullHashMaxBytes = kFullHashMaxBytes);
    bool hasResampleCandidates(qint64 fullHashMaxBytes = kFullHashMaxBytes); // cheap existence check
    void setPhotoHash(int photoId, const QString &hash);
    void setSidecarWrittenAt(int photoId, qint64 whenSecs); // last sidecar sync marker
    qint64 sidecarWrittenAt(int photoId);                   // the stored marker, -1 if NULL
    QString photoPath(int photoId);                         // stored path, empty if none
    int photoIdByPath(const QString &path);                 // exact stored-path match, -1 if none

    // --- Sidecar write queue (schema v11+) ---
    // Photos whose tags changed and whose XMP sidecar is due for a rewrite. Fed
    // by the user-facing tag/album/favorite mutations (not by import/rescan) and
    // drained by the worker's flush. INSERT OR IGNORE coalesces repeats.
    void enqueueSidecarDirty(const QList<int> &photoIds);
    void enqueueSidecarDirtyForTag(int tagId); // every photo currently carrying the tag

    // --- Tag retention for removed files ---
    // Tags of a deleted photo survive in content_tags, keyed by hash, and the
    // hash is tracked in orphaned_hashes. These let a retention policy forget the
    // oldest ones. rememberedRemovedCount is the number of such archived hashes.
    int rememberedRemovedCount();
    // Forget the archived tags of files removed before `cutoffEpoch` (Unix secs):
    // drop their content_tags rows and the orphaned_hashes entries, in one
    // transaction. A cutoff of "now" forgets everything currently remembered.
    void pruneOrphanedTags(qint64 cutoffEpoch);
    QList<int> sidecarDirtyIds();
    int sidecarDirtyCount(); // how many photos are queued (for the "catch up on enable" check)
    void dequeueSidecarDirty(int photoId);
    // The tag content to write into a photo's sidecar, split the way the sidecar
    // format wants it: flat keyword names, hierarchical {category, tag} pairs,
    // album display names, and the favorite flag. `hash` is the photo's content
    // hash. Albums and Favorites are kept out of `flat`/`categorized`.
    void sidecarTagsForPhoto(int photoId, QString &hash, QStringList &flat,
                             QList<QPair<QString, QString>> &categorized,
                             QStringList &albums, bool &favorite);
    void backfillContentTags(); // seed the archive from current photo tags

    // Capture-time backfill (timeline view), same bite-sized worker pattern as
    // the hash backfill: fill taken_at from EXIF/mtime for rows that lack it.
    int photosMissingTakenAtCount();
    QVector<QPair<int, QString>> photosMissingTakenAt(); // (id, path) of rows with NULL taken_at
    void setPhotoTakenAt(int photoId, qint64 takenAt);

    // Paths of every photo in the active (shown) set — orphans plus photos under
    // an enabled folder. Used to build the folder-view navigation tree.
    QStringList activePhotoPaths();
    // Same, restricted to photos matching a tag selection (matchAll = must carry
    // every selected tag; otherwise any). Empty selection returns all active
    // paths. Lets the folder view show only folders holding the filtered photos.
    // With `scoped`, also restricted to the photos in `scopeIds` (the gallery's
    // applied advanced query), as the facet queries are.
    QStringList activePhotoPaths(const QList<int> &selectedTags, bool matchAll,
                                 const QList<int> &scopeIds = {}, bool scoped = false);

    // --- Tag samples (the tag-popover thumbnails) ---
    // Up to `limit` paths of active photos carrying `tagId`, chosen so the set
    // shows the tag at its richest and most varied: a greedy pick where each
    // photo scores by how many of its (user-visible) tags the already-chosen
    // photos don't cover, plus kFavoriteSampleBonus when it's a favorite. The
    // first pick is therefore the most-tagged photo (favorites get a head start of
    // kFavoriteSampleBonus tags); the next prefers one that adds new tags over one
    // that repeats the first's. Ties go to the newer capture, then the lower id.
    // Photos sharing a content hash count once.
    QStringList tagSamplePaths(int tagId, int limit);
    // How many tags' worth of head start a favorite gets in that scoring: a
    // non-favorite must carry more than this many extra (new) tags to outrank one.
    static constexpr int kFavoriteSampleBonus = 3;
    // The two halves of tagSamplePaths. tagSampleCandidates returns the strongest
    // `poolSize` candidates by their standalone score (tag count + the favorite
    // bonus), newest first on ties; pickTagSamples runs the greedy selection over
    // such a pool (dropping duplicate content first) and keeps its order for ties.
    QVector<TagSampleCandidate> tagSampleCandidates(int tagId, int poolSize);
    static QStringList pickTagSamples(const QVector<TagSampleCandidate> &pool, int limit);

    // Ids of every photo in the active (shown) set — orphans plus photos under an
    // enabled folder. Used to scope "export all" and the sidecar flush so a
    // disabled folder is never written to.
    QList<int> activePhotoIds();
    bool isPhotoActive(int photoId);

private:
    bool hasColumn(const QString &table, const QString &column);
    // SQL boolean (for the given photos-table alias) that is true when a photo is
    // in the active set: an orphan, or under at least one enabled folder.
    QString activeClause(const QString &alias) const;
    // SQL fragment (" AND p.id IN (…)", or " AND 0" for an empty scope) that
    // restricts the photos-table alias `p` to `scopeIds`; empty when not scoped.
    // The ids are interpolated (they are integers), so no binds are involved.
    static QString photoScopeClause(const QList<int> &scopeIds, bool scoped);
    // SQL boolean (for the given tags-table alias) that is true for a user-visible
    // tag: one not in a reserved (system) category. Used to keep album/favorites
    // tags out of every tag list, autocomplete, and the detail panel.
    QString nonSystemTagClause(const QString &alias) const;
    // User tags plus the automatic tags: every tag a photo shows as a chip or the
    // sidebar lists, but not the hidden album/favorites tags.
    QString visibleTagClause(const QString &alias) const;
    // Present an automatic tag by its display name, with no category or color.
    void finishTagInfo(TagInfo &info) const;
    // The canonical tag id an alias name maps to, -1 when `name` isn't an alias.
    int aliasTarget(const QString &name);
    // Fold one tag's links into another: move photo_tags / content_tags /
    // smart_album_tags / tag_implications (both sides) from `fromTagId` to
    // `intoTagId`, deduping on each table's primary key, drop any self-implication
    // the move creates, then delete the emptied tag row. Shared by the '|'→'/'
    // name migration and alias creation (both merge colliding tags the same way).
    void mergeTagInto(int fromTagId, int intoTagId);
    // Store a smart album's query: the JSON tree plus the rebuilt tag index.
    void writeSmartAlbumQuery(int id, const oql::Node &query);
    // Load every smart album's tree, apply `mutate`, and store the ones it
    // changed. How tag merges/deletions and album/category deletions keep the
    // stored queries current. No-op before schema v17.
    void rewriteSmartAlbumQueries(const std::function<bool(oql::Node &)> &mutate);
    // Resolve (creating if needed) the reserved Albums category and Favorites tag,
    // caching their ids. Idempotent; called at the end of open() on every open,
    // regardless of schema version, since the ids are per-instance in-memory.
    void ensureAlbumsCategory();
    void ensureFavoritesAlbum();
    void ensureAutoTags();
    void rebuildAutoTagIdSet();
    // The read-only counterpart: look the two ids up without creating anything.
    void resolveReservedIds();

    // --- Schema versioning (PRAGMA user_version) ---
    int userVersion();                 // the opened file's current schema version
    void setUserVersion(int version);
    // Upgrade the open database from `fromVersion` to kSchemaVersion by running the
    // numbered migration steps in order. Each step runs in its own transaction and
    // writes user_version at the end, so an interrupted upgrade resumes from the
    // last completed step. A step whose statement fails is rolled back whole and
    // the upgrade stops there (returns false, see lastError), leaving the library
    // at the last version that completed. fromVersion == 0 runs the whole ladder
    // (a fresh or pre-versioning database).
    bool runMigrations(int fromVersion);
    // Numbered, idempotent migration steps (keyed by target version). Each keeps
    // the hasColumn / IF NOT EXISTS guards so re-running is harmless.
    void migrate_0_to_1(); // base tables
    void migrate_1_to_2(); // folders.enabled
    void migrate_2_to_3(); // photos.hash + content_tags
    void migrate_3_to_4(); // tag_implications
    void migrate_4_to_5(); // tag_categories + tags.category_id
    void migrate_5_to_6(); // system flags
    void migrate_6_to_7(); // smart_albums
    void migrate_7_to_8(); // photos.taken_at
    void migrate_8_to_9(); // _system:Albums category rename (non-additive)
    void migrate_9_to_10(); // photos.mtime/size/sidecar_written_at + orphaned_hashes (additive)
    void migrate_10_to_11(); // sidecar_dirty queue table (additive)
    void migrate_11_to_12(); // seed sidecar_dirty for never-synced tagged photos (additive)
    void migrate_12_to_13(); // replace '|' with '/' in tag/category names (non-additive)
    void migrate_13_to_14(); // clear videos' mtime dates so creation_time is re-read (additive)
    void migrate_14_to_15(); // tag_aliases table (additive)
    void migrate_15_to_16(); // strip '"' / collapse whitespace in names (non-additive)
    void migrate_16_to_17(); // smart_albums.query: JSON OQL tree replaces match_all (non-additive)
    void migrate_17_to_18(); // photos.width/height (additive)
    // True when migrate_16_to_17 has rows to convert. Gates its backup.
    bool smartAlbumsNeedConversion();
    // True when any tag or category name contains '|' (so the rename above would
    // actually change rows). Gates the pre-migration backup.
    bool namesContainPipe();
    // True when any tag, category or smart-album name differs from its sanitized
    // form (migrate_15_to_16 would change rows). Gates that step's backup.
    bool namesNeedNormalizing();
    // (id, name) of the rows of `table` whose name sanitizeName would change.
    QVector<QPair<int, QString>> rowsNeedingNormalizing(
        const QString &table, const QString &idColumn = QStringLiteral("id"),
        const QString &nameColumn = QStringLiteral("name"));
    // Rename each listed tag / category to its sanitized name, merging it into an
    // existing row of that name when there is one (tags via mergeTagInto,
    // categories by reassigning their tags). Shared by the '|' and the quote /
    // whitespace migrations.
    void normalizeNameRows(const QVector<QPair<int, QString>> &tags,
                           const QVector<QPair<int, QString>> &cats);
    // True when migrate_8_to_9 would actually move rows (a legacy bare "Albums"
    // system category is present). Gates the pre-migration backup so a fresh
    // library isn't backed up pointlessly.
    bool legacyAlbumsNeedRename();
    // Copy the database to "<path>.bak-v<fromVersion>" via VACUUM INTO before the
    // first non-additive step of an upgrade. No-op for an in-memory database.
    // Keeps the two most recent backups. Returns false (with lastError set) when
    // the copy could not be written, so the upgrade stops before touching rows.
    bool backupDatabase(int fromVersion);
    void pruneBackups(const QString &dbPath);
    // Run a statement, recording the first failure in m_lastError. Migration
    // steps use these for every statement so runMigrations can roll a failed
    // step back instead of stamping a half-applied schema as done.
    bool execChecked(QSqlQuery &q);
    bool execChecked(QSqlQuery &q, const QString &sql);

    // Orphan-hash upkeep (schema v10+). A hash is "orphaned" while it has
    // content_tags archive rows but no live photo row — the retention policy
    // (a later phase) prunes these after a cutoff. recordOrphanIfUnreferenced is
    // called after a photo row goes away; clearOrphanedHash after one appears.
    void recordOrphanIfUnreferenced(const QString &hash);
    void clearOrphanedHash(const QString &hash);

    QSqlDatabase m_db;
    QString m_connectionName;
    int m_albumCategoryId = -1; // reserved "Albums" category (system = 1, stored "_system:Albums")
    int m_favoritesTagId = -1;  // reserved "Favorites" album tag (system = 1)
    int m_autoCategoryId = -1;  // reserved "Automatic" category (system = 1, stored "_system:Automatic")
    int m_autoTagIds[5] = {-1, -1, -1, -1, -1}; // indexed by autotags::Kind
    QSet<int> m_autoTagIdSet; // the valid m_autoTagIds, for cheap isAutoTag() in bulk paths
    bool m_schemaTooNew = false; // set by open() when the library is from a newer build
    QString m_lastError;         // see lastError()
};
