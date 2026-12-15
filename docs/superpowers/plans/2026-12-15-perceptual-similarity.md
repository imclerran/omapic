# Perceptual Similarity (`like:`) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** An OQL predicate `like:<ref>[@<tier>]` that matches photos perceptually similar to a reference photo at one of five named tiers, backed by a per-photo fingerprint set computed in a deferred worker pass, with a "Find similar…" entry in the grid menu, a chip with a trailing thumbnail and a tier popover in the query builder, and full CLI support.

**Architecture:** Two new core modules split by dependency: `fingerprint` (Core only: the set struct, tiers, Hamming distance, blob and hex forms) and `perceptualhash` (Gui: pHash over a `QImage`, the six-way set, decoding a file via the thumbnail cache). Schema 19 adds `photos.phash` (full frame) and `photos.phash_set` (the other five as a 40-byte blob). A `fingerprintPass()` worker slot fills NULL rows on a thread pool after open, import and rescan; import itself never decodes. OQL gains `NodeKind::Similar`, a `like` predicate key, photo lookups on `Vocabulary` answered from the database by range queries on `idx_photos_hash`, and a `PhotoFacts` evaluation overload that every production evaluation site switches to. The GUI applies Find similar directly through `setAdvancedQuery`; the builder renders the chip and the popover.

**Tech Stack:** C++17, Qt 6.5 (Core, Sql, Gui, Quick, Concurrent), SQLite, Qt Test / CTest. No new third-party dependency.

**Spec:** `docs/superpowers/specs/2026-12-15-perceptual-similarity-design.md`

## Global Constraints

- Schema version bumps from 18 to **19**; the migration is additive (no backup gate): `photos.phash INTEGER`, `photos.phash_set BLOB`.
- The fingerprint set is six `quint64` in this fixed order: full frame, horizontal mirror, center square, center 4:5, center 16:9, 85 % centered inset. `phash` holds index 0; `phash_set` holds indices 1–5 as 40 bytes big-endian. `NULL` = pending; `phash = 0` with `phash_set` NULL = unreadable.
- Tiers and maximum Hamming distances, constants in `src/fingerprint.h`: `same` 2, `near` 5, `close` 9, `related` 13, `loose` 18. Default tier `near`. The words are the contract; the numbers may be retuned.
- Tier distance: `same`/`near` compare reference full frame vs photo full frame only. `close` and outward take the minimum of reference[0..5] vs photo[0] and reference[0] vs photo[1..5].
- Reference text forms: hex prefix of the content hash (≥ 6 hex chars, unique; matched against the hex part so `s1:`-prefixed hashes are found too), `#` + exactly 16 hex (full-frame literal), or a quoted path (CLI vocabulary only). The formatter emits the shortest unique prefix of ≥ 8 chars, omits `@near`, and falls back to the `#` literal when the photo is gone.
- Node equality compares the full-frame hash and tier only.
- A prefix that resolves to a photo whose fingerprints are pending parses without error into a term with an empty set that matches nothing; `--explain` and the popover's count line say "reference has no fingerprint yet". It never blocks a smart album from loading.
- Fingerprinting is never inline with import or rescan. Fingerprints are written only through `Database::setPhotoFingerprints`, by `fingerprintPass()` and by `Library::findSimilar` when the photo it was invoked on is still pending; in-place edit and the unreadable retry set the columns NULL for the pass.
- Hash input must be ≥ 128 px on the short side with EXIF orientation applied; prefer the cached thumbnail, else a scaled decode; videos via the ffmpegthumbnailer frame.
- The pass reports in the non-blocking status bar under its own label, "Fingerprinting photos…", following the "Optimizing media hashes…" pattern in the `Library` constructor; never under the modal "Preparing library…". The gallery stays usable while it runs.
- GUI: Find similar lives only in the grid's `photoMenu`, applies `like:<prefix>` via `setAdvancedQuery`, opens no dialog. The chip is label then a trailing 16 px thumbnail; the popover opens on a second click of the selected chip or `@`; Enter keeps its current meaning.
- Commit messages follow the repo style: imperative sentence subject, no `feat:` prefix, body explains why. End each with `Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>`.
- Build: `cmake --build build`; tests: `ctest --test-dir build --output-on-failure`. The build dir is configured with Ninja (in a cloud session: `-DCMAKE_PREFIX_PATH=/opt/qtenv` and the conda compilers, see the environment's setup script).

## Review Focus

1. A library with a large video whose hash is stored as `s1:<hex>`: `like:<first 8 hex>` must resolve to it, and `format()` must emit the hex part only. (Task 2 test `prefixLookupCoversSampledHashes`, Task 4 test `formatEmitsHexPartForSampledHash`.)
2. A centered square crop of a photo must match its original at `close` in **both** directions and must **not** match at `same` or `near`. (Task 1 test `cropMatchesThroughWindowsOnly`, Task 4 test `sameAndNearUseFullFrameOnly`.)
3. A photo whose fingerprints are still NULL never matches `like:` and always matches `-like:`; `--strict` fails while any are pending. (Task 4 test `pendingPhotoNeverMatches`, Task 6 test `strictFailsWhilePending`.)
4. Every one of the thirteen production evaluation sites must pass `PhotoFacts`; a site left on the tag-set overload silently evaluates `like:` as false. (Task 5 checklist and test `likeTermReachesEverySurface`.)
5. Import of a folder must not decode images: the rows land with NULL fingerprints and the pass that follows fills them. (Task 3 test `importLeavesFingerprintsToThePass`.)
6. The builder parses per keystroke; the app's vocabulary must answer photo lookups with indexed range queries and never copy the photo table. (Task 5: `DbVocabulary`; `Database::fillVocabulary` is unchanged.)

---

### Task 1: Fingerprint and perceptual-hash modules

**Files:**
- Create: `src/fingerprint.h`, `src/fingerprint.cpp` (Core only)
- Create: `src/perceptualhash.h`, `src/perceptualhash.cpp` (needs Qt Gui)
- Modify: `CMakeLists.txt` (`fingerprint` into `omapic-core`; `perceptualhash` into the app's `SOURCES`; the app already links `Qt6::Gui`)
- Modify: `tests/CMakeLists.txt` (`perceptualhash.cpp` into `omapic_logic`, which links `Qt6::Gui`; add `omapic_add_test(tst_fingerprint)` and `omapic_add_test(tst_perceptualhash)`)
- Create: `tests/tst_fingerprint.cpp`, `tests/tst_perceptualhash.cpp`

**Interfaces:**
- Produces (`src/fingerprint.h`):
  ```cpp
  namespace fingerprint {
  constexpr int kSetSize = 6;
  enum class Window { Full, Mirror, Square, FourFive, SixteenNine, Inset };
  struct Set {
      quint64 h[kSetSize] = {};
      int count = 0;               // 0 = none, 1 = full frame only (a # literal), 6 = complete
      bool isNull() const { return count == 0; }
      quint64 full() const { return h[0]; }
  };
  enum class Tier { Same, Near, Close, Related, Loose };
  constexpr Tier kDefaultTier = Tier::Near;
  constexpr int kMaxDistance[] = {2, 5, 9, 13, 18};
  const QVector<Tier> &allTiers();
  QString tierName(Tier);                                // "same" …
  bool tierFromName(const QString &folded, Tier &out);
  QString tierDetail(Tier);                              // "re-encodes and resizes" … (UI rows)
  int distance(quint64 a, quint64 b);                    // popcount of the XOR
  // The distance the tier rule compares against kMaxDistance: see Global Constraints.
  int tierDistance(Tier tier, const Set &reference, const Set &photo);
  bool matches(Tier tier, const Set &reference, const Set &photo);
  QByteArray packRest(const Set &);                      // h[1..5] as 40 bytes big-endian
  bool unpackRest(quint64 full, const QByteArray &rest, Set &out); // rest may be empty -> count 1
  QString toHex(quint64);                                // 16 lowercase hex
  bool fromHex(QStringView, quint64 &out);               // exactly 16 hex
  }
  ```
- Produces (`src/perceptualhash.h`):
  ```cpp
  namespace perceptualhash {
  constexpr int kMinSourcePx = 128;                      // short side the input must have
  quint64 hash(const QImage &oriented);                  // pHash: gray, 32x32, DCT, 8x8 - DC, median
  fingerprint::Set hashSet(const QImage &oriented);      // the six windows, in order
  // Decode a library file for fingerprinting: the cached thumbnail when one is
  // >= kMinSourcePx on the short side, else a scaled decode (images) or an
  // ffmpegthumbnailer frame (videos). Null image when unreadable.
  QImage decodeForFingerprint(const QString &path, bool isVideo, const QString &thumbCacheDir);
  }
  ```
- Consumes: `thumbnailprovider.cpp`'s cache-key scheme (sha1 of `path|mtime|box`, `.jpg`, boxes 384/768/1024). Extract the key function and cache-dir discovery into `src/thumbcache.h/.cpp` (Core: `QCryptographicHash`, `QStandardPaths`) so both callers share one implementation; `thumbnailprovider.cpp` switches to it in this task.

- [ ] **Step 1: Write the failing tests.** `tests/tst_fingerprint.cpp` (class `TestFingerprint`, `QTEST_GUILESS_MAIN`):

```cpp
void tierTable()
{
    using namespace fingerprint;
    QCOMPARE(allTiers().size(), 5);
    QCOMPARE(tierName(Tier::Related), QStringLiteral("related"));
    Tier t; QVERIFY(tierFromName(QStringLiteral("LOOSE"), t)); QCOMPARE(t, Tier::Loose);
    QVERIFY(!tierFromName(QStringLiteral("nearish"), t));
    QCOMPARE(kMaxDistance[int(Tier::Same)], 2); QCOMPARE(kMaxDistance[int(Tier::Loose)], 18);
}
void distanceAndTierRule()
{
    using namespace fingerprint;
    QCOMPARE(distance(0, 0), 0); QCOMPARE(distance(0, ~0ULL), 64); QCOMPARE(distance(0b1011, 0b0001), 2);
    Set ref; ref.count = 6; ref.h[0] = 0; ref.h[2] = 0xF0F0; // square window
    Set photo; photo.count = 6; photo.h[0] = 0xF0F0;          // photo's full frame equals ref's square window
    QCOMPARE(tierDistance(Tier::Near, ref, photo), distance(0, 0xF0F0)); // full vs full only
    QCOMPARE(tierDistance(Tier::Close, ref, photo), 0);                   // window reaches it
    for (int j = 1; j < 6; ++j) photo.h[j] = ~0ULL;                       // noise in the photo's windows
    Set lit; lit.count = 1; lit.h[0] = 0;                                  // a # literal: full frame only
    QCOMPARE(tierDistance(Tier::Close, lit, photo), 8);                    // lit full vs photo full (8 bits) beats lit full vs the noisy windows
}
void packAndHex()
{
    using namespace fingerprint;
    Set s; s.count = 6; for (int i = 0; i < 6; ++i) s.h[i] = 0x0102030405060708ULL * (i + 1);
    const QByteArray rest = packRest(s); QCOMPARE(rest.size(), 40);
    Set back; QVERIFY(unpackRest(s.h[0], rest, back)); QCOMPARE(back.count, 6);
    for (int i = 0; i < 6; ++i) QCOMPARE(back.h[i], s.h[i]);
    Set one; QVERIFY(unpackRest(42, QByteArray(), one)); QCOMPARE(one.count, 1); QCOMPARE(one.h[0], 42ULL);
    QVERIFY(!unpackRest(1, QByteArray(39, 0), back));
    QCOMPARE(toHex(0xA3F09C1E5B2D7F40ULL), QStringLiteral("a3f09c1e5b2d7f40"));
    quint64 v; QVERIFY(fromHex(u"A3F09C1E5B2D7F40", v)); QCOMPARE(v, 0xA3F09C1E5B2D7F40ULL);
    QVERIFY(!fromHex(u"a3f0", v)); QVERIFY(!fromHex(u"a3f09c1e5b2d7f4g", v));
}
```
`tests/tst_perceptualhash.cpp` (class `TestPerceptualHash`, `QTEST_GUILESS_MAIN`; synthesize images with `QPainter`: a diagonal gradient with a few filled ellipses and rectangles at fixed positions, 1200×800, so crops and mirrors differ):

```cpp
void reencodeAndResizeAreSame()     // JPEG q50 round trip and a 50% scale land within 3 bits of the original's full frame
void mirrorIsZeroAgainstMirrorWindow() // distance(hash(mirrored), hashSet(orig).h[1]) <= 1, and >= 15 against h[0]
void cropMatchesThroughWindowsOnly() // centered square crop: distance to h[0] >= 10; to h[2] <= 3; matches(Close, setOf(crop), setOf(orig)) and the reverse; !matches(Near, …) both ways
void borderCropMatchesThroughInset()  // keep the central 80 % (a 10 % border off each side): distance to h[5] <= 7; matches(Close, …) in both directions; !matches(Near, …) both ways
void distanceIsSymmetric()           // distance(hash(a), hash(b)) == distance(hash(b), hash(a)) over the synthetic pairs
void differentImagesAreFar()         // two different synthetic images: distance >= 20
void setOrderIsFixed()               // hashSet(img).h[1] == hash(img.mirrored(true,false)); h[2] == hash(center square copy)
void decodeUsesThumbnailWhenLargeEnough() // write a 1200x800 PNG to a temp dir, pre-seed thumbCacheDir with a 384-box JPEG under the right key: decodeForFingerprint returns an image of that size; with an empty cache it returns a scaled decode of ~320 box; a 4:1 panorama's 384-box thumbnail (short side 96) is skipped in favour of a decode, while a 2:1 one (short side 192) is used
```

- [ ] **Step 2: Run** `cmake --build build 2>&1 | tail -5` — Expected: FAIL to compile (headers missing). Add the CMake lines first so the failure is a compile error.

- [ ] **Step 3: Implement.** `fingerprint.cpp`: `tierDistance` for `Same`/`Near` returns `distance(reference.h[0], photo.h[0])`; otherwise the minimum over `distance(reference.h[i], photo.h[0])` for `i < reference.count` and `distance(reference.h[0], photo.h[j])` for `1 <= j < photo.count`. `perceptualhash.cpp`: `hash()` converts to `Format_Grayscale8`, `scaled(32, 32, IgnoreAspectRatio, SmoothTransformation)`, separable float DCT with a precomputed 32×32 cosine table, keeps the 8×8 low block, median of the 63 AC terms via `std::nth_element`, bit i set when term i > median. `hashSet()` builds the five derived images with `QImage::mirrored`, `copy()` of the centered windows (square, 4:5, 16:9 by comparing the image's aspect to the window's) and the 85 % inset, then hashes each. `decodeForFingerprint()` tries `thumbcache::path(cacheDir, path, mtime, box)` for the ladder boxes, loads the first that exists and has `min(w,h) >= kMinSourcePx`; else images: `QImageReader` with `setAutoTransform(true)` and `setScaledSize(size.scaled(320, 320, KeepAspectRatio))`; videos: run `ffmpegthumbnailer -i path -o <cache path for box 384> -s 384` and load it (this seeds the grid's cache as a side effect). Create `src/thumbcache.h/.cpp` and make `thumbnailprovider.cpp` call it for its key and cache dir.

- [ ] **Step 4: Run** `cmake --build build && ctest --test-dir build -R 'tst_fingerprint|tst_perceptualhash' --output-on-failure` — Expected: PASS. Also run `tst_viewermedia` and launch the app once to confirm thumbnails still appear after the cache-key extraction.

- [ ] **Step 5: Commit**

```bash
git add src/fingerprint.h src/fingerprint.cpp src/perceptualhash.h src/perceptualhash.cpp src/thumbcache.h src/thumbcache.cpp src/thumbnailprovider.cpp CMakeLists.txt tests/CMakeLists.txt tests/tst_fingerprint.cpp tests/tst_perceptualhash.cpp
git commit -m "Add the perceptual fingerprint modules and tier rule"
```

---

### Task 2: Schema v19 and fingerprint storage

**Files:**
- Modify: `src/database.h`, `src/database.cpp` (`kSchemaVersion` 19; `migrate_18_to_19`; storage API; `loadPhotos`; `photoRow`/`restorePhotoRow`; prefix lookups)
- Modify: `src/photo.h` (`Photo::fingerprints`, `PhotoRowSnapshot` fields, `operator==`)
- Test: `tests/tst_schema.cpp`, `tests/tst_database.cpp`

**Interfaces:**
- Produces (`Database`):
  ```cpp
  // Fingerprints (schema v19+). Written by the worker's fingerprint pass and by Library::findSimilar on a pending photo.
  void setPhotoFingerprints(int photoId, const fingerprint::Set &set); // count 6 writes both; count 0 writes phash=0, set NULL (unreadable)
  void clearPhotoFingerprints(int photoId);                            // both NULL: eligible for the pass again
  QVector<QPair<int, QString>> photosMissingFingerprints();            // (id, path): phash IS NULL AND (width IS NULL OR width > 0)
  int missingFingerprintCount();
  QVector<QPair<int, QString>> photosWithUnreadableFingerprints();      // phash = 0
  fingerprint::Set photoFingerprints(int photoId);                     // count 0 when NULL
  // Reference lookups for OQL, answered with range queries on idx_photos_hash.
  struct PhotoRefRow { QString hash; QString fileName; fingerprint::Set set; };
  QVector<PhotoRefRow> photosByHashPrefix(const QString &hexPrefix, int limit); // bare and s1: forms, distinct hashes
  bool photoByHash(const QString &hash, PhotoRefRow &out);
  QString uniqueHashPrefix(const QString &hash, int minLen);           // shortest prefix of the hex part no other hash shares
  ```
- `Photo` gains `fingerprint::Set fingerprints;` (included in `operator==`, so a pass completion reload refreshes the model). `PhotoRowSnapshot` gains `bool hasPhash = false; quint64 phash = 0; QByteArray phashSet;`.
- `loadPhotos` selects `p.phash, p.phash_set` alongside `p.hash` and unpacks with `fingerprint::unpackRest`.

- [ ] **Step 1: Write the failing tests.** `tst_schema.cpp`: extend `upgradesFromReducedSchema` (or add `upgradeTo19AddsFingerprintColumns`) to assert `currentSchemaVersion() == 19`, both columns exist after open, and re-running the migration is harmless. `tst_database.cpp`:

```cpp
void fingerprintsRoundTrip()         // setPhotoFingerprints with a 6-set; photoFingerprints returns it; loadPhotos row carries it; a high-bit value (0xFFFF…) survives the signed column
void unreadableAndClear()            // count 0 -> phash 0, set NULL, photosWithUnreadableFingerprints lists it, photosMissingFingerprints does not; clear -> missing lists it again
void missingSkipsUnreadableDimensions() // width = 0 row is excluded from photosMissingFingerprints; width NULL row is included
void prefixLookupCoversSampledHashes() // rows with hash "3fa9c2…" and "s1:3fa9c2…"; photosByHashPrefix("3fa9c2") returns both; a unique longer prefix returns one; "3fa9" (4 chars) is still answered (the length rule is the parser's)
void uniqueHashPrefixLengthens()     // two hashes sharing 10 chars: uniqueHashPrefix(h, 8) has length 11; alone: length 8; for "s1:" hash the prefix is of the hex part
void snapshotCarriesFingerprints()   // photoRow after setPhotoFingerprints; restorePhotoRow writes both columns back without a NULL window
```

- [ ] **Step 2: Run** `ctest --test-dir build -R 'tst_schema|tst_database' --output-on-failure` — Expected: FAIL (methods missing / version 18).

- [ ] **Step 3: Implement.** `migrate_18_to_19` adds the two columns guarded by `hasColumn`, registered as `{19, &Database::migrate_18_to_19, nullptr}`. Range queries: for a hex prefix `p`, `hash >= p AND hash < p || 'g'` and `hash >= 's1:' || p AND hash < 's1:' || p || 'g'` (`'g'` sorts after every hex digit), unioned, `LIMIT ?`. `uniqueHashPrefix` tries lengths from `minLen` upward against `photosByHashPrefix(prefix, 2)` until one row comes back. Store `phash` via `static_cast<qint64>`, read back via `static_cast<quint64>`. The bare `0` sentinel: `setPhotoFingerprints` with `count == 0`.

- [ ] **Step 4: Run** the two tests — Expected: PASS. Run the whole suite to catch `Photo::operator==` fallout in `tst_photofiltermodel`.

- [ ] **Step 5: Commit**

```bash
git add src/database.h src/database.cpp src/photo.h tests/tst_schema.cpp tests/tst_database.cpp
git commit -m "Store a six-way perceptual fingerprint set per photo"
```

---

### Task 3: The deferred fingerprint pass

**Files:**
- Modify: `src/libraryworker.h`, `src/libraryworker.cpp` (new slot `fingerprintPass()`, signal `fingerprintPassFinished(bool)`, hooks in the in-place-edit branches and the unreadable retry)
- Modify: `src/library.h`, `src/library.cpp` (`requestFingerprintPass` signal, connections, `onFingerprintPassFinished`, busy/progress plumbing)
- Modify: `tests/CMakeLists.txt` (`Qt6::Concurrent` on `omapic_logic`, which compiles `libraryworker.cpp`; the app already links it)
- Test: `tests/tst_import.cpp`

**Interfaces:**
- Produces (`LibraryWorker`):
  ```cpp
  public slots:
      // Fill NULL fingerprints: decode on a thread pool, write in batches. Emits
      // progress("Fingerprinting photos…", done, total) and fingerprintPassFinished(changed).
      void fingerprintPass();
  signals:
      void fingerprintPassFinished(bool changed);
  ```
- `Library`: `signals: void requestFingerprintPass();` connected to the slot. Emitted (1) from the constructor, after `requestResample`, when `m_db.missingFingerprintCount() > 0`, wrapped in `beginBusy(tr("Fingerprinting photos…"), /*modal=*/false)` exactly like the resample block at `library.cpp:190`; the worker queue then runs it after the migration, the launch rescan and the resample; (2) at the end of `onImportFinished` and `onRescanFinished`, each with the same non-modal `beginBusy`. Not from `onMigrationFinished`, which has already ended the modal busy state. `onFingerprintPassFinished(changed)`: `endBusy(/*modal=*/false)`; when `changed`, reload photos so the model rows carry their sets (the existing reload path used after a rescan).

- [ ] **Step 1: Write the failing tests** in `tests/tst_import.cpp` (the harness already drives `m_worker` synchronously):

```cpp
void importLeavesFingerprintsToThePass()
{
    writePng(pics() + "/a.png", 300, 200);           // helper: a QPainter image, as Task 1 synthesizes
    m_worker->importDirectory(pics());
    QCOMPARE(db().missingFingerprintCount(), 1);     // import did not fingerprint
    m_worker->fingerprintPass();
    QCOMPARE(db().missingFingerprintCount(), 0);
    QCOMPARE(db().photoFingerprints(idOf("a.png")).count, 6);
}
void inPlaceEditResetsFingerprints()
{
    // import + pass, then overwrite with different pixels and size, rescan: columns NULL, next pass refills with a different full-frame hash
}
void unreadableIsRetriedWhenFileAppears()
{
    // a 0-byte .jpg: pass writes phash 0; replace with a real image; rescan clears it; pass fills it
}
void passSkipsUnreadableDimensionRows()
{
    // a row with width = 0 is not touched by the pass (missing count excludes it)
}
```

- [ ] **Step 2: Run** `ctest --test-dir build -R tst_import --output-on-failure` — Expected: FAIL (slot missing).

- [ ] **Step 3: Implement** `fingerprintPass()`: `todo = m_db.photosMissingFingerprints()`; if empty, `emit fingerprintPassFinished(false)` and return. Emit `progress(tr("Fingerprinting photos…"), 0, total)`. Process in chunks of 64: `QtConcurrent::blockingMapped(chunk, [cacheDir](const QPair<int,QString> &pr) { QImage img = perceptualhash::decodeForFingerprint(pr.second, isVideoPath(pr.second), cacheDir); return qMakePair(pr.first, img.isNull() ? fingerprint::Set{} : perceptualhash::hashSet(img)); })` on a `QThreadPool` sized to `QThread::idealThreadCount()`, then one transaction of `setPhotoFingerprints` per chunk, then `progress(…, done, total)`. Emit `fingerprintPassFinished(true)`. The thumbnail cache dir comes from `thumbcache::defaultDir()` (Task 1). In-place edit: both branches that call `supersedeHash` + `setPhotoHash` (import-time rekey and rescan rekey) add `m_db.clearPhotoFingerprints(id)`. Unreadable retry: after the `photosWithUnreadableDimensions` loop, iterate `photosWithUnreadableFingerprints()` and `clearPhotoFingerprints` for files that exist. `Library`: wire the signal and the three emits as described under Interfaces; the label the slot emits through `progress()` must equal the one passed to `beginBusy`, since `onWorkerProgress` replaces the status text with the worker's phase string.

- [ ] **Step 4: Run** `ctest --test-dir build -R tst_import --output-on-failure` — Expected: PASS. Launch the app on a library with photos and confirm the status bar shows "Fingerprinting photos…" without blocking the gallery, that it runs once, and that `SELECT count(*) FROM photos WHERE phash IS NULL` reaches 0.

- [ ] **Step 5: Commit**

```bash
git add src/libraryworker.h src/libraryworker.cpp src/library.h src/library.cpp tests/tst_import.cpp
git commit -m "Fingerprint photos in a deferred worker pass after open, import and rescan"
```

---

### Task 4: OQL — the `like:` predicate

**Files:**
- Modify: `src/oqlsyntax.h` (`Predicate::Like`, `kLikeKey`), `src/oql.h`, `src/oql.cpp`, `src/oqlparser.cpp`
- Test: `tests/tst_oql.cpp`

**Interfaces:**
- Produces (`src/oql.h`):
  ```cpp
  // Vocabulary: photo lookups for like:. Answered from the database in the app.
  struct PhotoRef { QString contentHash; QString name; fingerprint::Set set; };
  struct PhotoLookup { enum Status { None, Unique, Ambiguous } status = None; PhotoRef photo; QStringList candidates; };
  virtual PhotoLookup resolvePhotoPrefix(const QString &hexPrefix) const = 0;
  virtual bool photoByHash(const QString &contentHash, PhotoRef &out) const = 0;
  virtual QString uniquePrefix(const QString &contentHash, int minLen) const = 0;
  virtual PhotoLookup resolvePhotoPath(const QString &path) const { return {}; } // CLI overrides
  // MapVocabulary: in-memory table for tests.
  void addPhoto(const QString &contentHash, const fingerprint::Set &set, const QString &name);

  enum class NodeKind { …, Similar };
  struct Node { …; fingerprint::Set set; fingerprint::Tier tier = fingerprint::kDefaultTier; QString contentHash; … };
  static Node similar(const fingerprint::Set &set, fingerprint::Tier tier, const QString &contentHash = {}, const QString &name = {});

  struct PhotoFacts { const QSet<int> &tags; const fingerprint::Set *fingerprints = nullptr; };
  bool matches(const Node &root, const PhotoFacts &photo, const EvalContext &ctx);
  bool matches(const Node &root, const QSet<int> &photoTags, const EvalContext &ctx); // forwards with no fingerprints
  bool usesSimilarity(const Node &root);
  int similarNodeCount(const Node &root);

  struct Token { …; fingerprint::Tier tier; QString contentHash; }; // for Predicate "like"
  ```
- Parser: in `parsePredicate`, `case Predicate::Like`: if the value starts with `"`, read to the closing quote → `resolvePhotoPath`; else read to `wordEnd`, split at the first `@`; `#` + 16 hex → literal set (count 1); else ≥ 6 hex chars → `resolvePhotoPrefix`. A `Unique` lookup whose set has `count == 0` (fingerprints pending) is not an error: the node carries the empty set. Errors, with carets on the whole term: `Expected a photo after "like:"`, `Unknown photo "3fa9c2"` (suggestions: `candidates` from the lookup, which the DB returns for a shorter prefix, plus `like:#…`), `Ambiguous photo "3fa9c2": matches N photos, use more characters` (suggestions: the candidates' 8-char prefixes), `Unknown tier "x"` listing the five, `Photo reference needs at least 6 characters`, `Fingerprint literal needs 16 hex characters`.
- Formatter: `Piece` with `isName = false`: `like:` + (`photoByHash` found ? `uniquePrefix(contentHash, 8)` : `#` + `toHex(set.h[0])`) + (`tier != Near` ? `@` + name : ``).
- JSON: `{"k":"like","ph":[hex…],"t":"close","h":"…","n":"…"}`; `fromJson` accepts 1 or 6 entries in `ph`.
- Equality: `kind`, `set.h[0]`, `tier` for Similar. `markMissing`, `replaceTagId`, `referencedIds`, `asTagSet` (returns false) ignore it. `expand` copies it through.

- [ ] **Step 1: Write the failing tests** in `tests/tst_oql.cpp` (add a helper that builds a `MapVocabulary` with two photos, hashes `3fa9c2…` and `3fa9c2…` sharing 10 chars, plus a `s1:7b…` one, each with a 6-set):

```cpp
void likeParsesPrefixAndTier()           // "like:3fa9c2d1" -> Similar, set.count 6, tier Near; "@close" -> Close; "@LOOSE" folds
void likeParsesLiteral()                 // "like:#a3f09c1e5b2d7f40@related" -> count 1, h[0] matches, contentHash empty
void likeErrors()                        // unknown, ambiguous (with candidate suggestions), 5-char prefix, bad tier, 15-hex literal, empty value
void likeFormatRoundTrips()              // format(parse(x)) == x for prefix (8 chars, @near omitted), lengthens to 11 when shared, literal when photo gone
void formatEmitsHexPartForSampledHash()  // the s1: photo formats as like:7b… without "s1:"
void likeJsonRoundTrips()                // 6-set and 1-set; equality holds; "t" missing -> near
void likeEqualityIgnoresWindowsAndName() // same h[0]+tier with different h[1..5]/name/contentHash compare equal; different tier not
void sameAndNearUseFullFrameOnly()       // photo whose h[0] equals ref's h[2]: matches at close, not at near
void pendingPhotoNeverMatches()          // PhotoFacts with null fingerprints: like false, -like true; the tag-set overload behaves the same
void pendingReferenceParsesAndMatchesNothing() // vocabulary photo with an empty set: parse succeeds, set.count 0, matches no photo (not even one with its own full frame equal), -like matches all
void likeComposes()                      // "beach like:…@close -is:fav" over hand-built PhotoFacts
void likeTokenizes()                     // Predicate token name "like", value "3fa9c2d1", tier, contentHash; bad prefix -> Unknown with span
void usesSimilarityAndCount()
void tagNamedLikeColonIsQuoted()         // a tag "like:this" formats quoted and parses back
```

- [ ] **Step 2: Run** `ctest --test-dir build -R tst_oql --output-on-failure` — Expected: FAIL to compile.

- [ ] **Step 3: Implement** per the interfaces. Keep `parsePredicate`'s `Is` and name-predicate paths untouched; add `Like` as a third branch with its own helper `parseLike(start, valueStart, out)`. In `tokenize`, mirror the same reading without grammar checks. Evaluation: `case NodeKind::Similar: return photo.fingerprints && !photo.fingerprints->isNull() && fingerprint::matches(n.tier, n.set, *photo.fingerprints);`.

- [ ] **Step 4: Run** `ctest --test-dir build -R tst_oql --output-on-failure` — Expected: PASS, and every pre-existing `tst_oql` case still passes unchanged.

- [ ] **Step 5: Commit**

```bash
git add src/oqlsyntax.h src/oql.h src/oql.cpp src/oqlparser.cpp tests/tst_oql.cpp
git commit -m "Add the like: predicate to OQL with five named tiers"
```

---

### Task 5: Database-backed vocabulary and every evaluation site

**Files:**
- Modify: `src/database.h`, `src/database.cpp` (`class DbVocabulary final : public oql::MapVocabulary`)
- Modify: `src/library.h`, `src/library.cpp` (`vocabulary()` returns `DbVocabulary`; the eight `oql::matches` calls; `findSimilar`; `tokenizeQuery` fields)
- Modify: `src/photomodel.h`, `src/photomodel.cpp` (`FingerprintsRole`)
- Modify: `src/photofiltermodel.h`, `src/photofiltermodel.cpp` (three calls; `m_needsFingerprints` flag)
- Modify: `src/cli.cpp` (two calls; `CliVocabulary`)
- Test: `tests/tst_photofiltermodel.cpp`, `tests/tst_database.cpp`, `tests/tst_cli.cpp`

**Interfaces:**
- Produces (`src/database.h`):
  ```cpp
  // The app's vocabulary: name tables filled once (fillVocabulary), photo
  // lookups answered live by range queries, never by copying the photo table.
  class DbVocabulary final : public oql::MapVocabulary {
  public:
      explicit DbVocabulary(Database &db);
      oql::PhotoLookup resolvePhotoPrefix(const QString &hexPrefix) const override;
      bool photoByHash(const QString &contentHash, oql::PhotoRef &out) const override;
      QString uniquePrefix(const QString &contentHash, int minLen) const override;
  private:
      Database &m_db;
  };
  ```
  (`Database::fillVocabulary` is unchanged; `DbVocabulary`'s constructor calls it.)
- `Library`: `Q_INVOKABLE QString findSimilar(int photoId);` builds `like:<uniqueHashPrefix(hash, 8)>` and calls `setAdvancedQuery`; if the photo's fingerprints are NULL, computes them on the spot with `perceptualhash` and writes them, then proceeds; returns the error string (empty on success). `tokenizeQuery` adds `tier`, `contentHash`, `thumbPath` (the referenced photo's file path, empty when gone) and `pending` (true when the referenced photo's set is empty) to `pred` tokens whose `name` is `like`.
- `PhotoModel::FingerprintsRole` returns a `QVariant::fromValue(const fingerprint::Set *)` or, simpler, the `Photo` index; `PhotoFilterModel` reads `sourceModel()->data(idx, FingerprintsRole)` only when `m_needsFingerprints` (recomputed in `applyView`, `setSelectedTagIds`, `setAdvancedQuery`, `refreshAlbumQuery` as `usesSimilarity` over the three trees).
- CLI: `class CliVocabulary final : public DbVocabulary` overriding `resolvePhotoPath`: the library row by path (`photoByHash` via `Database::photoHashForPath`, add if absent), else decode with `perceptualhash::decodeForFingerprint(path, isVideoPath(path), thumbcache::defaultDir())` and return a `Unique` lookup with an empty `contentHash` and the file name.

**The thirteen sites** (each switches from `p.tagIds` to `oql::PhotoFacts{p.tagIds, &p.fingerprints}`; the filter model builds the facts from the two roles):

| file | function | calls |
|---|---|---|
| `photofiltermodel.cpp` | `filterAcceptsRow` | 3 |
| `library.cpp` | `albumTiles` | 3 |
| `library.cpp` | `albumSlideshowSources` | 1 |
| `library.cpp` | `advancedScopeIds` | 1 |
| `library.cpp` | `queryMatchCount` | 1 |
| `library.cpp` | `tagScopeIds` | 2 |
| `cli.cpp` | `resolveQuery` | 1 |
| `cli.cpp` | smart-album counts in `omapic albums` | 1 |

- [ ] **Step 1: Write the failing tests.** `tst_database.cpp`: `dbVocabularyAnswersPhotoLookups` (unique/none/ambiguous with candidates, `s1:` by hex, `uniquePrefix` lengthening) and `dbVocabularyDoesNotCopyPhotos` (construct it on a library with 1,000 rows and assert `names(NameKind::Tag)` contains no hashes; cheap sanity, the real guard is review). `tst_photofiltermodel.cpp`: `likeTermReachesEverySurface` — seed photos with fingerprint sets where one is the reference's square window; apply `like:<prefix>@close` through `setAdvancedQuery`, through the sidebar-selection path with an album gate (a smart album whose query is the like term), and assert the counts; a second case with the term only in the album query. `tst_cli.cpp`: `queryWithLikeTerm` (count over a temp library), `albumsCountsLikeSmartAlbum`.

- [ ] **Step 2: Run** the three tests — Expected: FAIL.

- [ ] **Step 3: Implement.** Switch all thirteen calls; grep `oql::matches(` afterwards and confirm the only `p.tagIds`-style callers left are in tests. Add the role and the flag. `Library::vocabulary()` return type becomes `DbVocabulary` (holds a `Database &`; callers already take it by `const auto`/`const oql::MapVocabulary` — change those to `const oql::Vocabulary &` or `auto`). Expose `tier`, `contentHash`, `thumbPath` from `tokenizeQuery`.

- [ ] **Step 4: Run** `cmake --build build && ctest --test-dir build --output-on-failure` — Expected: all PASS.

- [ ] **Step 5: Commit**

```bash
git add src/database.h src/database.cpp src/library.h src/library.cpp src/photomodel.h src/photomodel.cpp src/photofiltermodel.h src/photofiltermodel.cpp src/cli.cpp tests/tst_photofiltermodel.cpp tests/tst_database.cpp tests/tst_cli.cpp
git commit -m "Answer like: lookups from the database and evaluate it on every surface"
```

---

### Task 6: Command line

**Files:**
- Modify: `src/cli.cpp` (`phash` subcommand; `predicates like`; `--explain`; `--json`/`--jsonl` `similarity`; `--strict` pending check; help text), `src/clicompletion.cpp` (three scripts)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- `omapic phash <file>…`: prints `#<16 hex>` per file (one per line; `--json` gives `{path, fingerprint}`); exit 2 if any file is unreadable, after printing the rest. Reads no library.
- `omapic predicates like`: lines `3fa9c2`, `#<16 hex>`, `"<path>"`, then `@same` … `@loose`; `--tsv` adds `fingerprint::tierDetail` for tiers and a short description for the forms. `predicates` with no argument lists `album:`, `cat:`, `is:`, `like:`. Help text in `usage(Command::Predicates)` and the command table entry mention `like`.
- `--explain`: per Similar node, after the canonical text: `like: <file name> (3fa9c2d1…), tier close (up to 9 of 64 bits differ), 6 reference fingerprints` or `like: literal fingerprint a3f0…, tier near (up to 5 bits), full frame only: crops and mirrors are not matched`; then `N photos have no fingerprint yet and cannot match` when `missingFingerprintCount() > 0`; when the node's own set is empty, `reference has no fingerprint yet: the term matches nothing until the pass reaches it` in place of the fingerprint count.
- `--json`/`--jsonl`: when `similarNodeCount(tree) == 1`, each row gains `"similarity": {"distance": d, "tier": "near"|null}` where `d = fingerprint::tierDistance(Loose, ref, photo)` (the widest rule) and `tier` is the tightest tier whose rule admits the photo, null past `loose`; omitted when the photo has no fingerprints.
- `--strict`: with any Similar node and `missingFingerprintCount() > 0`, print the count and exit 2 before evaluating.
- Completion: zsh `_omapic_query_word` case `like:*`: `_files`; after `@` in a `like:` word: `_omapic_predicates like` filtered to `@` rows; bash and fish equivalents. The three scripts are hand-maintained strings in `clicompletion.cpp`; edit all three.

- [ ] **Step 1: Write the failing tests** in `tests/tst_cli.cpp`: `phashSubcommandPrintsLiteral`, `predicatesLikeListsFormsAndTiers`, `explainDescribesLikeTerm`, `jsonCarriesSimilarity`, `strictFailsWhilePending`, `likePathOutsideLibraryIsHashedOnTheFly` (a temp PNG not under any folder: `query 'like:"<path>"@loose'` matches the imported copy of the same image), `completionScriptsMentionLike` (each script contains `like:`).

- [ ] **Step 2: Run** `ctest --test-dir build -R tst_cli --output-on-failure` — Expected: FAIL.

- [ ] **Step 3: Implement.** Register `Command::Phash` in the command table and `takesQuery`/`WithLibrary` masks (it takes files, no library). Extend `parseOptions` so `predicates` accepts `like` as well as `is`. The `Resolved` struct carries the single reference set when present so the JSON writer can compute distances.

- [ ] **Step 4: Run** `ctest --test-dir build -R tst_cli --output-on-failure` — Expected: PASS. Manually: `omapic query --explain 'like:<prefix>@close'` on a real library, `omapic completion zsh | grep like`.

- [ ] **Step 5: Commit**

```bash
git add src/cli.cpp src/clicompletion.cpp tests/tst_cli.cpp
git commit -m "Teach the command line the like: predicate, phash and completion"
```

---

### Task 7: GUI — Find similar, the chip and the tier popover

**Files:**
- Modify: `qml/Main.qml` (`photoMenu` item), `qml/QueryBuilder.qml` (chip, popover, suggestions, `@` handling, `chipLabel`, `serializeToken`, `predicatePrefix`)
- Modify: `src/library.h`, `src/library.cpp` (`Q_INVOKABLE QVariantList similarityTiers()`; `tokenizeQuery` done in Task 5)
- Test: `tests/tst_querybuilder.cpp` (`MockLibrary` gains photos in its vocabulary and passes `tier`/`contentHash`/`thumbPath` through `tokenizeQuery`; a `findSimilar` stub records the text it applied)

**Behavior to build:**
- `photoMenu`: `MenuItem { text: qsTr("Find similar…"); onTriggered: { const err = library.findSimilar(win.menuPhotoId); if (err) win.toast(err); else win.scrollGalleryToTop() } }` placed after "View photo". No dialog; the existing strip shows the query.
- Chip for `tok.type === "pred" && tok.name === "like"`: `chipLabel` returns `"like:" + tok.value + "@" + tok.tier` (tier always shown on the chip); `serializeToken` emits the same text (the parser accepts an explicit `@near`; `parsed.canonical` is what gets saved, so the stored form still omits it). Layout: label at 7 px left padding, then 4 px, then a 16×16 `Image` (`source: tok.thumbPath ? "image://thumbs/64/" + encodeURIComponent(tok.thumbPath) : ""`, `fillMode: PreserveAspectCrop`, 2 px radius via `layer`/`OpacityMask` or a clipped `Rectangle`; a generic picture glyph when empty), inset 6 px from the right. Chip width = label + 33 px. Hover: `ToolTip` with the file name and a 128 px preview. The thumbnail is inside the chip's `MouseArea`.
- Popover: a `Popup` anchored under the chip listing the five tiers (`tierName` + `tierDetail` from a new `Library`/`MockLibrary` invokable `similarityTiers()` returning `[{name, detail}]`), the current one checked, and a live count line computed by `queryMatchCount` on the serialized query with that chip's tier swapped; when the token's set is empty (`tokenizeQuery` exposes `pending: true`), the count line reads "reference has no fingerprint yet" instead. Opens on a click on an already-selected single like: chip, or on the `@` key when the selection is a single like: chip. Choosing a row rewrites `tokens[i].tier`, calls `revalidate()`, closes. Esc closes. Enter is untouched.
- Suggestions: add `{ kind: "predicate", name: "like:", detail: qsTr("looks like a photo…") }` to `predicateRows`; extend `predicatePrefix`'s regex to `(album|cat|like)`. After `like:` with no text: if the host provides `similarCandidates` (a property `[{prefix, name, thumbPath}]` bound by Main.qml from the current gallery selection, up to 5), one row per candidate committing `like:<prefix>`; else a single non-committing hint row "Right-click a photo and choose Find similar…". Typing `like:3fa9` with ≥ 6 hex chars resolves through `tokenizeQuery` on Tab/Enter as any token. After a like: chip, typing `@` as the first character of the input offers the five tier rows; choosing one sets that chip's tier.

- [ ] **Step 1: Write the failing tests** in `tests/tst_querybuilder.cpp`: `likeChipShowsPrefixTierAndThumbnail` (set text `like:3fa9c2d1@close`, assert one chip, its label text, and that the thumbnail `Image` exists with the mock's `thumbPath`), `firstClickSelectsSecondOpensPopover`, `atKeyOpensPopoverAndChangesTier` (serialized text becomes `…@related`, `parsed.canonical` matches), `enterStillClearsSelection`, `likeSuggestionRowsAndHint`, `pasteLiteralResolves`, `findSimilarAppliesWithoutDialog` (this one lives beside the Main.qml behavior; if the harness cannot load Main.qml, test `Library::findSimilar` in `tst_database`/a small `tst_library` instead and note it).

- [ ] **Step 2: Run** `ctest --test-dir build -R tst_querybuilder --output-on-failure` — Expected: FAIL.

- [ ] **Step 3: Implement** the QML and the menu item. Keep the `Chip` component's existing geometry for every other token; branch only on the like: case.

- [ ] **Step 4: Run** the test — Expected: PASS. Launch the app: right-click a photo → Find similar…; the strip shows `like:…`; Edit… opens the builder with the chip; `@` on the selected chip opens the popover; the count changes with the tier; Save as smart album works and the album re-evaluates after a new import.

- [ ] **Step 5: Commit**

```bash
git add qml/Main.qml qml/QueryBuilder.qml src/library.h src/library.cpp tests/tst_querybuilder.cpp
git commit -m "Add Find similar and the like: chip with its tier popover"
```

---

### Task 8: README and end-to-end verification

**Files:**
- Modify: `README.md` (feature bullets; the OQL table; the CLI examples and `--json` field list; Library compatibility)

- [ ] **Step 1: README.** Feature bullet: "**Find similar** — right-click a photo to narrow the gallery to its re-encodes, crops and mirrored copies, or to other shots of the same scene; save it as a smart album; or write it yourself as `like:3fa9c2@close`." OQL table rows: `like:<photo>` and `like:<photo>@<tier>` with the five tiers in one line each, the three reference forms, and the note that the default is `near`. CLI: an example `omapic query 'like:3fa9c2@close -is:fav'`, `omapic phash photo.jpg`, `omapic query --json` now listing `similarity`, `--strict` noting pending fingerprints. Library compatibility: the first launch after upgrading fingerprints every photo once in the background on all cores, reported in the status bar while the gallery stays usable, reading cached thumbnails where it can; `like:` queries fill in as it runs; later imports are followed by the same pass.

- [ ] **Step 2: Full verification.** `cmake --build build && ctest --test-dir build --output-on-failure` — Expected: all PASS. Then on a real library: time an import of a folder before and after (should be unchanged within noise); watch the pass finish; `omapic query --count 'like:<prefix>'` returns at least 1 (the reference itself); a JPEG re-encode of a photo dropped into the folder appears at `same` after the next rescan's pass; a mirrored copy appears at `same`; a centered square crop appears at `close` and not at `near`.

- [ ] **Step 3: Commit**

```bash
git add README.md
git commit -m "Document the like: predicate and Find similar"
```

---

## Deferred (not in this plan)

- Sort by similarity (`photosort::Mode::Similarity`), offered when the applied query holds exactly one `like:` term.
- A color fingerprint beside the set.
- Find similar from the viewer, slideshow, triage view or details panel.
- Library-wide near-duplicate clustering.
