# Perceptual similarity: the `like:` predicate

Design, 2026-12-15. Decisions below were made in conversation with the project
owner; anything marked *builder's call* is left to whoever implements it.

## Intent

Let a user ask the library for photos that *look like* a given photo, with a
graduated notion of how alike, and have the answer compose with everything
OQL can already say. The canonical uses are "find the re-encoded copies and
crops of this shot", "a smart album of every version of this picture", and
"the near-duplicates I have not yet favourited":

```
like:3fa9c2                      near-duplicates of the photo whose content hash starts 3fa9c2
like:3fa9c2@close -is:fav        its edits and crops, minus the ones already starred
beach (like:3fa9c2@related)      shots of the same scene, within the beach tag
```

Similarity here means **perceptual-hash** similarity: tolerant of scaling,
recompression, format conversion, mild colour work and, by construction,
centred crops. It does not mean semantic similarity ("other dogs"). That is a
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
- Colour sensitivity. pHash works on luminance. A second, colour fingerprint is
  a possible later addition and is designed for (see *Approaches considered*).
- Finding the uncropped original from a crop (see *Crops*).
- A numeric threshold in the syntax (`@90`, `≤6 bits`). Raw distances are
  exposed read-only through `--explain` and `--json`; see *Threshold*.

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
Unrelated pairs centre on 50 %, so the whole useful range is 75–100. And the
number welds a saved query to this hash at this width.

**B. Raw Hamming distance**, `like:x@6`. Honest and conventional in the pHash
literature. Rejected for the same stability reason, and because small-is-closer
inverts intuition.

**C. Named tiers (chosen).** `same`, `near`, `close`, `related`, `loose`. Each
maps to a maximum distance in code. Matches the information the hash actually
carries, reads naturally, completes in the shell, and lets the distances be
retuned (or the hash replaced) without touching anyone's smart albums. Cost:
less knob-feel; a four-stop slider instead of a smooth one.

### Reference identity

**A. Path.** Breaks on move, contradicts content-addressed tagging. Rejected
as the stored form; accepted as a CLI input convenience.

**B. Photo id.** Opaque, dies on re-import. Rejected.

**C. Content-hash prefix (chosen for the text form)**, `like:3fa9c2`. Ugly but
consistent with how the app identifies content, survives moves and
re-import, and the GUI hides it behind a thumbnail.

**D. The fingerprint itself (chosen for the stored form)**, `like:#<16 hex>`.
A term that carries its own fingerprint needs no lookup at evaluation time,
never goes Missing, and is portable between libraries. The text form prefers
C when the photo is still in the library and falls back to D when it is not.

### Fingerprint

**pHash (chosen)**: greyscale, 32×32, 2-D DCT, low-frequency 8×8 block minus
DC, median threshold, 64 bits. About sixty lines, no dependency, and the one
whose conventional thresholds the tiers are built on. **dHash** is simpler and
noticeably worse in the loose tiers. **256-bit pHash** (16×16 block) is finer
at four times the storage; not needed when the threshold is tiered, and easy
to revisit since the JSON records the content hash the fingerprint came from.

### Crops

Hash the **full frame squashed to 32×32** (standard). Hashing a centre square
instead would fix one case (a centred square crop) and pay for it everywhere:
edge-different photos collide, a 16:9 frame is judged on 56 % of its pixels,
and the tiers lose their calibration. Crop tolerance comes instead from
hashing the *reference* several ways at term-creation time (see *Reference
fingerprints*), which costs nothing in storage.

### Colour

A later colour fingerprint (coarse hue histogram or per-channel mean grid)
would be a second column beside `phash`, with tiers defined over the pair of
distances. Not built now; designed for by keeping tiers as words.

## Decisions

### Storage

- Schema bumps to 19: `photos.phash INTEGER`, the 64-bit fingerprint stored as
  its signed reinterpretation. `NULL` = not yet computed. Additive; no backup.
- `0` is written when the pixels cannot be decoded, so the backfill does not
  retry forever. A real all-zero pHash would need every AC coefficient equal to
  the median, i.e. a flat image, whose fingerprint is noise anyway. Rescan's
  retry of unreadable rows (the `width = 0` pass) also retries `phash = 0`
  rows whose file exists.
- `PhotoRowSnapshot` carries `phash` so trash undo restores it without a
  decode.
- Nothing is written to sidecars or `content_tags`. The fingerprint is
  derived data, recomputable from the file.

### Fingerprint module

A new core module, `perceptualhash.h/.cpp`, no GUI or database dependency
(like `autotags.h`):

- `quint64 hash(const QImage &)` — takes any image at least 128 px on the
  short side with orientation already applied; converts to luminance,
  smooth-scales to 32×32, DCTs, thresholds.
- `int distance(quint64, quint64)` — popcount of the XOR.
- `QVector<quint64> referenceHashes(const QImage &)` — the set used by a term
  (see *Reference fingerprints*).
- Formatting helpers for the 16-hex literal form.

Hash input: the cached thumbnail when one exists (whole frame, orientation
applied, one bit of JPEG noise at most), else a downscaled decode of the
original the way `makeThumbnail` does it. Videos: the ffmpegthumbnailer frame.
*Builder's call*: whether the thumbnail is looked up by recomputing its cache
key or by a small shared helper.

### When the fingerprint is (re)computed

One routine, `setPhotoFingerprint(photoId, phash)`, called from:

1. Import and rescan insert, beside `setPhotoDimensions`.
2. Backfill: a fourth worker pass after hashes, capture times and dimensions,
   over `photos WHERE phash IS NULL AND (width IS NULL OR width > 0)`, same
   progress reporting ("Preparing library…"). The gallery stays usable; a
   `like:` query before it finishes sees fewer matches.
3. In-place edit: the rescan branch where the content hash changed.
4. Trash undo: from the snapshot.
5. Rescan retry of `phash = 0` rows whose file exists.

Relocation and duplicate collapse need nothing: same content, same
fingerprint.

### Language

**Key.** `like` joins `kPredicates`. As with the other keys, a tag literally
named `like:…` must be quoted.

**Reference forms**, tried in this order:

| text | resolves to |
|---|---|
| `like:3fa9c2` | the library photo whose content hash starts with the prefix; at least 6 hex characters; must be unique |
| `like:#a3f09c1e5b2d7f40` | a literal 64-bit fingerprint, exactly 16 hex characters |
| `like:"<path>"` | a photo by path: the library row if there is one, else the file fingerprinted on the fly (CLI only; see *Vocabulary*) |

An unknown or ambiguous prefix is an error with the usual caret: "Unknown
photo 3fa9c2" with the nearest prefixes as suggestions, or "Ambiguous photo
3fa9c2: matches 3 photos, use more characters" listing them. Never a silent
fallback.

**Tiers.** `@<tier>` after the reference, default `near` when omitted.

| tier | max differing bits | what it finds |
|---|---|---|
| `same` | 2 | the same picture: re-encodes, resizes, format conversions |
| `near` | 5 | near-duplicates: light retouching, slight colour work, the adjacent burst frame |
| `close` | 9 | edits of this photo: crops, watermarks, filters, heavy grading, a black-and-white version |
| `related` | 13 | a different shot of the same subject or composition |
| `loose` | 18 | a passing resemblance, for exploration |

The distances are constants in `perceptualhash.h`, tuned for 64-bit pHash and
free to change. Under a binomial model of independent bits, a 50k-photo
library produces about 1 false `related` match per 20 libraries and about 15
false `loose` matches, which is why `loose` is the ceiling. An unknown tier is
an error listing all five.

**Node.** `NodeKind::Similar` with:

- `QVector<quint64> hashes` — the reference fingerprints (full frame first);
- `Tier tier`;
- `QString contentHash` — the photo it came from, empty for a `#` literal;
- `name` — a display label (the file name at creation), never authoritative.

Equality compares `hashes` and `tier` only. `span` as usual. `isLeaf()` holds.

**Vocabulary.** The abstract class gains:

- `resolvePhotoPrefix(prefix) → {status: unique | none | ambiguous, contentHash, hashes, name, candidates}`;
- `photoByHash(contentHash) → {found, hashes, name}` for the formatter;
- `resolvePhotoPath(path) → same shape as the prefix result`, default
  implementation returns `none`.

`MapVocabulary` gets a photo table (`addPhoto(contentHash, hashes, name)`) so
tests fill it by hand. `Library::vocabulary()` and the CLI fill it from
`photos` (hash, phash, file name) — one more column on a query they already
run. On-the-fly file hashing lives only in the CLI's vocabulary; the parser
stays free of I/O. *Builder's call*: whether the CLI subclasses
`MapVocabulary` or wraps it.

**Formatter.** For a Similar node whose `contentHash` still resolves, emit
`like:<prefix>@<tier>` with the shortest unique prefix of at least 8
characters at format time; `@near` is omitted since it is the default. Else
emit `like:#<16 hex of hashes[0]>@<tier>`. Round-trip holds under the equality
rule above. A `#` literal carries only the full-frame hash, so a term that
loses its reference also loses crop and mirror tolerance; `--explain` says so.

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

### Reference fingerprints

When a term is created from a library photo or a file, the image is in hand,
so it is hashed several ways and all of them travel in the node:

1. full frame (always first; this is what `same` and `near` use);
2. horizontal mirror;
3. centre square;
4. centre 4:5 and 16:9 windows;
5. an 85 % centred inset (sheds a border or frame).

Evaluation takes the minimum distance over the applicable set against the
photo's single stored hash. `same` and `near` compare against the full-frame
hash only, so a crop is never reported as the same picture; `close` and
outward use the whole set. A library photo that is a centred crop of the
reference therefore matches at `close` through window 3, 4 or 5. The reverse
(starting from the crop) is not found; that would need a second stored
fingerprint per photo and is a non-goal.

### Evaluation

- `oql::matches` gains an overload taking a `PhotoFacts { const QSet<int>
  &tags; quint64 phash; bool hasPhash; }`. The existing tag-set signature
  forwards with `hasPhash = false`, so every existing caller and test stands.
- A Similar node matches when `hasPhash` and `min distance ≤ tier's maximum`.
  A photo with no fingerprint yet never matches (and so always matches
  `-like:…`); the backfill is fast and the CLI notes how many are pending.
- `EvalContext` is unchanged.
- `Photo` gains `phash`; `PhotoModel` gains `PhashRole`. `PhotoFilterModel`
  reads the role only when the active trees contain a Similar node — a flag
  computed when a query is set (`oql::usesSimilarity(root)`), so ordinary
  filtering pays nothing.
- CLI `resolveQuery` passes the fingerprint from the rows it already loads.

### UI

**Entry point.** A "Find similar…" item in the photo context menu (grid,
viewer, slideshow, triage) and the details panel. It creates the term from
the photo's thumbnail, opens the Advanced query builder with the single
`like:` chip and applies it at once, so the gallery narrows and the strip
above the photos shows the chip. From there the user can add terms, change the
tier, or Save as smart album. *Builder's call*: whether it replaces or
appends to an Advanced query that is already applied; replacing is the
expected behaviour.

**Chip.** A `like:` chip reads like its text form: a small thumbnail of the
reference, then `like:3fa9c2@close`, the same prefix and tier the formatter
writes (the tier shown even when it is the default `near`, so the chip always
says what it does). The thumbnail at chip size is too small to identify a
photo on its own; the prefix is what the user can carry into Text mode, the
CLI or a smart album, and showing it on the chip teaches that. The thumbnail
is looked up by content hash; when the photo is gone the chip shows a generic
icon and the `#` literal, with the recorded file name as a tooltip. Hovering
the chip shows a larger preview and the file name.

*Layout.* One pill, the existing 24 px chip in `QueryBuilder.qml`, read left
to right: the negation mark when negated, then the thumbnail, then one label.
The thumbnail sits in the leading slot the automatic-tag chips use for their
icon: 16 px square, centre-cropped as the grid crops, 2 px corner radius,
inset 6 px from the pill's left end (at that inset it clears the pill's
curved end; an 18 px square at the usual 3 px inset would not). The label
follows 4 px after it, in the same 12 px monospace run as every predicate
chip, with key, prefix and tier as one piece of text, not separately styled
parts; `album:Trip` is one label and so is this. The right padding is the
usual 7 px. The thumbnail is informative, not interactive: it is part of the
chip's hit area, never a second click target inside a 24 px pill.

*Click rule.* A like: chip behaves like every other chip first: click selects
it, Shift+click extends the selection, `-` on the selected chip toggles NOT,
Backspace turns it back into text. The tier popover opens from a second click
on the already selected chip, or Enter while it is selected; it never opens
on the first click, so the chip does not behave unlike its neighbours. The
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

The Enter / Tab / negate / select behaviours are those of any predicate chip.

**Typing `like:` by hand.** The suggestion dropdown offers "the selected
photo(s)" when the gallery has a selection (one row per photo, thumbnail and
file name), and otherwise a single hint row, "Right-click a photo and choose
Find similar…". After a chip exists, typing `@` offers the five tiers with
the same details as the popover, so the two paths read identically. Pasting
text with a valid prefix or `#` literal resolves like any other paste.

**Text mode** shows the canonical text as the formatter writes it.

**Smart albums** need nothing: the album stores query text, and the Albums
view already evaluates it. The reference thumbnail in the album's query
preview comes from the chip rendering.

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
  exactly one Similar node: `{"distance": 4, "tier": "near"}` where `tier` is
  the tightest tier the distance satisfies, null when past `loose`.
- `omapic predicates like` lists the three reference forms and five tiers for
  completion. Shell completion after `like:` offers file paths; after `@`,
  the tiers.
- `omapic phash <file>…` prints the `#` literal for each file, for scripts
  that build queries.
- `--strict` treats "N photos have no fingerprint yet" as an error (exit 2),
  so a script never silently runs against a partial library.

### README

- A row in the OQL table: `like:<photo>[@tier]` with a one-line description
  and the five tiers.
- A CLI example and the `phash` subcommand.
- Under Library compatibility: the first launch after upgrading fingerprints
  every photo once under "Preparing library…", reading cached thumbnails where
  it can.

### Tests

- `tst_perceptualhash`: synthetic images (gradients, plasma, checkerboards).
  A JPEG re-encode and a 50 % resize land within 3 bits; a mirror lands far
  from the original but within `close` of the mirror reference hash; a 20 %
  centred crop lands within `close` through the window set; two different
  images land past 20; distance is symmetric; the literal form round-trips.
- `tst_oql`: parse, format and JSON round-trip for every reference form and
  tier; default tier omitted on format; the formatter's prefix lengthens when
  a second photo shares the first 8 characters; `#` fallback when the photo is
  gone; unknown, ambiguous and too-short prefixes; unknown tier lists all
  five; equality ignores name and content hash; tokenizer produces the
  predicate token with tier and content hash; `usesSimilarity`.
- Evaluation: `same`/`near` use only the full-frame hash while `close` uses
  the set; no-fingerprint photo never matches and matches the negation;
  composition with tags, NOT, OR and album references.
- Database: upgrade to v19 adds the column; backfill query skips `width = 0`;
  `setPhotoFingerprint` round-trips the signed representation; snapshot
  restore carries it; in-place edit recomputes it.
- CLI: `--explain` output, `--json` similarity field, `--strict` with pending
  fingerprints, `phash` subcommand, a quoted path outside the library.
- Query builder (offscreen): Find similar produces an applied `like:` chip;
  a second click on the selected chip opens the popover, which changes the
  tier and the serialized text; a first click only selects; paste of a `#`
  literal.

## Left to the builder

- Internal names, the DCT implementation (a straightforward separable
  float DCT is fine at 32×32), and whether the backfill batches commits
  (follow the dimensions precedent).
- The exact window geometry for the reference set, as long as a centred
  square crop of a 3:2 frame matches at `close`.
- Popover layout (row height, where it anchors, how the match count is
  drawn). The chip's own geometry is fixed above.
- Whether the CLI vocabulary subclasses or wraps `MapVocabulary`.
- Retuning the five distance constants after trying real libraries. The words
  are the contract; the numbers are not.
