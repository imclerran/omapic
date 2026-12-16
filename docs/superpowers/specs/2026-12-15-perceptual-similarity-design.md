# Perceptual similarity: the `like:` predicate

Design, 2026-12-15. Decisions below were made in conversation with the project
owner; anything marked *builder's call* is left to whoever implements it.

## Intent

Let a user ask the library for photos that *look like* a given photo, with a
graduated notion of how alike, and have the answer compose with everything
OQL can already say. The canonical uses are "find the re-encoded copies and
crops of this shot", "a smart album of every version of this picture", and
"the near-duplicates I have not yet favorited":

```
like:3fa9c2                      near-duplicates of the photo whose content hash starts 3fa9c2
like:3fa9c2@close -is:fav        its edits and crops, minus the ones already starred
beach (like:3fa9c2@related)      shots of the same scene, within the beach tag
```

Similarity here means **perceptual-hash** similarity: tolerant of scaling,
recompression, format conversion, mild color work and, by construction,
centered crops. It does not mean semantic similarity ("other dogs"). That is a
different feature with a model dependency and is out of scope.

## Goals

- A new OQL predicate, `like:<ref>[@<tier>]`, that parses, formats, tokenizes,
  stores and evaluates like every other predicate, so smart albums, the query
  builder, the Advanced strip and `omapic query` all get it at once.
- A graduated threshold whose steps are real: each tier finds something a
  person would describe differently, and adjacent tiers are farther apart than
  the hash's own noise.
- Saved queries keep their meaning when the hash implementation changes.
- A one-click entry point in the GUI ("Find similar…"), since nobody types a
  hash.
- Zero cost for queries that do not use the predicate.

## Non-goals

- Ranking by similarity. A "sort by similarity" mode is the natural companion
  and is sketched below, but it is a later change to `photosort`, not part of
  the query language.
- Library-wide clustering ("group all near-duplicates"). That is an all-pairs
  problem with its own UI. Nothing here rules it out; the stored fingerprint is
  what it would run on.
- Color sensitivity. pHash works on luminance. A second, color fingerprint is
  a possible later addition and is designed for (see *Approaches considered*).
- A numeric threshold in the syntax (`@90`, `≤6 bits`). Raw distances are
  exposed read-only through `--explain` and `--json`; see *Threshold scale*.

## Anti-goals

- A fine-grained numeric scale that implies precision the hash does not have.
- A saved smart album silently matching a different set after a hash
  algorithm or width change.
- A `like:` term that breaks when its reference photo is deleted, moved or
  re-imported. Tags follow content; so must this.
- Any per-photo lookup during evaluation. Reference resolution happens at parse
  time, once.

## Constraints

- OQL is a closed boolean language over per-photo facts, parsed against a
  `Vocabulary` with no I/O, formatted canonically (`parse(format(t)) == t`),
  stored as JSON of ids, and evaluated by `oql::matches(root, photoTags, ctx)`
  which today sees only a photo's tag ids (`src/oql.h`).
- Predicate keys are the closed table `oql::syntax::kPredicates`
  (`src/oqlsyntax.h`), written as "the one place to extend".
- `photos.hash` is a SHA-256 of the content (bare hex), or `s1:<hex>` for the
  sampled scheme on files over 32 MiB (`Database::hashFile`). It is the stable
  identity of a photo; `idx_photos_hash` indexes it.
- Schema is versioned (`kSchemaVersion`, currently 18). Column additions are
  additive migrations; worker-side backfills follow the `taken_at` and
  width/height pattern in `LibraryWorker` ("Preparing library…").
- Rescan detects in-place edits (hash change → `supersedeHash`, `setPhotoHash`,
  `setPhotoDimensions`) in `libraryworker.cpp`. Trash undo restores a row from
  a `PhotoRowSnapshot` without a disk read.
- `ThumbnailProvider::makeThumbnail` decodes with `setAutoTransform(true)` and
  caches an aspect-preserving JPEG (quality 85) keyed on path, mtime and box
  size. The cached file is the whole frame; square cropping is display-only.
- Videos are seen through one ffmpegthumbnailer frame.

## Approaches considered

### Threshold scale

**A. Percent similar**, `like:x@90`, as `100 × (1 − d/64)`. Self-explanatory
and what a slider shows. Rejected: a 64-bit hash has 65 distances, the same
image re-encoded moves 1–3 bits at random, so only about ten settings are
distinguishable and only four or five mean different things to a person.
Unrelated pairs center on 50 %, so the whole useful range is 75–100. And the
number welds a saved query to this hash at this width.

**B. Raw Hamming distance**, `like:x@6`. Honest and conventional in the pHash
literature. Rejected for the same stability reason, and because small-is-closer
inverts intuition.

**C. Named tiers (chosen).** `same`, `near`, `close`, `related`, `loose`. Each
maps to a maximum distance in code. Matches the information the hash actually
carries, reads naturally, completes in the shell, and lets the distances be
retuned (or the hash replaced) without touching anyone's smart albums. Cost:
less knob-feel; a five-stop popover instead of a smooth slider.

### Reference identity

**A. Path.** Breaks on move, contradicts content-addressed tagging. Rejected
as the stored form; accepted as a CLI input convenience.

**B. Photo id.** Opaque, dies on re-import. Rejected.

**C. Content-hash prefix (chosen for the text form)**, `like:3fa9c2`. Ugly but
consistent with how the app identifies content, survives moves and
re-import, and the GUI pairs it with a thumbnail.

**D. The fingerprint itself (chosen for the stored form)**, `like:#<16 hex>`.
A term that carries its own fingerprint needs no lookup at evaluation time,
never goes Missing, and is portable between libraries. The text form prefers
C when the photo is still in the library and falls back to D when it is not.

### Fingerprint

**pHash (chosen)**: grayscale, 32×32, 2-D DCT, low-frequency 8×8 block minus
DC, median threshold, 64 bits. About sixty lines, no dependency, and the one
whose conventional thresholds the tiers are built on. **dHash** is simpler and
noticeably worse in the loose tiers. **256-bit pHash** (16×16 block) is finer
at four times the storage; not needed when the threshold is tiered, and easy
to revisit since the JSON records the content hash the fingerprint came from.

### Crops

Hash the **full frame squashed to 32×32** (standard). Hashing a center square
instead would fix one case (a centered square crop) and pay for it everywhere:
edge-different photos collide, a 16:9 frame is judged on 56 % of its pixels,
and the tiers lose their calibration. Crop tolerance comes instead from
storing a small *set* of fingerprints per photo, the full frame plus its
mirror and four centered windows (see *Fingerprint set*), for 40 extra bytes a
photo. Because every photo carries the set, a crop is found from its original
and the original from its crop.

### Color

A later color fingerprint (coarse hue histogram or per-channel mean grid)
would be a second column beside `phash`, with tiers defined over the pair of
distances. Not built now; designed for by keeping tiers as words.

### Cost, measured

Measured on 12 MP JPEGs averaging 2.3 MB, Qt 6.12, a 4-core container
(sources: a Qt program timing each step; the app's own import timed by
polling the database):

| step | per file |
|---|---|
| import today through the app (row, SHA-256, dimensions), warm cache | 4 ms |
| scaled decode to a 320 px box | 29 ms |
| full-frame pHash | 0.45 ms |
| the five extra fingerprints | 1.5 ms |
| loading a cached 320 px thumbnail instead of decoding | about 2 ms |

The decode is the whole cost and is needed for even one fingerprint; the
other five add 5 %. Import today never decodes (it reads bytes for the hash
and the header for the size), so fingerprinting is a new cost, not a small
addition. For 20k photos: import today is 1.5 min warm, 2 to 3 min on a cold
SATA SSD; a 4-thread fingerprint pass is about 2.5 min of CPU on top. Hence
the two decisions below: store the set (its marginal cost is noise) and run
the pass deferred and multi-threaded (so import time and responsiveness are
unchanged). On the same images the set earns its keep: a centered square crop
is 17.5 bits from the full-frame hash but 0.3 from the square window; a
mirrored copy is 30.8 bits (random) from the full frame and 0 from the mirror
window; a JPEG quality-50 re-encode is 0.3 bits.

## Decisions

### Storage

- Schema bumps to 19, additive, no backup: `photos.phash INTEGER`, the
  full-frame fingerprint as its signed 64-bit reinterpretation, and
  `photos.phash_set BLOB`, the other five fingerprints as 40 bytes of
  big-endian `quint64` in the fixed order of *Fingerprint set*. `phash` is a
  column of its own so the later sort-by-similarity and any clustering can
  read one integer without unpacking a blob. `NULL` = not yet computed.
- `phash = 0` with `phash_set` NULL is written when the pixels cannot be
  decoded, so the pass does not retry forever. A real all-zero pHash would
  need every AC coefficient equal to the median, i.e. a flat image, whose
  fingerprint is noise anyway. Rescan's retry of unreadable rows (the
  `width = 0` pass) also retries `phash = 0` rows whose file exists.
- `PhotoRowSnapshot` carries both columns so trash undo restores them without
  a decode.
- Nothing is written to sidecars or `content_tags`. The fingerprint is
  derived data, recomputable from the file.

### Fingerprint modules

Two new modules, split by dependency, since hashing needs Qt Gui (a `QImage`)
while OQL evaluation in `omapic-core` must not:

- `fingerprint.h/.cpp` (core, no GUI or database dependency, like
  `autotags.h`): the six-slot fingerprint set with a count (1 for a `#`
  literal, 6 when complete), the five tiers with their maximum distances and
  display names, `int distance(quint64, quint64)` (popcount of the XOR), the
  tier rule of *Fingerprint set* below, pack/unpack of the 40-byte blob, and
  the 16-hex literal helpers.
- `perceptualhash.h/.cpp` (app and test library, needs Qt Gui):
  `quint64 hash(const QImage &)` — takes any image at least 128 px on the
  short side with orientation already applied; converts to luminance,
  smooth-scales to 32×32, DCTs, thresholds — and `hashSet(const QImage &)`,
  the six fingerprints computed from one decoded image, plus decoding a
  library file for fingerprinting as described next.
- `thumbcache.h/.cpp` (core): the thumbnail cache key and directory, extracted
  from `thumbnailprovider.cpp` so the provider and the fingerprint decode
  share one implementation.

Hash input: the cached thumbnail when one exists and is at least 128 px on
the short side (whole frame, orientation applied, about one bit of JPEG
noise), else a downscaled decode of the original the way `makeThumbnail`
does it. Thumbnail requests snap to a ladder of 384, 768 and 1024 px boxes,
so a 384-box thumbnail drops below 128 px on the short side only past a 3:1
aspect ratio; the fallback is for panoramas and an empty cache. Videos: the
ffmpegthumbnailer frame.

### When the fingerprint is (re)computed

Fingerprinting is **never inline with import or rescan**. Import reads bytes
and headers only and stays as fast as it is; fingerprints come from one
deferred worker pass, `fingerprintPass()`, that runs:

1. At open, queued on the worker behind the migration backfills, the launch
   rescan and the hash resample, requested only when there is a backlog. It
   reports in the non-blocking status bar under its own label
   ("Fingerprinting photos…"), the pattern of "Optimizing media hashes…",
   never under the modal "Preparing library…", so the gallery stays usable
   while it runs.
2. After every import and every rescan, queued on the worker behind them
   and reporting in the status bar the same way. A pass with nothing to do
   exits at once, so the unconditional request costs one count query.
3. Over `photos WHERE phash IS NULL AND (width IS NULL OR width > 0)`,
   decoding on a thread pool sized to the cores (the thumbnail provider's
   pattern) and writing results in batches on the worker. The gallery stays
   usable; a `like:` query before it finishes sees the photos done so far,
   and the CLI says how many are pending.

Fingerprints are written through one routine,
`setPhotoFingerprints(photoId, set)`, by the pass and by one other caller:
Find similar on a photo the pass has not reached yet computes that photo's
set on the spot and writes it, because the parser reads the reference set
from the row on every parse. Every other path only makes rows eligible for
the pass or restores them:

- In-place edit (the rescan branch where the content hash changed) sets both
  columns NULL; the pass that follows the rescan recomputes them.
- Trash undo restores both columns from the snapshot.
- Rescan's retry of `phash = 0` rows whose file exists resets them to NULL
  for the pass.

Relocation and duplicate collapse need nothing: same content, same
fingerprints. A cold-disk note: the pass re-reads files import just read,
which on a spinning disk roughly doubles the pass. That is accepted in return
for an import whose duration and responsiveness do not change.

### Language

**Key.** `like` joins `kPredicates`. As with the other keys, a tag literally
named `like:…` must be quoted.

**Reference forms**, tried in this order:

| text | resolves to |
|---|---|
| `like:3fa9c2` | the library photo whose content hash starts with the prefix; at least 6 hex characters; must be unique. Matched against the hex part of the stored hash, so a sampled `s1:<hex>` hash is found by its hex too, and the formatter emits the hex part only |
| `like:#a3f09c1e5b2d7f40` | a literal 64-bit fingerprint, exactly 16 hex characters |
| `like:"<path>"` | a photo by path: the library row if there is one, else the file fingerprinted on the fly (CLI only; see *Vocabulary*) |

An unknown or ambiguous prefix is an error with the usual caret: "Unknown
photo 3fa9c2" with the nearest prefixes as suggestions, or "Ambiguous photo
3fa9c2: matches 3 photos, use more characters" listing them. Never a silent
fallback.

A prefix that resolves to a photo whose fingerprints are still pending is
not an error: the term parses, carries an empty set and matches nothing
until the pass reaches that photo, so a smart album saved mid-pass still
loads. `--explain` and the builder's popover count line say "reference has
no fingerprint yet".

**Tiers.** `@<tier>` after the reference, default `near` when omitted.

| tier | max differing bits | what it finds |
|---|---|---|
| `same` | 2 | the same picture: re-encodes, resizes, format conversions |
| `near` | 5 | near-duplicates: light retouching, slight color work, the adjacent burst frame |
| `close` | 9 | edits of this photo: crops, watermarks, filters, heavy grading, a black-and-white version |
| `related` | 13 | a different shot of the same subject or composition |
| `loose` | 18 | a passing resemblance, for exploration |

The distances are constants in `fingerprint.h`, tuned for 64-bit pHash and
free to change. Under a binomial model of independent bits, a 50k-photo
library produces about 1 false `related` match per 20 libraries and about 15
false `loose` matches, which is why `loose` is the ceiling. An unknown tier is
an error listing all five.

**Node.** `NodeKind::Similar` with:

- the reference fingerprint set, full frame first; a `#` literal carries only
  the full frame;
- `Tier tier`;
- `QString contentHash` — the photo it came from, empty for a `#` literal;
- `name` — a display label (the file name at creation), never authoritative.

Equality compares the full-frame hash and `tier` only: the
other five are tolerance data, recorded like the names on tag leaves, never
identity. `span` as usual. `isLeaf()` holds.

**Vocabulary.** The abstract class gains:

- `resolvePhotoPrefix(prefix) → {status: unique | none | ambiguous, contentHash, set, name, candidates}`;
- `photoByHash(contentHash) → {found, set, name}` for the formatter and the
  chip's thumbnail;
- `uniquePrefix(contentHash, minLen) → QString`, the shortest prefix of at
  least `minLen` hex characters that no other photo shares, for the formatter;
- `resolvePhotoPath(path) → same shape as the prefix result`, default
  implementation returns `none`.

These are answered from the database, not from a table in memory.
`Library::vocabulary()` is built afresh on every parse (the builder parses
per keystroke through `queryMatchCount`), and `Database::fillVocabulary`
loads tags, aliases, albums and categories only; copying every photo's hash
and 48-byte set into it per keystroke would be a full-table scan each time.
Instead the app's vocabulary holds a reference to the open `Database` and
answers the three photo lookups with range queries on `idx_photos_hash`
(`hash >= ? AND hash < ?` over the hex prefix, with the `s1:` form covered by
a second range), returning the handful of candidates. `MapVocabulary` keeps an
in-memory photo table (`addPhoto(contentHash, set, name)`) so tests fill it
by hand; the two implement the same interface. On-the-fly file hashing lives
only in the CLI's vocabulary; the parser stays free of I/O. *Builder's call*:
whether the database-backed vocabulary subclasses `MapVocabulary` for the
name tables or wraps it.

**Formatter.** For a Similar node whose `contentHash` still resolves, emit
`like:<prefix>@<tier>` with `uniquePrefix(contentHash, 8)` at format time;
`@near` is omitted since it is the default. Else emit
`like:#<16 hex of the full frame>@<tier>`. Round-trip holds for both forms under
the equality rule above: the prefix form re-reads the whole set from the row,
and the literal re-reads the full frame, which is all equality compares. A
`#` literal carries only the full-frame hash, so a term that loses its
reference also loses crop and mirror tolerance; `--explain` says so.

**Tokenizer.** A `like:` token is `Token::Predicate` with `name = "like"`,
`value = <prefix or literal>`, plus new fields `tier` and `contentHash` so the
builder can draw a thumbnail. Unresolvable text is an Unknown token with its
span, as today.

**JSON.** `{"k":"like","ph":["<16 hex>", …],"t":"close","h":"<content hash>","n":"IMG_1.jpg"}`.
`h` and `n` are recorded, never authoritative, for the same reason tag leaves
record names. If the hash algorithm ever changes, a migration re-derives `ph`
from the photo `h` names where it still exists.

**Maintenance.** `markMissing`, `replaceTagId` and `referencedIds` ignore
Similar nodes; there is nothing to go missing.

### Fingerprint set

Every photo stores six fingerprints, computed from one decoded image, in
this fixed order:

1. full frame (`phash`; what `same` and `near` use);
2. horizontal mirror;
3. center square;
4. center 4:5 window;
5. center 16:9 window;
6. an 85 % centered inset (sheds a border or frame).

A `like:` term carries the same six for its reference: read from the row
when the term is made from a library photo (Find similar, a typed or pasted
prefix), or computed on the fly for a file outside the library (the CLI path
form). A `#` literal carries the full frame only.

Evaluation: `same` and `near` compare the reference's full frame against the
photo's full frame, so a crop or mirror is never reported as the same
picture. `close` and outward take the minimum over the reference's six
against the photo's full frame **and** the reference's full frame against the
photo's six: eleven popcounts, covering both directions. A library photo that
is a centered crop of the reference matches through the reference's windows;
the uncropped original of a cropped reference matches through the original's
windows. Off-center crops are not covered and are not promised.

### Evaluation

- `oql::matches` gains an overload taking a `PhotoFacts { const QSet<int>
  &tags; const FingerprintSet *fingerprints; }` (null when not yet computed).
  The existing tag-set signature forwards with a null set, so tests and
  hand-built callers still compile, but a site left on it evaluates every
  `like:` term as false with no warning. Each of the thirteen production
  sites therefore switches to `PhotoFacts`, and a test covers one query
  through each surface:
  - `PhotoFilterModel::filterAcceptsRow`, three calls (album gate, sidebar
    selection, applied Advanced query);
  - `Library::albumTiles`, three calls (album counts and thumbnails for the
    Albums view);
  - `Library::albumSlideshowSources`, `Library::advancedScopeIds`,
    `Library::queryMatchCount` (the builder's live count), one call each;
  - `Library::tagScopeIds` (sidebar narrowing), two calls (the applied
    Advanced query and the album gate);
  - `cli.cpp` `resolveQuery` and the smart-album counts in `omapic albums`,
    one call each.
- A Similar node matches when the photo has fingerprints and the tier's
  minimum distance (above) is within its maximum.
  A photo with no fingerprint yet never matches (and so always matches
  `-like:…`); the backfill is fast and the CLI notes how many are pending.
- `EvalContext` is unchanged.
- `Photo` gains its fingerprint set, filled by `loadPhotos` for GUI and CLI
  alike; `PhotoModel` gains a role for it. `PhotoFilterModel`
  reads the role only when the active trees contain a Similar node — a flag
  computed when a query is set (`oql::usesSimilarity(root)`), so ordinary
  filtering pays nothing.
- CLI `resolveQuery` passes the set from the `Photo` rows it already loads.

### UI

**Entry point.** A "Find similar…" item in the grid's photo context menu
(`photoMenu` in `Main.qml`), and nowhere else in this change: the viewer and
slideshow menus, the triage view and the details panel are left alone. It
builds the term from the photo's stored fingerprint set (computing it on the
spot if the pass has not reached that photo yet) and applies it through
`setAdvancedQuery` with the text `like:<prefix>` at the default tier. No
dialog opens: the gallery narrows and the existing Advanced strip above the
photos shows the query, with its Edit… button opening the builder on it and
its ✕ clearing it, exactly as for any applied query. An Advanced query that
was already applied is replaced. Changing the tier, adding terms and Save as
smart album all happen in the builder reached through Edit….

**Chip.** A `like:` chip reads like its text form, `like:3fa9c2@close`, the
same prefix and tier the formatter writes (the tier shown even when it is the
default `near`, so the chip always says what it does), followed by a small
thumbnail of the reference. The thumbnail at chip size is too small to identify a
photo on its own; the prefix is what the user can carry into Text mode, the
CLI or a smart album, and showing it on the chip teaches that. The thumbnail
is looked up by content hash; when the photo is gone the chip shows a generic
icon and the `#` literal, with the recorded file name as a tooltip. Hovering
the chip shows a larger preview and the file name.

*Layout.* One pill, the existing 24 px chip in `QueryBuilder.qml`, read left
to right: the negation mark when negated, then one label, then the thumbnail
as a trailing element. The composer's chips have no icon today (the `Chip`
component is a centered label; the automatic-tag icon lives on sidebar and
picker chips), so the thumbnail is a new element, not a reuse of a slot. The
label starts after the usual 7 px left padding, in the same 12 px monospace
run as every predicate chip, with key, prefix and tier as one piece of text,
not separately styled parts; `album:Trip` is one label and so is this. The
thumbnail follows 4 px after the label: 16 px square, center-cropped as the
grid crops, 2 px corner radius, inset 6 px from the pill's right end (at that
inset a 16 px square clears the pill's curved end; an 18 px square would
not). Width is label plus 7 + 4 + 16 + 6 px. The thumbnail is informative,
not interactive: it is part of the chip's hit area, never a second click
target inside a 24 px pill.

*Click rule.* A like: chip behaves like every other chip first: click selects
it, Shift+click extends the selection, `-` on the selected chip toggles NOT,
Backspace turns it back into text. Enter keeps its existing meaning (with a
selection it clears the selection). The tier popover opens from a second
click on the already selected chip, or from `@` while it is selected, the
same key-on-selected-chip idiom as `-` for NOT; it never opens on the first
click, so the chip does not behave unlike its neighbors. The
popover shows five rows, the current one marked, the live match count under
them. Each row pairs the tier word with a short detail in the register of the
builder's existing predicate rows ("in Favorites", "taller than wide"); the
longer descriptions in the tier table are for the README, not the UI:

| tier | detail |
|---|---|
| `same` | re-encodes and resizes |
| `near` | near-duplicates |
| `close` | crops and edits |
| `related` | same scene, different shot |
| `loose` | passing resemblance |

The Enter / Tab / negate / select behaviors are those of any predicate chip.

**Typing `like:` by hand.** The suggestion dropdown offers "the selected
photo(s)" when the gallery has a selection, at most five, one row per photo:
the file name with a tiny thumbnail to its right, so two photos with the
same name in different folders can be told apart and picked with the arrow
keys. Typed text keeps the rows whose file name contains it (folded, as tag
names are matched) or whose hash prefix starts with it, and pre-highlights
an exact match; matching only finds the row, and what the row commits is
always the hash prefix. Text that matches no row resolves on Tab or Enter as
a prefix or `#` literal, as before. With no selection and nothing typed, a
single hint row, "Right-click a photo and choose Find similar…". The
dropdown shows eight rows and scrolls past that, with a visible scroll bar.
After a chip exists, typing `@` offers the five tiers with the same details
as the popover, so the two paths read identically. Pasting text with a
valid prefix or `#` literal resolves like any other paste.

**Text mode** shows the canonical text as the formatter writes it.

**Smart albums** need nothing: the album stores query text, and the Albums
view already evaluates it. The smart-album editor shows the chip; the Albums
view shows no query text today and gains none here.

**Sort by similarity** (later): a `photosort::Mode::Similarity` that is
offered only when the applied Advanced query holds exactly one Similar node,
keyed on the minimum distance with the usual file-name tiebreak. Documented
here so the node design accommodates it; not built in this change.

### CLI

- `omapic query 'like:3fa9c2@close -is:fav'` works through the shared engine.
- `like:"<path>"` is accepted; a file outside the library is fingerprinted on
  the fly and the query reads as a `#` literal.
- `--explain` prints, per Similar node: the reference (file name and prefix,
  or "literal fingerprint"), the tier and its maximum distance, how many
  reference fingerprints the term carries, and how many library photos have
  no fingerprint yet.
- `--json` / `--jsonl` gain a `similarity` object per row when the query holds
  exactly one Similar node: `{"distance": 4, "tier": "near"}`. `distance` is
  the widest rule's minimum over the eleven pairs; `tier` is the tightest
  tier whose rule admits the photo, null when none does. The two are not a
  function of each other: a crop matched through a window reports a small
  distance with tier `close`, because `same` and `near` use the full frame
  only. Omitted for a photo with no fingerprints.
- `omapic predicates like` lists the three reference forms and five tiers for
  completion, and `like:` joins the key listing and the subcommand's help
  text (`cli.cpp`, "List the query predicate keys (album:, cat:, is:)").
  Shell completion after `like:` offers file paths; after `@`, the tiers.
- `omapic phash <file>…` prints the `#` literal for each file, for scripts
  that build queries.
- `--strict` treats "N photos have no fingerprint yet" as an error (exit 2),
  so a script never silently runs against a partial library.

### README

- A row in the OQL table: `like:<photo>[@tier]` with a one-line description
  and the five tiers.
- A CLI example and the `phash` subcommand.
- Under Library compatibility: the first launch after upgrading fingerprints
  every photo once in the background, reported in the status bar, on all
  cores, reading cached thumbnails where it can; the gallery stays usable and
  `like:` queries fill in as it goes. Later imports are followed by the same
  pass for the new files.

### Tests

- `tst_fingerprint`: the tier table; distance, including symmetry; the tier
  rule (`same`/`near` full frame only, `close` through the windows in both
  directions, a one-slot literal against a six-slot photo); the 40-byte blob
  packs and unpacks in order; the literal hex form round-trips.
- `tst_perceptualhash`: synthetic images (gradients, plasma, checkerboards).
  A JPEG re-encode and a 50 % resize land within 3 bits; a mirror lands far
  from the original but within `close` of the mirror reference hash; a
  centered square crop and a border crop keeping the central 80 % both land
  within `close` through the window set; two different images land past 20;
  the set order is fixed; the decode helper prefers a cached thumbnail of at
  least 128 px on the short side and skips a 4:1 panorama's 384-box one.
- `tst_oql`: parse, format and JSON round-trip for every reference form and
  tier; default tier omitted on format; the formatter's prefix lengthens when
  a second photo shares the first 8 characters; `#` fallback when the photo is
  gone; unknown, ambiguous and too-short prefixes; unknown tier lists all
  five; equality ignores name and content hash; tokenizer produces the
  predicate token with tier and content hash; `usesSimilarity`.
- Evaluation: `same`/`near` use only the full-frame hash while `close` uses
  the set; no-fingerprint photo never matches and matches the negation;
  composition with tags, NOT, OR and album references.
- `tst_perceptualhash` also: the original is found from the square crop and
  from the 80 % crop at `close` through the original's windows (the reverse
  direction).
- Database: upgrade to v19 adds both columns; the pass query skips
  `width = 0`; `setPhotoFingerprints` round-trips the signed integer and the
  blob; snapshot restore carries both; in-place edit nulls them and the
  following pass refills them; import inserts rows with NULL fingerprints and
  the pass that follows fills them.
- CLI: `--explain` output, `--json` similarity field, `--strict` with pending
  fingerprints, `phash` subcommand, a quoted path outside the library.
- Query builder (offscreen): Find similar applies the query without opening
  the dialog and the strip shows it; Edit… opens the builder on the `like:`
  chip; a first click only selects; a second click or `@` on the selected
  chip opens the popover, which changes the tier and the serialized text;
  Enter with the chip selected clears the selection as before; paste of a
  `#` literal.
- Vocabulary: the database-backed prefix lookup returns unique, none and
  ambiguous with candidates; a sampled `s1:` hash is found by its hex prefix;
  `uniquePrefix` lengthens past 8 when two photos share a prefix.

## Left to the builder

- Internal names, the DCT implementation (a straightforward separable
  float DCT is fine at 32×32), and whether the backfill batches commits
  (follow the dimensions precedent).
- The exact window geometry for the reference set, as long as a centered
  square crop of a 3:2 frame matches at `close`.
- Popover layout (row height, where it anchors, how the match count is
  drawn). The chip's own geometry is fixed above.
- Whether the CLI vocabulary subclasses or wraps `MapVocabulary`.
- Retuning the five distance constants after trying real libraries. The words
  are the contract; the numbers are not.
