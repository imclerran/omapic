# Automatic tags: media type and orientation

Design, 2026-12-01. Source: `automatic-tags-handoff.md` and the AutoTags mockup
(option C). Decisions below were made in conversation with the project owner;
anything marked *builder's call* was settled by the designer, not the owner.

## Intent

Let users filter the gallery and build smart albums by media type and
orientation without tagging anything by hand. The app assigns five read-only
tags itself:

- `photo`, `video`
- `portrait`, `landscape`, `square` (photos **and** videos)

They should feel like ordinary tags everywhere a tag can be used to *find*
photos, and be untouchable everywhere a tag can be *edited*.

## Goals

- Filter sidebar, match-all, the query builder, smart albums, the gallery
  search box and `omapic query` all work with automatic tags.
- Tags are always correct for the file as it is on disk now: assigned at
  import, backfilled for existing libraries, recomputed when a file is edited
  in place.
- Visually distinct from user tags (grey, solid border, leading icon) and
  grouped apart from them.

## Non-goals

- Other derived tags (resolution, duration, camera). The mechanism should not
  rule them out, but none are built now.
- A settings UI for the square threshold. It is one constant in code.
- Applying automatic tags as the *antecedent* of a tag rule ("if video then
  …"). Automatic tags are excluded from the tag manager entirely.

## Anti-goals

- Automatic tags leaking into user data: written to XMP sidecars, archived in
  `content_tags`, listed in the tag manager, offered by the add-a-tag
  autocomplete, or counted in the thumbnail tag count or `is:untagged`.
- A user's own tag named `portrait` (or any of the five names) breaking, being
  merged, or becoming unreachable.

## Constraints

- Tag names are `UNIQUE COLLATE NOCASE`, so the automatic tags cannot share a
  stored name with a possible user tag.
- Hidden tags already exist: albums live in the `_system:Albums` category
  (`tag_categories.system = 1`) and Favorites is stored as `_album:Favorites`.
  Every tag query excludes system categories wholesale
  (`Database::nonSystemTagClause`).
- `photos` has no width/height columns; `readPhotoMetadata` reads them from
  disk per selection.
- Schema is versioned (`kSchemaVersion`, currently 17). Column additions are
  additive migrations; worker-side backfills follow the `taken_at` pattern in
  `LibraryWorker`.
- Rescan detects in-place edits (mtime/size change → rehash → `supersedeHash`,
  `setPhotoHash`, `applyContentTags`) in `libraryworker.cpp`. Relocations keep
  the row and its tags.

## Approaches considered

**A. Real tag rows (chosen).** A reserved `_system:Automatic` category holding
five real tags, linked through `photo_tags` at import, backfill and in-place
edit. Every tag consumer (facet counts, filter model, OQL evaluation, smart
albums, CLI) works unchanged; the work is teaching the "system means hidden"
queries a second kind, system-but-visible. Costs two `photo_tags` rows per
photo. Chosen because it matches how Albums and Favorites were built, and
"behave like normal tags" falls out for free. The owner's concern, an edited
file drifting from its orientation tag, is met by recomputing at the existing
hash-change hook.

**B. Derived, never stored as tags.** Store only width/height and compute the
tags in memory. Nothing can drift, but every tag consumer needs a parallel
path: SQL facet counts, the filter model, OQL evaluation, co-occurring tag
narrowing, the sidebar model, the CLI. Rejected for surface area and the risk
of the two paths disagreeing.

## Decisions

### Storage

- New reserved category `_system:Automatic`, `system = 1`, ensured at open the
  way `_system:Albums` is. Its id is cached (`m_autoCategoryId`).
- Five tags, `system = 1`, in that category, stored as `_auto:photo`,
  `_auto:video`, `_auto:portrait`, `_auto:landscape`, `_auto:square`; ensured
  at open; ids cached. Display name strips `_auto:`.
- Schema bumps to 18: `photos.width INTEGER`, `photos.height INTEGER`
  (display size, NULL = not yet read). Additive, no backup needed.
- Automatic tags are written to `photo_tags` only. Never `content_tags`.

### Three kinds of tag

Queries today split tags into user and system. They now split three ways:

| kind | example | sidebar / chips / counts | editable | listed in manager |
|---|---|---|---|---|
| user | `beach` | yes | yes | yes |
| hidden system | `_album:Favorites` | no | via album APIs | no |
| automatic | `_auto:portrait` | yes | never | no |

"Counts" here is the per-tag photo count on a sidebar chip ("portrait 142"),
which automatic tags do get. It is not a photo's tag count (the thumbnail badge
number and the `tagCount` sort): automatic tags never count there.

Concretely, automatic tags are **included** in: `loadPhotos` tag ids and
display names, `activeTags`, `facetTags`, `coOccurringTags`, `photoTags`,
`commonTags`, the OQL vocabulary, the query builder's tag picker, the gallery
search fold.

They are **excluded** from: `loadTags` (tag manager), `tagSuggestions`,
`allTagNames` and any autocomplete source, alias creation and alias targets,
implication antecedents and consequents, `sidecarTagsForPhoto`,
`backfillContentTags` and `applyTagRecorded`'s archive step, `is:untagged`,
the thumbnail tag count, tag sample candidates' "other tags" sets.

Mutations refuse them: `deleteTag`, `renameTag`, `setTagCategory`,
`removeTag`, `removeTagFromPhotos`, `relinkTag` are no-ops for an automatic
tag id. `addTag` / `addTagToPhotos` / `ensureTag` with the name `portrait`
create or apply the **user** tag `portrait`, never the automatic one (the
stored names differ, so this is natural; the guard is that nothing resolves a
bare name to an `_auto:` row).

### Classification

- Dimensions read at import inside `readImportMetadata` (one exiv2 open for
  images, the existing ffprobe call for videos). Images: `QImageReader::size`,
  swapped when EXIF orientation is 5–8. Videos: stream width/height, swapped
  when the stream's rotation (side data `rotation` or tag `rotate`) is ±90 or
  270. Builder's call: exact ffprobe fields, but rotation must be honoured.
- `square` when `min(w,h) / max(w,h) >= 1 - kSquareTolerance`, with
  `kSquareTolerance = 0.03`. Else `portrait` when `h > w`, else `landscape`.
- Unreadable dimensions: store `width = 0, height = 0` (not NULL, so the
  launch backfill does not retry forever); the photo gets `photo` or `video`
  and no orientation tag. Rescan's second pass retries every 0×0 row whose file
  exists, so a photo that was unreadable at backfill time (HEIC before libheif
  was installed, an unmounted drive) heals on the next rescan. Only the
  still-unreadable rows pay for this, one header read or ffprobe each.
- `photo` / `video` follows `isVideoPath`, as everywhere else.

### When tags are (re)computed

One database routine, `setPhotoDimensions(photoId, w, h)` (name is the
builder's), stores the size and replaces the photo's automatic tags to match
the size and media type. It is called from:

1. Import and rescan insert (`insertPhoto` callers in `LibraryWorker`).
2. Backfill: worker startup walks `photos WHERE width IS NULL`, same shape and
   progress reporting as the `taken_at` backfill, after it. Videos cost one
   ffprobe each; images are header-only reads.
3. In-place edit: the rescan branch where the new hash differs from the stored
   one re-reads dimensions and calls the routine.
4. Trash undo (`reinsertPhoto`): `PhotoRowSnapshot` carries width/height so
   the row comes back complete and tagged without a disk read.
5. Rescan retry of 0×0 rows (see Classification).

Relocation and duplicate collapse need nothing: same content, same tags.

### OQL

- `is:photo`, `is:video`, `is:portrait`, `is:landscape`, `is:square` join
  `is:fav` and `is:untagged`. Each parses to an ordinary `Node::Tag` carrying
  the automatic tag's id, so evaluation, smart album storage and expansion are
  untouched.
- `format()` emits `is:<name>` for an automatic tag id. This is the canonical
  text form; `formatTagQuery` (sidebar selection → smart album) therefore
  produces it too.
- A bare `portrait` resolves to the user tag of that name when one exists,
  else to the automatic tag. Builder's call on vocabulary plumbing, but the
  vocabulary must know which entries are automatic.
- The "Unknown is: value" error lists all seven values. CLI completion lists
  them.
- CLI: `omapic query --json` keeps `tags` user-only and adds a separate `auto`
  array per row, e.g. `"auto": ["photo", "portrait"]`. `omapic tags` does not
  list automatic tags; they are reachable only as `is:` values, which shell
  completion offers.
- `is:untagged`: the evaluation context's set of ignored tag ids grows from
  "album tags" to "album and automatic tags".

### UI

**Chip style** (sidebar, details panel, query builder picker, triage sidebar
chips): theme grey (`sys.mid`) solid 1px border, no tint, a 12px leading icon,
same height and radius as other chips. Selected: grey fill, the same treatment
uncategorized tags get today. Never a dotted border (that means "partial").
No category tooltip. Icons, one per tag: photo (frame with mountain), video
(frame with play triangle), portrait (tall rect), landscape (wide rect),
square. Builder's call: inline Qt shapes or SVG files under `assets/`.

**Filter sidebar**: a small "Automatic" caption, then the automatic chips, then
a "Your tags" caption and the user chips. Automatic chips facet like any
other (vanish when no visible photo carries them). The search field matches
them by display name. The empty-state text ("No tags yet…") considers user
tags only.

**Details panel**: user chips first, then automatic chips (changed from
"automatic first" after review of the built UI). No × and no click
action. In a multi-selection they show only when common to every selected
photo; never as partial chips (partial means "click to apply to all", which
must not exist for them). Heading stays "Tags".

**Multi-select and triage tag editing**: automatic tags never appear as
removable or applicable; the remove path ignores their ids.

**Thumbnail badge**: the existing badge becomes `<orientation icon> | <count>`.
Icon shows portrait, landscape or square when known; count counts user tags
only and is hidden when zero. Badge is visible when either part has something
to show. Builder's call: exact spacing. The video indicator that already exists
stays as is.

**Smart-album Basic editor** (`TagPicker.qml`): an "Automatic" group above the
user tags, same chip style; the resulting tag ids format to `is:<name>` through
`formatTagQuery` as usual.

**Advanced query builder** (`QueryBuilder.qml`): its autocomplete dropdown
gains `is:photo`, `is:video`, `is:portrait`, `is:landscape`, `is:square` as
fixed predicate rows beside `is:fav` and `is:untagged`. `tagSuggestions()` (the
add-a-tag source) stays user-only; the builder adds the rows itself. Tokens for
automatic tags must serialize as `is:` predicates, never as quoted names, since
a quoted `"portrait"` would re-resolve to the user tag. *Designer's call.*

### Gallery search

`Photo` gains the automatic tag names separately from `tagNames` (so
`tagCount` stays user-only), and `searchFold` includes them so typing
`portrait` in the gallery search matches.

### Tests

- Schema: upgrade to v18 adds the columns, category and five tags; idempotent.
- Database: classification boundaries (0.97 ratio square, 0.969 not; EXIF
  swap), `setPhotoDimensions` replaces stale tags, mutations refuse automatic
  ids, `loadTags` excludes them while `activeTags` includes them, sidecar
  export omits them, archive never contains them.
- OQL: `is:portrait` parses and formats round-trip; bare name prefers the user
  tag; `is:untagged` ignores automatic tags; unknown `is:` value error lists
  all seven.
- Import: a portrait JPEG with orientation 6 and a landscape one get the right
  tags and stored display dimensions; a video via ffprobe when available.
- Filter model: match-all with an automatic and a user tag.

## Left to the builder

- Internal names, where the cached ids live, exact SQL shape.
- Icon drawing technique and the badge's pixel layout.
- Whether the backfill batches commits (follow the `taken_at` precedent).
- Which ffprobe fields express rotation across container types, as long as
  rotated videos classify by display size.
- Migration note in `README.md` under Library compatibility, and a feature
  bullet.
