# Color similarity: the `color:` predicate

Design, 2026-12-15. A sibling of the perceptual-similarity spec
(`2026-12-15-perceptual-similarity-design.md`, "the `like:` spec" below);
it reuses that spec's storage pass, reference resolution, chip, popover and
CLI shapes wherever it can, and says only where it differs. Decisions below
were made in conversation with the project owner; anything marked *builder's
call* is left to whoever implements it. Spelling is US throughout, as in
the app ("Favorites", "Category color"); the British forms survive only as
accepted input aliases (`colour:`, `grey`, `omapic colours`).

## Intent

Let a user ask the library for photos by **what colors cover the frame**,
with three kinds of reference and a graduated notion of how much of the
frame, composed with everything OQL can already say:

```
color:pink                        photos that are mostly pink
color:pink@accent                 photos with a pink patch that is not the main color
color:#1e1e2e@most color:teal@accent      wallpapers that already fit a dark theme with a teal accent
color:3fa9c2                      photos whose palette largely agrees with that photo's
```

Color here means **coverage**: the share of the frame whose pixels read as
a color, or as the reference photo's palette. It is a global measure, blind
to where in the frame the color sits and to what the picture is of. It is
not semantic ("warm", "moody", "autumnal"), although the name table below is
where such words could later be added as regions.

## Goals

- A new OQL predicate, `color:<ref>[@<tier>]`, with the same reach as
  `like:`: smart albums, the query builder, the Advanced strip and
  `omapic query` get it at once.
- Three reference forms with one meaning: a library photo, a color name, a
  hex color. All three reduce to a share of the frame.
- One coverage scale, `all` / `most` / `some` / `any`, that means the same
  thing whatever the reference, plus `accent` where a share can be read as a
  role (names and hex colors).
- Orthogonal to `like:`. The two compose with AND and NOT; neither changes
  the other's meaning.
- Computed in the fingerprint pass that already exists, from the image it
  already decodes; zero cost for queries that do not use the predicate.

## Non-goals

- Spatial color ("blue on top", "a red center"). The signature is a
  histogram; layout is not recorded.
- Salience. A small vivid patch is not promoted above its share; `accent` is
  defined by share alone (see *Tiers*). A color-layout or palette-with-roles
  signature could be added later and is not designed for here.
- Color inside `like:`. Not as a gate, not as a tier modifier. The one place
  color may later join `like:` is the deferred sort-by-similarity, as a
  tiebreak among equal Hamming distances, which changes ordering and never
  membership.
- Localized color names. OQL keywords are English (`is:fav`, `cat:`), and
  so are these; aliases cover the common spellings.
- Theme extraction. Aether does that; this predicate is for finding photos
  that fit a palette, not for making one.

## Anti-goals

- A color tier that silently changes what a `like:` tier finds. Whatever
  `like:…@close` matches today, it matches after this change.
- Tiers whose adjacent steps are indistinguishable in results. If `some` and
  `any` cannot be told apart on a real library, one of them goes.
- A `color:<photo>` term that breaks when its reference is deleted. The
  stored signature outlives the row, as the `like:` literal does.
- Any per-photo lookup during evaluation. References resolve at parse time.

## Constraints

Everything in the `like:` spec's *Constraints* holds, plus what that spec
built (all of it landed; the names below are the code's):

- `oql::Node` has `NodeKind::Similar`; `oql::PhotoFacts { tags,
  fingerprints }` is passed at the thirteen production evaluation sites
  (three in `PhotoFilterModel`, eight in `Library`, two in `cli.cpp`);
  `oql::usesSimilarity(root)` gates whether `PhotoFilterModel` reads the
  fingerprint role.
- `oql::Token` carries `tier` (typed `fingerprint::Tier`), `contentHash` and
  `pending` for a `like:` token; `Library::tokenizeQuery` adds `thumbPath`
  to the map QML reads.
- `Vocabulary` answers `resolvePhotoPrefix`, `photoByHash`, `uniquePrefix`
  and (CLI) `resolvePhotoPath`; `PhotoEntry` carries `contentHash`, `name`
  and the fingerprint set; `DbVocabulary` answers from the database and
  `MapVocabulary::addPhoto(contentHash, set, name)` fills the test table.
- `kSchemaVersion` is 19. `photos.phash` / `photos.phash_set` are filled by
  `fingerprintPass()` after open, import and rescan through
  `Database::setPhotoFingerprints(photoId, set)`, where an empty set writes
  the unreadable sentinel (`phash = 0`, `phash_set NULL`);
  `photosMissingFingerprints()` selects `phash IS NULL` rows that the
  dimension backfill did not find unreadable; rescan retries sentinel rows
  through `photosWithUnreadableFingerprints()` and `clearPhotoFingerprints`.
  `perceptualhash::decodeForFingerprint` yields the oriented image the pass
  hashes.
- The builder's `like:` chip, tier popover and suggestion rows
  (`Library::similarCandidates` supplies `{prefix, name, thumbPath}` for the
  selected photos), and the CLI's `--explain`, `similarity` JSON field,
  `predicates like`, `phash` and completion are the shapes to extend, not to
  duplicate.

## Approaches considered

### Inside `like:` or beside it

Folding color into `like:` was rejected. Its tiers are calibrated on the
structural distance of a gray image, deliberately so that re-encodes, grades
and black-and-white versions match at `same`, `near` and `close`. A color
gate inside it either kills those matches or needs an opt-out. And the
interesting color question runs the other way, different pictures that
share a palette, which no Hamming tier of `like:` can express. A separate
predicate gives both axes and lets AND combine them:
`like:3fa9c2@close color:3fa9c2` is "the same picture with the same palette".

### Signature

- *Chroma pHash* (a DCT hash of the a\* and b\* channels, Hamming distance,
  the existing machinery): rejected. Thresholding at the median discards the
  DC term, so it encodes where the warm and cool regions sit, not what the
  colors are; a sepia and a cyanotype of one scene hash alike.
- *Color layout* (MPEG-7 style, DCT of block means): rejected for the same
  reason; it is a layout descriptor.
- *Dominant palette with roles* (k-means into five colors, dominant and
  accent derived by weight and chroma): considered at length and set aside.
  Roles by salience answered "a pink flower on a lawn" but disagreed with the
  owner's reading of accent, which is about share ("a beige patch covering a
  fifth of a white room is an accent"). With share as the definition the
  histogram already answers it, and the palette is not needed.
- *Histogram in a perceptual space*: chosen. Global, so robust to crops,
  mirrors and resizes without a window set; cheap to compare; and a color
  name or a hex color is naturally a weighting over its bins.

### Tier axis

Coverage won over roles. "Mostly pink", "some pink" and "any pink" are how
people describe a frame; `dominant` is "most" said differently, and `accent`
is "some but not most". The owner's decision: all / most / some / any as the
main axis for every reference, `accent` as an extra word for names and hex
colors. Roles were considered for photo references ("same dominant color
as that photo") and rejected: that is a question about a color, not about a
photo, and the builder answers it by offering a selected photo's own colors
as hex swatches.

### Cost, estimated

Not measured; the plan measures it before the pass is widened. From the
`like:` spec's figures (12 MP JPEGs, 4 cores): the scaled decode is 29 ms a
file and is the whole cost; a histogram over the same 32×32 image the pHash
uses is about a thousand color conversions and bin updates, well under the
0.45 ms of the pHash itself. So on a fresh import the signature is noise on
top of the fingerprint pass. The real cost is the **upgrade**: a library
with pHashes and no signatures must decode every photo once more, about the
same 2.5 min of CPU for 20k photos as the first fingerprint pass. Thumbnails
cached before this change cannot stand in for that decode (see *Color
management*), so the upgrade pays the full price once; later passes read
converted thumbnails where they exist (about 2 ms a file). That is accepted
for the same reasons the first pass was: deferred, multi-threaded, non-modal.

## Decisions

### Signature

The **color signature** of a photo is a histogram over a fixed set of bins
in OKLCH (lightness, chroma, hue), one byte per bin, the bytes summing to
255 (±rounding). OKLCH rather than HSL because lightness there is comparable
across hues: in HSL a pure yellow and a pure blue share a lightness of 0.5
and look nothing alike in brightness, which would put "dark" and "light"
regions in the wrong place for half the wheel.

Bin layout, a starting point and *builder's call* within these constraints:

- chromatic bins: 12 hue sectors × 2 chroma bands (medium, high) × 3
  lightness bands = 72;
- achromatic bins: 5 lightness bands for pixels below the chroma floor = 5;
- so 77 bins, 77 bytes. Between 64 and 96 bins is the intended range; the
  count is a constant (`kBins`) that the literal form below depends on.

Binning is **soft**: each pixel spreads its weight over the two nearest bins
on each axis in proportion to distance, so a hue on a sector edge does not
flip between bins under a one-step shift of white balance. The chroma floor
is a constant, applied before hue is consulted: a pale warm gray is gray,
whatever its hue angle says.

Input is the oriented image `decodeForFingerprint` already produces, scaled
to 32×32 the way the pHash path does (the same smooth downscale, so the two
products see the same pixels). A video is seen through its one
ffmpegthumbnailer frame, as for pHash: one frame is a weak palette for a
clip, and that is accepted so that `color:` treats videos as every other
predicate does rather than silently leaving them out. Unlike hashes,
histograms average, so a later change could sum several frames into one
signature; that is noted under *Left to the builder* and not built here.
Names and photos must share one space: the name table below is defined in
the same OKLCH coordinates the bins use.

### Color management

Nothing in the decode path touches `QColorSpace` today: a file with an
embedded profile is read as raw sRGB numbers. pHash never noticed, because
luminance barely moves. A color histogram does notice: iPhone photos are
Display P3, and read as sRGB their reds and greens sit at the wrong chroma,
sometimes under the wrong name. So the signature is always computed in
sRGB:

- `decodeForFingerprint` converts the decoded image with
  `convertToColorSpace(QColorSpace::SRgb)` when its `colorSpace()` is valid
  and not already sRGB, before anything is hashed or binned.
- `makeThumbnail` does the same before writing the cache, so a cached
  thumbnail is sRGB whatever the source was. This also fixes the grid and
  the viewer, which draw thumbnails through Qt Quick and apply no profile
  either.
- The thumbnail cache key gains a version so that thumbnails written before
  this change are not trusted: they regenerate on demand for display, and
  the fingerprint pass decodes the original where no converted thumbnail
  exists yet. A thumbnail with no profile information is treated as sRGB, as
  it always was.

### Storage

- Schema bumps by one, additive, no backup: `photos.color_sig BLOB`, `kBins`
  bytes, `NULL` = not yet computed.
- **Unreadable sentinel.** A zero-length blob means the pixels could not be
  decoded for the signature, the color twin of `phash = 0` with `phash_set`
  NULL. The two sentinels are written together when a decode fails in the
  pass, and the color one alone when a row already has a pHash (an upgraded
  library) and its file has since become unreadable. The pass skips rows
  carrying either sentinel, as it skips `width = 0` rows today, so nothing
  is retried forever; rescan's retry of unreadable rows
  (`photosWithUnreadableFingerprints`) covers both sentinels and
  `clearPhotoFingerprints` nulls all three columns.
- `PhotoRowSnapshot` carries the column; trash undo restores it without a
  decode. In-place edit nulls it with the pHash columns
  (`clearPhotoFingerprints`). Relocation and duplicate collapse need nothing.
- Nothing is written to sidecars or `content_tags`.

### Modules

- `color.h/.cpp` (core, no GUI or database dependency, beside
  `fingerprint.h`): `Signature` (`quint8 bins[kBins]`, `isNull()` for the
  not-yet-computed and sentinel cases alike), the bin geometry (the OKLCH
  center of each index, used by the name table, the hex form and the
  swatches), the coverage tiers with their thresholds, names and details,
  the name table with regions and aliases, `Weights` (a `float[kBins]`
  membership vector), `share(const Signature &, const Weights &)` (the dot
  product, scaled to 0–1), `intersection(const Signature &, const Signature
  &)` (the sum over bins of the smaller share, 0–1), the tier rule over a
  share, the literal hex helpers, `weightsForName` and `weightsForHex`, and
  `topColors(const Signature &, int n)` for the builder's swatches, with
  `toSRgbHex(L, C, h)` behind it: a high-chroma bin center can lie outside
  sRGB, so a swatch is gamut-mapped before it becomes hex (*builder's call*,
  preferably by reducing chroma at constant lightness and hue until the
  color is in gamut, the usual OKLCH approach; a hand-checked table of one
  hex per bin is the fallback), and each name's representative swatch goes
  through the same mapping. OKLab conversion is a dozen lines of arithmetic;
  no new dependency.
- `perceptualhash.cpp` gains `color::Signature signature(const QImage
  &oriented)`, so the pass computes both products from one decode. It is the
  only Gui-dependent piece.

### When the signature is (re)computed

Inside `fingerprintPass()`, never inline with import or rescan. The pass's
selection widens to rows missing either product (`phash IS NULL OR color_sig
IS NULL`, minus rows carrying either sentinel or `width = 0`), and for each
row it computes whichever is missing from one decode and writes through
`setPhotoFingerprints(photoId, set, signature)`, which gains the third
argument; `missingFingerprintCount()` counts rows missing either product,
so the status bar and the CLI's pending count keep one meaning. On a library
upgraded from schema 19 every photo is decoded once more to fill the new
column; the pHash is not recomputed or rewritten. The status-bar label stays
"Fingerprinting photos…". Find similar and Similar colors on a photo the
pass has not reached compute both products on the spot, as Find similar does
today.

### Language

**Key.** `color` joins `kPredicates` as `Predicate::Color`. `colour` is a
second table entry mapping to the same `Predicate`, accepted on input by the
same longest-match lexing; the formatter and the tokenizer's `name` always
say `color`, and the alias is left out of the key listing (`omapic
predicates`), the builder's predicate rows and completion. As with the other
keys, a tag literally named `color:…` or `colour:…` must be quoted.

**Reference forms**, tried in this order:

| text | resolves to |
|---|---|
| `color:pink` | a color name from the table below, or one of its aliases, case-insensitive |
| `color:#e75480`, `color:#e58` | a hex color, 6 or 3 hex digits after `#` |
| `color:3fa9c2` | the library photo whose content hash starts with the prefix; the `like:` rules (at least `kLikeMinPrefix` hex characters, unique, sampled hashes by their hex part) |
| `color:#<2·kBins hex>` | a literal signature, exactly `2·kBins` hex characters, what the formatter writes when a photo reference is gone |
| `color:"<path>"` | a photo by path, CLI only, the `like:` path rule |

A name wins over everything, so a color name can never be mistaken for a
hash prefix (no name or alias is spelled in hex digits; a new one must not
be). After `#`, the digit count decides: 3 or 6 is a color, `2·kBins` is a
signature literal, anything else (16, the `like:` literal's length, included)
is an error naming both lengths. An unknown word is "Unknown color <word>"
with the nearest names as suggestions; an unknown or ambiguous prefix uses
the `like:` messages.

A photo reference whose signature is still pending parses, carries a null
signature and matches nothing until the pass reaches it, with the same
"reference has no fingerprint yet" wording as `like:`, since one pass fills
both.

**Tiers.** `@<tier>` after the reference, default `most` when omitted.

| tier | share of frame (starting thresholds) | photo reference | name or hex |
|---|---|---|---|
| `all` | ≥ 0.8 | the same palette in the same proportions | the frame is that color |
| `most` | ≥ 0.5 | shares most of its palette | mostly that color |
| `some` | ≥ 0.15 | overlapping palettes | a clear area of it |
| `any` | ≥ 0.05 | a passing color resemblance | a visible trace of it |
| `accent` | ≥ the band's lower edge (`some`, or `any`; see *Left to the builder*) and < `most` | not offered | a patch of it that is not the main color |

The four coverage tiers nest. `accent` is a band: the color is present at a
visible share without being what the frame is mostly made of. The words are
the contract; the thresholds are constants in `color.h`, free to change.
`@accent` after a photo reference or a literal is a parse error listing the
valid tiers; an unknown tier after a name or hex lists all of them.

*Calibration gate.* The thresholds above are starting points and are not
fixed until they pass a measurement on a real library of reasonable size
and variety (not the synthetic test sets). The `like:` spec justified its
ceiling with a binomial false-match estimate; histogram overlap has no such
closed form, so it is measured instead. Two distributions are collected:
the intersection score over ten thousand random photo pairs, which is the
background level for photo references, and each name's share across every
photo, which is the background for names. The thresholds must then satisfy
two rules, checked per reference kind:

1. **Adjacent tiers are distinguishable.** For a random reference, each
   tier matches at least twice as much of the library as the tier above
   it.
2. **The loosest tier still excludes most of the library.** `any` matches
   less than half of an unrelated library for a random reference.

A tier that cannot meet the rules for a reference kind is **dropped for
that kind**, never rescued by moving its number: dropping is visible and
explainable, while a shifted threshold makes one word mean different
shares for different references, which the single scale exists to avoid.
The expected outcome is all tiers surviving for names and hex, whose
background sits near zero, and possibly `any` and `some` falling away for
photo references. The popover lists tiers per reference and the parser
already rejects a tier a reference does not take, so the UI and the
language absorb either outcome. The measurement scripts and the resulting
distributions are committed beside the plan as calibration notes, so a
later retuning starts from data.

**Color names.** The eleven basic color terms plus three that photo
libraries lean on. Each is a soft region in OKLCH, not a point and not a
hue: pink and red share a hue and differ in lightness and chroma; brown is
dark orange; beige is light, low-chroma orange. The names form a
**partition of unity** over the bins: the table defines each name's core, a
center and extents in OKLCH, and the membership of a bin in a name is
derived by a soft nearest-core rule and then normalized per bin so that the
memberships of all names sum to 1 for every bin. A bin at a core belongs
wholly to that name; a bin between two cores splits between them. Nothing
is nobody's: the hues between green and teal, or teal and blue, belong to
their neighbors in proportion. Consequences the rest of the design relies
on: a pure pixel of a color scores 1 for its name, so the thresholds mean
what they say; a photo's shares across the names sum to 1, so `omapic
colors` adds up to 100 and `accent` is a share of something whole; and
every bin has a name for `topColors` to show. Low chroma overrides hue:
below the chroma floor the partition is over `black`, `gray` and `white`
alone, by lightness.

| name | aliases | region (sketch; the table in `color.h` is the truth) |
|---|---|---|
| `red` | | hue 20–40, high chroma, medium lightness |
| `orange` | | hue 50–80, high chroma, medium to high lightness |
| `yellow` | | hue 90–110, medium to high chroma, high lightness |
| `green` | | hue 130–160 |
| `teal` | `cyan`, `aqua`, `turquoise` | hue 180–210 |
| `blue` | `navy` for the dark band | hue 240–280 |
| `purple` | `violet` | hue 290–320 |
| `pink` | `magenta` for the high-chroma band | hue 330–15, medium chroma, high lightness |
| `brown` | | hue 50–80, low to medium chroma, low lightness |
| `beige` | `tan`, `cream` | hue 60–90, low chroma, high lightness |
| `gold` | | hue 80–95, high chroma, medium lightness |
| `black` | | achromatic, low lightness |
| `gray` | `grey` | achromatic, medium lightness |
| `white` | | achromatic, high lightness |

The formatter writes the canonical name, never an alias. Hue angles are OKLCH degrees and
are sketches; the regions are calibrated against the XKCD color survey
centroids and a hand-labeled sample from a real library before the
constants are fixed. Skin, sand and sunsets sit on the pink / orange / beige
boundaries and will match two names at once at lower tiers; that is accepted
and documented.

**Hex colors** are a weighting of their own, outside the partition: a soft
falloff in OKLab around the point, 1 at the point and decaying with
distance, with a scale constant. The constant is **not** "the same color to
the eye". A photo of a wall painted that color spreads its pixels across
lighting, shadow and JPEG noise, and a radius that tight would leave most of
them outside; `color:#1e1e2e@most` would then match no real photo. The scale
is calibrated to a target instead: a synthetic lit wall (a flat color with a
lightness gradient and noise across it) and a handful of real photos of
painted surfaces must clear `most` for their color's hex. The falloff is
not tiered; two axes at once (closeness and coverage) is where this stops
being explainable, and a wider net is what the names are for.

**Node.** `NodeKind::Color` with:

- `ColorRef ref` — `{ kind: Name | Hex | Photo | Literal; QString text
  (the canonical name, the hex as `#rrggbb`, or empty);
  color::Signature signature (Photo and Literal only) }`;
- `color::Tier tier`;
- `QString contentHash` and `name` for the Photo kind, recorded like the
  names on tag leaves, never authoritative.

Equality compares `ref.kind`, `ref.text`, the signature bytes and `tier`;
`contentHash` and `name` are not identity. `span` as usual; `isLeaf()` holds.
For Name and Hex the membership `Weights` are derived from the ref at parse
time and cached on the node, never serialized; Photo and Literal carry the
signature itself and need no weights (see *Evaluation*).

**Vocabulary.** No new lookups: photo references use `resolvePhotoPrefix`,
`photoByHash`, `uniquePrefix` and `resolvePhotoPath`. `PhotoEntry` gains the
color signature beside the fingerprint set, `DbVocabulary` reads the new
column in the same range queries, and `MapVocabulary::addPhoto` gains a
signature argument (defaulting to null) so existing tests still compile.
Names and hex colors need no vocabulary; they resolve from the table in
`color.h`.

**Formatter.** Names format as `color:<name>`, the canonical name in
lower-case, an alias replaced by its name. Hex formats as `color:#rrggbb`
lower-case, 3-digit input expanded. A photo reference formats as
`color:<prefix>@<tier>` with `uniquePrefix(contentHash, kLikeFormatPrefix)`
while the row resolves, else `color:#<2·kBins hex>` from the stored
signature. `@most` is omitted. Round-trip holds under the equality rule: the
prefix re-reads the signature from the row, the literal re-reads it from the
text, and names and hex re-derive their weights.

**Tokenizer.** `Token::Predicate` with `name = "color"`, `value` = the
reference text as formatted, `contentHash` and `pending` as for `like:`,
plus two additions: the tier, and `swatch` (`#rrggbb`, the representative
color of a Name or Hex ref; empty for Photo and Literal). The existing
`tier` field is typed `fingerprint::Tier`; *builder's call* whether a
`color::Tier` field is added beside it or `tier` becomes the tier's word
for both predicates, which is what QML reads anyway. `Library::tokenizeQuery`
passes `swatch` through and fills `thumbPath` for a Photo ref as it does for
`like:`.

**JSON.** `{"k":"color","r":"name","v":"pink","t":"accent"}`,
`{"k":"color","r":"hex","v":"#e75480","t":"most"}`,
`{"k":"color","r":"photo","sig":"<2·kBins hex>","t":"some","h":"<content hash>","n":"IMG_1.jpg"}`.
`h` and `n` are recorded, never authoritative. If the bin layout ever
changes, `kBins` changes with it and a migration re-derives `sig` from the
photo `h` names where they still exist; a literal that cannot be re-derived
becomes a Missing term, never a silent re-reading.

**Maintenance.** `markMissing`, `replaceTagId` and `referencedIds` ignore
Color nodes.

### Evaluation

- `PhotoFacts` gains `const color::Signature *signature` (null when not yet
  computed). The thirteen production sites already construct `PhotoFacts`;
  each passes the photo's signature beside its fingerprint set, and the
  surface test from the `like:` spec (`likeTermReachesEverySurface`) gains a
  `color:` term.
- The **share** of a photo for a term is 0–1 and means "the fraction of
  this photo's frame that is colored like the reference", computed one of
  two ways by `ref.kind`: for Name and Hex, `share(signature, weights)`, the
  dot product with the membership vector; for Photo and Literal,
  `intersection(signature, ref.signature)`. Intersection is not a dot
  product, which is why photo references carry a signature and not weights.
- A Color node matches when the photo has a signature and the share clears
  the tier's threshold; `accent` matches when the share clears the band's
  lower threshold and does not clear `most`. A photo with no signature never
  matches, and so always matches `-color:…`.
- `oql::usesSimilarity(root)` becomes true for Color nodes too (rename to
  `needsFingerprints` if the builder prefers; it gates the role reads);
  `PhotoModel` gains a role for the signature, read only when needed
  (*builder's call*: a second role, or one role carrying both products).
- `EvalContext` is unchanged.

### UI

**Entry point.** A "Similar colors…" item in the grid's photo context menu,
directly under "Find similar…", and nowhere else. It applies
`color:<prefix>` at the default tier through `setAdvancedQuery`, computing
both products on the spot when pending, with the same toasts and the same
strip, Edit… and ✕ behavior as Find similar.

**Chip.** A `color:` chip reads like its text form with the tier always
shown (`color:pink@most`, `color:#e75480@accent`, `color:3fa9c2@some`),
followed by the `like:` chip's trailing 16 px element: for a photo
reference the thumbnail, for a name or hex color a **swatch** of the
representative color, same size, radius and inset. The swatch is the one
visual difference between a photo chip and a color chip, and between a
`like:` chip and a `color:` chip at a glance. A photo reference that is gone
shows the generic icon and the literal, as `like:` does. Hover shows the
preview and file name for a photo, and the name, hex and swatch for a
color.

*Click rule and popover.* Exactly the `like:` rules: a first click selects,
a second click on the selected chip or `@` with it selected opens the tier
popover. `Library::similarityTiers()` takes no argument today and cannot
serve two predicates with different tier lists; *builder's call* whether it
becomes `tiersFor(token)`, one call returning the rows valid for any chip
(preferred, since the popover and the `@` suggestion rows then need no
per-predicate branches), or keeps its name with a `colorTiers(refKind)`
beside it. The popover lists the tiers valid for the chip's reference, five
rows for a name or hex, four for a photo or literal, the current one marked,
the live count per row, with details in the builder's register:

| tier | detail (name or hex) | detail (photo) |
|---|---|---|
| `all` | the whole frame | the same palette |
| `most` | mostly this color | shares most of its palette |
| `some` | a clear area | overlapping palettes |
| `any` | a visible trace | a passing resemblance |
| `accent` | a patch, under half the frame | — |

**Typing `color:` by hand.** The dropdown is the builder's existing
suggestion popup: eight rows, a scroll bar past that. Its rows, in this
order:

1. *The selected photos*, at most five, while the gallery has a selection,
   exactly the `like:` photo rows (file name, a tiny thumbnail to its
   right, the typed-text filtering below) plus, at the row's right end, the
   photo's **top colors** (`topColors`: the two or three heaviest chromatic
   bins and the heaviest achromatic one) as small inline swatches.
   `Library::similarCandidates` gains a `colors` list per candidate for
   them. The row has two kinds of target: the name or thumbnail commits the
   photo as `color:<prefix>`; a swatch commits that color as
   `color:#rrggbb`, so "the same dominant color as that photo" is one click
   and survives the photo's deletion. Keyboard: with a photo row
   highlighted, Right moves the highlight along its swatches and Left comes
   back; Enter commits whichever is highlighted. Putting the colors on the
   row rather than under it keeps the row count independent of how many
   photos are selected.
2. *All fourteen color names*, each with its swatch.

Typed text filters both groups. Names match by prefix, case and accents
folded as tag names are. Photo rows filter as the `like:` rows do (file
name contains the text, or hash prefix starts with it; an exact match is
pre-highlighted) and stay above the names while they match: "b" shows
`beach.jpg` above `beige`, `black`, `blue` and `brown`, and "bl" drops the
photo. Two selected photos with the same file name in different folders
both stay listed, told apart by their thumbnails and picked with the arrow
keys. File-name matching only finds the row; what a photo row commits is
always the hash prefix, since names repeat and files move. A typed `#` drops both groups and shows one live row for the hex
itself, with a swatch that follows the digits and commits on Enter once
they make a 3- or 6-digit color; without it a hex could only be committed
blind. After a chip exists, `@` offers the tiers valid for it. Pasted text
resolves like any other paste. The predicate row reads `color:` with the
detail "covered by a color…"; the placeholder and help text that list `is:,
album:, cat:, like:` gain `color:`.

**Text mode** shows the canonical text.

**Smart albums** need nothing.

### CLI

- `omapic query 'color:pink@accent -is:fav'` works through the shared
  engine; the path form fingerprints a file outside the library on the fly
  and the query reads as a literal.
- `--explain` prints, per Color node, the reference (name with its hex,
  hex, or file name and prefix, or "literal signature"), and the tier with
  its threshold ("tier most (at least half the frame)"). The pending
  sentence is unchanged and still printed once per query, since the count
  covers rows missing either product and a photo without a signature matches
  no `color:` term whatever its reference. `--strict` treats it as the error
  it already is.
- `--json` / `--jsonl` gain `color: {"share": 0.62, "tier": "most"}` per
  row when the query holds exactly one Color node, beside `similarity` when
  there is also exactly one Similar node: the share (two decimals) and the
  tightest coverage tier it clears, or null below `any`. Whether the row is
  also an `accent` follows from `share` and the thresholds, so it is not
  repeated. Omitted for a photo with no signature.
- `omapic predicates color` lists the names with their aliases and
  representative hex, the reference forms, and the five tiers; usage becomes
  `omapic predicates [is|like|color]` and the key listing gains `color:`.
  `--tsv` tier rows carry a fourth column saying which forms take the tier
  (`all` for the coverage tiers, `name,hex` for `accent`), which is what
  completion reads.
- `omapic colors <file>…` (`colours` accepted) prints, per file, each name's
  share as a percentage and the top colors as hex, one line each; `--json`
  / `--jsonl` give `{path, shares: {name: share}, top: [hex]}`; `--literal`
  prints the signature literal instead, for scripts that build queries, as
  `phash` prints the pHash literal. This is the calibration tool as much as
  a user command: it is how the name regions get checked against real
  photos. An unreadable file is `omapic: cannot read <file>` and exit 2, as
  for `phash`.
- Completion: after `color:` the names (from `predicates color --tsv`) and
  then files; after `color:…@` the tiers, all five after a name or a `#` of 3
  or 6 digits, four after a hash prefix or a longer `#`. The alias key
  `colour:` is not offered.

### README

- A row in the OQL table for `color:<ref>[@tier]` with the three reference
  forms, the coverage tiers and `accent`, and the one-line note that color
  means coverage of the frame.
- The name list, in one line.
- A CLI example, the `color` JSON field, `predicates color` and the `colors`
  subcommand.
- Under Library compatibility: the upgrade pass decodes every photo once
  more to add the color signature, under the same status-bar label.

### Tests

- `tst_color`: bin geometry is a bijection (every index has a center, every
  center bins to its index); soft binning sums to 1 per pixel; a signature
  sums to 255; the chroma floor sends low-chroma pixels to achromatic bins
  whatever their hue; the name memberships of every bin sum to 1 and a
  bin at a core belongs wholly to its name; `share` of a pure color against
  its own name is 1 within rounding and against a far name is 0, and a
  photo's shares across all names sum to 1; `intersection` is symmetric,
  1 for identical signatures; the tier rule including the `accent` band, a
  share exactly on a threshold, and the null signature; the literal
  round-trips; every alias resolves to its name; `topColors` order.
- `tst_perceptualhash`: synthetic images whose colors are taken from the
  name table's core centers rather than hand-picked hex, so a test cannot
  sit on a region boundary by accident (*builder's call*; hand-picked hex
  passing at a share of 0.9 or more is the fallback), plus one deliberate
  boundary case: a flat frame halfway between two cores splits its share
  between those two names and the two shares sum to 1, which is also the
  partition's own test. A flat pink frame scores `all` for `pink`; a frame
  four-fifths white with a one-fifth beige patch scores `accent` for `beige`
  and `most` for `white`; a JPEG re-encode and a 50 %
  resize of a plasma image score `all` against the original; a mirror and a
  centered square crop score at least `most`; two different plasma images
  score below `most`; the synthetic lit wall clears `most` for its own hex
  and falls below `some` for a hex a name away; an image tagged Display P3
  bins the same as its sRGB conversion, and a thumbnail written by
  `makeThumbnail` from it carries sRGB pixels.
- `tst_oql`: parse, format and JSON round-trip for every reference form,
  alias canonicalization, `colour:` accepted and written as `color:`, 3-digit
  hex expansion, the `#` length rule's errors (16 digits included),
  `@accent` on a photo reference and on a literal rejected with four tiers
  listed, unknown tier lists five, unknown name suggests, default `most`
  omitted on format, literal fallback when the photo is gone, equality rules,
  tokenizer fields including `swatch` and the tier, `usesSimilarity` (or its
  successor) true for a Color node.
- Evaluation: no-signature photo never matches and matches the negation;
  composition with `like:`, tags, NOT, OR and album references;
  `likeTermReachesEverySurface` gains a `color:` term.
- Database: the additive upgrade; the widened pass selection fills only the
  missing column on a schema-19 library and skips both sentinels;
  `setPhotoFingerprints` round-trips the blob and writes the color sentinel
  alone for a row that already has a pHash; `missingFingerprintCount` counts
  a row missing either product once; snapshot restore; in-place edit nulls
  all three; rescan's retry resets both sentinels.
- CLI: `--explain`, the `color` JSON field beside `similarity`, `--strict`
  with pending signatures, `predicates color` and its `--tsv` forms column,
  `colors` including `--json`, `--literal`, the `colours` spelling and an
  unreadable file, completion scripts mention `color:` and still parse in
  all three shells.
- Query builder (offscreen): Similar colors applies the query without the
  dialog; the chip shows a swatch for a name and a thumbnail for a photo; the
  popover lists five rows for a name and four for a photo; typing `color:`
  with two photos selected offers the photo rows first, with thumbnails
  and inline swatches, then the fourteen names; typing a name prefix drops
  the photos; typing a photo's file name keeps its row; Right then Enter
  on a photo row commits its first color as hex; typing `#e75480` shows the
  live hex row and Enter commits it; `@` after a photo chip does not offer
  `accent`.

## Left to the builder

- The exact bin layout within 64–96 bins, the soft-binning kernel, the
  chroma floor, the nearest-core rule that derives the partition, and the
  hex falloff's scale, the last set by the lit-wall target above and a few
  real photos of painted surfaces.
- The name regions' numbers. The names and aliases are the contract; the
  regions are calibrated against the XKCD survey and a labeled sample
  before the constants are fixed, using `omapic colors` on a real library.
- The lower edge of the `accent` band, `some` or `any`, decided by looking
  at what the lower bound sweeps in on real photos. A red scarf covering a
  twentieth of a gray coat is the test case for `any`; a beige patch covering
  a fifth of a white room must be an accent either way.
- Whether `most` for a name means at least half the frame (the plain reading
  of the word, the working definition) or the largest color in the palette.
  The calibration gate's share distributions decide it: if a single name
  rarely clears half the frame on a real library, so that `color:pink`
  seldom fires at its default tier, `most` becomes the largest color. The
  `accent` detail follows the definition: "a patch, under half the frame"
  as written, or "a patch, not the largest color" if it moves.
- Averaging several frames of a video into one signature (a quarter, half
  and three quarters of the way through), which histograms allow and hashes
  do not. Not part of this change.
- Whether photo-to-photo intersection down-weights the achromatic bins. Dark
  and gray bins carry a lot of mass in ordinary photos, so two unrelated
  night shots can overlap around 0.4 on shared black alone; that is not
  wrong, but it weakens `some` for photo references. Decide after measuring.
- How the token carries two tier types, and whether the model exposes one
  role or two for the stored products.
- The four coverage thresholds, set by the calibration gate above on a real
  library, and which tiers survive it for photo references. The words are
  the contract; the numbers are not.
