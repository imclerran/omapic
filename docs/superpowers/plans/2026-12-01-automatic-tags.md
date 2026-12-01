# Automatic Tags Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Five read-only, app-assigned tags (`photo`, `video`, `portrait`, `landscape`, `square`) that filter, search and build smart albums like any tag but can never be edited by hand.

**Architecture:** The tags are real rows in a reserved `_system:Automatic` category, stored as `_auto:<name>`, linked through `photo_tags` whenever a photo's dimensions are written (import, backfill, in-place edit, trash undo, rescan retry). Tag queries learn a third kind, system-but-visible, so facets, chips, OQL and the CLI pick them up while the manager, aliases, implications, autocomplete, sidecars and the content archive leave them alone. OQL gains `is:<name>` as the canonical text form.

**Tech Stack:** C++17, Qt 6.5 (Core, Sql, Quick), SQLite, exiv2, ffprobe (runtime), Qt Test / CTest.

**Spec:** `docs/superpowers/specs/2026-12-01-automatic-tags-design.md`

## Global Constraints

- Schema version bumps from 17 to **18**; the migration is additive (no backup gate).
- Stored tag names: `_auto:photo`, `_auto:video`, `_auto:portrait`, `_auto:landscape`, `_auto:square`. Category stored name: `_system:Automatic`. Both `system = 1`. Display names strip the prefix.
- `kSquareTolerance = 0.03`: square when `min(w,h) / max(w,h) >= 0.97`; else portrait when `h > w`, else landscape.
- Unreadable dimensions are stored as `0, 0` (never NULL after a read attempt); such a photo gets only `photo` or `video`.
- Automatic tags never enter `content_tags`, XMP sidecars, the tag manager, alias or implication tables, or the add-a-tag suggestion list, and never count toward `is:untagged` or a photo's tag count.
- OQL canonical form is `is:<name>`; a bare name resolves to a user tag first, the automatic tag second.
- CLI: `omapic query --json` keeps `tags` user-only and adds `auto`; `omapic tags` omits automatic tags.
- Commit messages follow the repo style: imperative sentence subject, no `feat:` prefix, body explains why. End each with `Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>`.
- Build: `cmake --build build`; tests: `ctest --test-dir build --output-on-failure`. The build dir already exists and is configured with Ninja.

## Review Focus

1. A library where the user already has a tag literally named `portrait`: bare `portrait` in a query must mean the user tag, `is:portrait` the automatic one, and neither may merge or shadow the other. (Task 4 test `bareNamePrefersUserTag`.)
2. A JPEG whose EXIF orientation is 6 or 8 with a landscape pixel buffer must classify as portrait. (Task 3 test `orientedSizeSwapsForRotatedExif`.)
3. A video rotated 90° in its stream metadata must classify by display size. (Task 3, `readDisplaySize` honours rotation; test skipped when ffprobe is absent.)
4. An in-place edit that turns a landscape file into a portrait one must flip the tag on the next rescan and never leave both. (Task 9 test `inPlaceEditRecomputesAutoTags`.)
5. Trash-and-undo must bring the photo back with its dimensions and automatic tags without a disk read. (Task 2 test `restorePhotoRowKeepsDimensionsAndAutoTags`.)

---

### Task 1: Classification module

**Files:**
- Create: `src/autotags.h`, `src/autotags.cpp`
- Modify: `CMakeLists.txt:16-22` (add to `omapic-core`)
- Create: `tests/tst_autotags.cpp`
- Modify: `tests/CMakeLists.txt:44` (add `omapic_add_test(tst_autotags)`)

**Interfaces:**
- Produces:
  ```cpp
  namespace autotags {
  enum class Kind { Photo, Video, Portrait, Landscape, Square };
  constexpr double kSquareTolerance = 0.03;
  const QVector<Kind> &all();                 // the five, in the order above
  QString displayName(Kind);                  // "photo", "video", ...
  QString storedName(Kind);                   // "_auto:photo", ...
  bool isStoredName(const QString &name);     // starts with "_auto:"
  QString displayFromStored(const QString &); // strips the prefix, else unchanged
  bool kindFromDisplayName(const QString &folded, Kind &out); // "portrait" -> Portrait
  // Display size w×h (0,0 = unknown). Always one of Photo/Video; plus one
  // orientation when both sides are > 0.
  QVector<Kind> classify(bool isVideo, int width, int height);
  QString orientationName(const QStringList &autoNames); // "portrait"|"landscape"|"square"|""
  }
  ```

- [ ] **Step 1: Write the failing tests** in `tests/tst_autotags.cpp` (QTEST_GUILESS_MAIN, class `TestAutoTags`):

```cpp
void classifiesByDisplaySize()
{
    using autotags::Kind;
    QCOMPARE(autotags::classify(false, 4000, 3000), (QVector<Kind>{Kind::Photo, Kind::Landscape}));
    QCOMPARE(autotags::classify(false, 3000, 4000), (QVector<Kind>{Kind::Photo, Kind::Portrait}));
    QCOMPARE(autotags::classify(true, 1920, 1080), (QVector<Kind>{Kind::Video, Kind::Landscape}));
    QCOMPARE(autotags::classify(false, 1000, 1000), (QVector<Kind>{Kind::Photo, Kind::Square}));
    QCOMPARE(autotags::classify(false, 1000, 970), (QVector<Kind>{Kind::Photo, Kind::Square}));   // ratio 0.97: square
    QCOMPARE(autotags::classify(false, 970, 1000), (QVector<Kind>{Kind::Photo, Kind::Square}));
    QCOMPARE(autotags::classify(false, 1000, 969), (QVector<Kind>{Kind::Photo, Kind::Landscape})); // 0.969: not square
    QCOMPARE(autotags::classify(false, 969, 1000), (QVector<Kind>{Kind::Photo, Kind::Portrait}));
    QCOMPARE(autotags::classify(false, 0, 0), (QVector<Kind>{Kind::Photo}));   // unreadable: media type only
    QCOMPARE(autotags::classify(true, 0, 1080), (QVector<Kind>{Kind::Video}));
}
void namesRoundTrip()
{
    QCOMPARE(autotags::storedName(autotags::Kind::Portrait), QStringLiteral("_auto:portrait"));
    QCOMPARE(autotags::displayName(autotags::Kind::Square), QStringLiteral("square"));
    QVERIFY(autotags::isStoredName(QStringLiteral("_auto:video")));
    QVERIFY(!autotags::isStoredName(QStringLiteral("video")));
    QCOMPARE(autotags::displayFromStored(QStringLiteral("_auto:landscape")), QStringLiteral("landscape"));
    QCOMPARE(autotags::displayFromStored(QStringLiteral("beach")), QStringLiteral("beach"));
    autotags::Kind k;
    QVERIFY(autotags::kindFromDisplayName(QStringLiteral("portrait"), k));
    QCOMPARE(k, autotags::Kind::Portrait);
    QVERIFY(!autotags::kindFromDisplayName(QStringLiteral("beach"), k));
    QCOMPARE(autotags::all().size(), 5);
    QCOMPARE(autotags::orientationName({QStringLiteral("photo"), QStringLiteral("square")}), QStringLiteral("square"));
    QCOMPARE(autotags::orientationName({QStringLiteral("video")}), QString());
}
```

- [ ] **Step 2: Run** `cmake --build build 2>&1 | tail -5` — Expected: FAIL (tst_autotags target unknown / header missing). Add the CMake lines first so the failure is a compile error, not a missing target.

- [ ] **Step 3: Implement** `src/autotags.h/.cpp` with the interface above. `kindFromDisplayName` compares case-insensitively against `displayName` of each kind. `classify` returns `{Photo|Video}` then the orientation. `orientationName` returns the first of the three orientation display names present in the list.

- [ ] **Step 4: Run** `cmake --build build && ctest --test-dir build -R tst_autotags --output-on-failure` — Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/autotags.h src/autotags.cpp CMakeLists.txt tests/tst_autotags.cpp tests/CMakeLists.txt
git commit -m "Add the automatic tag vocabulary and orientation classifier"
```

---

### Task 2: Schema v18, reserved category and tags, dimension storage

**Files:**
- Modify: `src/database.h` (public API near `albumCategoryId()` at :156; `PhotoRowSnapshot` in `src/photo.h:170-178`; private near `ensureFavoritesAlbum()` :395; migration list :405-423)
- Modify: `src/database.cpp` (`kSchemaVersion` :24; `runMigrations` table :175-193; new `migrate_17_to_18`; `open()` :107-108; `resolveReservedIds` :740-752; `insertPhoto` :1658; `photoRow`/`restorePhotoRow` :2466-2494)
- Test: `tests/tst_schema.cpp`, `tests/tst_database.cpp`

**Interfaces:**
- Consumes: `autotags::*` from Task 1.
- Produces (public on `Database`):
  ```cpp
  int autoCategoryId() const;                 // -1 before open
  int autoTagId(autotags::Kind) const;        // -1 before open
  QSet<int> autoTagIds() const;               // the five ids
  bool isAutoTag(int tagId) const;
  // Store the display size and replace the photo's automatic tags to match
  // (media type from isVideoPath(path), orientation from w/h). 0,0 = unreadable.
  void setPhotoDimensions(int photoId, int width, int height);
  QVector<QPair<int, QString>> photosMissingDimensions();     // width IS NULL
  QVector<QPair<int, QString>> photosWithUnreadableDimensions(); // width = 0
  ```
  `PhotoRowSnapshot` gains `int width = -1; int height = -1;` (-1 = column NULL).
  Private: `void ensureAutoTags();` `void migrate_17_to_18();` members `int m_autoCategoryId = -1; int m_autoTagIds[5] = {-1,-1,-1,-1,-1};`

- [ ] **Step 1: Write the failing schema test** in `tests/tst_schema.cpp` (declare in the slots list, implement before `QTEST_GUILESS_MAIN`):

```cpp
void TestSchema::upgradesToV18AddsDimensionsAndAutoTags()
{
    { Database db; QVERIFY(db.open(dbPath(), QStringLiteral("c_v18_seed"))); }
    QSqlDatabase::removeDatabase(QStringLiteral("c_v18_seed"));
    execRaw(dbPath(), QStringLiteral(
        "ALTER TABLE photos DROP COLUMN width; ALTER TABLE photos DROP COLUMN height;"
        "DELETE FROM tags WHERE name LIKE '\\_auto:%' ESCAPE '\\';"
        "DELETE FROM tag_categories WHERE name = '_system:Automatic';"
        "INSERT INTO photos(path, added_at) VALUES ('/p/old.jpg', 1);"
        "PRAGMA user_version = 17;"));
    for (int pass = 0; pass < 2; ++pass) { // second open: idempotent
        {
            Database db;
            QVERIFY(db.open(dbPath(), QStringLiteral("c_v18")));
            QCOMPARE(readUserVersion(dbPath()), 18);
            QVERIFY(db.autoCategoryId() > 0);
            QCOMPARE(db.autoTagIds().size(), 5);
            QVERIFY(db.isAutoTag(db.autoTagId(autotags::Kind::Square)));
            QVERIFY(!db.isAutoTag(db.favoritesTagId()));
            QCOMPARE(db.photosMissingDimensions().size(), 1); // the legacy row awaits the backfill
            QSqlQuery q(QSqlDatabase::database(QStringLiteral("c_v18")));
            q.exec(QStringLiteral("SELECT COUNT(*) FROM tags WHERE name LIKE '\\_auto:%' ESCAPE '\\'"));
            QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 5);
            q.exec(QStringLiteral("SELECT system FROM tag_categories WHERE name = '_system:Automatic'"));
            QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 1);
        }
        QSqlDatabase::removeDatabase(QStringLiteral("c_v18"));
    }
    QVERIFY(backupFiles().isEmpty()); // additive: no backup written
}
```

- [ ] **Step 2: Write the failing database tests** in `tests/tst_database.cpp` (new section "Automatic tags"):

```cpp
void TestDatabase::setPhotoDimensionsReplacesAutoTags()
{
    const int photo = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("H1"));
    m_db->setPhotoDimensions(photo, 4000, 3000);
    QSet<int> ids = m_db->photoTagIds(photo);
    QVERIFY(ids.contains(m_db->autoTagId(autotags::Kind::Photo)));
    QVERIFY(ids.contains(m_db->autoTagId(autotags::Kind::Landscape)));
    QVERIFY(!ids.contains(m_db->autoTagId(autotags::Kind::Portrait)));
    m_db->setPhotoDimensions(photo, 3000, 4000); // the file was edited: landscape -> portrait
    ids = m_db->photoTagIds(photo);
    QVERIFY(ids.contains(m_db->autoTagId(autotags::Kind::Portrait)));
    QVERIFY(!ids.contains(m_db->autoTagId(autotags::Kind::Landscape)));
    m_db->setPhotoDimensions(photo, 0, 0); // unreadable: media type only
    ids = m_db->photoTagIds(photo);
    QVERIFY(ids.contains(m_db->autoTagId(autotags::Kind::Photo)));
    QCOMPARE((ids & m_db->autoTagIds()).size(), 1);
    QVERIFY(m_db->photosMissingDimensions().isEmpty());
    QCOMPARE(m_db->photosWithUnreadableDimensions().size(), 1);
    const int video = m_db->insertPhoto(QStringLiteral("/p/v.mp4"), QStringLiteral("H2"));
    m_db->setPhotoDimensions(video, 1080, 1080);
    QVERIFY(m_db->photoTagIds(video).contains(m_db->autoTagId(autotags::Kind::Video)));
    QVERIFY(m_db->photoTagIds(video).contains(m_db->autoTagId(autotags::Kind::Square)));
}
void TestDatabase::restorePhotoRowKeepsDimensionsAndAutoTags()
{
    const int photo = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("H1"));
    m_db->setPhotoDimensions(photo, 3000, 4000);
    const PhotoRowSnapshot row = m_db->photoRow(photo);
    QCOMPARE(row.width, 3000); QCOMPARE(row.height, 4000);
    m_db->deletePhoto(photo);
    const int back = m_db->restorePhotoRow(row);
    QVERIFY(back > 0);
    QVERIFY(m_db->photoTagIds(back).contains(m_db->autoTagId(autotags::Kind::Portrait)));
    QVERIFY(m_db->photosMissingDimensions().isEmpty());
}
```

- [ ] **Step 3: Run** `cmake --build build && ctest --test-dir build -R 'tst_schema|tst_database' --output-on-failure` — Expected: compile FAIL (missing members).

- [ ] **Step 4: Implement** in `database.h/.cpp`:
  - `kSchemaVersion = 18`; `{18, &Database::migrate_17_to_18, nullptr}`; `migrate_17_to_18()` adds `photos.width INTEGER` and `photos.height INTEGER` guarded by `hasColumn`.
  - `ensureAutoTags()`: INSERT OR IGNORE the `_system:Automatic` category (`system = 1`), force `system = 1`, cache id; for each `autotags::all()` INSERT OR IGNORE `tags(name, category_id, system) VALUES(stored, cat, 1)`, force `category_id`/`system`, cache id. Call after `ensureFavoritesAlbum()` in `open()`. Extend `resolveReservedIds()` to look up the same ids without creating.
  - `setPhotoDimensions`: `UPDATE photos SET width = ?, height = ?`; compute `autotags::classify(isVideoPath(path), w, h)` (fetch path via `photoPath`); delete `photo_tags` rows for this photo whose `tag_id` is in `autoTagIds()`; `linkPhotoTag` each classified id. Never touches `content_tags`.
  - `photosMissingDimensions`: `WHERE width IS NULL`; `photosWithUnreadableDimensions`: `WHERE width = 0`.
  - `photoRow` selects `width, height` (NULL → -1); `restorePhotoRow` calls `setPhotoDimensions(id, row.width, row.height)` when `row.width >= 0`.
  - Include `autotags.h` from `database.h` (the public API uses `autotags::Kind`).

- [ ] **Step 5: Run** the two test binaries — Expected: PASS, and every pre-existing test still passes.

- [ ] **Step 6: Commit**

```bash
git add src/database.h src/database.cpp src/photo.h tests/tst_schema.cpp tests/tst_database.cpp
git commit -m "Store photo dimensions and the reserved automatic tags (schema v18)"
```

---

### Task 3: Display size reading

**Files:**
- Modify: `src/photometadata.h` (`ImportMetadata` :38-42; new function)
- Modify: `src/photometadata.cpp` (`readImportMetadata` :141-215; video ffprobe call pattern at :229-256)
- Test: `tests/tst_import.cpp` (new slots; uses `QImage`, exiv2 already included)

**Interfaces:**
- Produces:
  ```cpp
  struct ImportMetadata { ...; int width = 0; int height = 0; }; // display size, 0 = unknown
  // The display size after EXIF orientation (images) or stream rotation
  // (videos). Invalid QSize when unreadable or ffprobe is unavailable.
  QSize readDisplaySize(const QString &path, bool isVideo);
  ```

- [ ] **Step 1: Write the failing tests** in `tests/tst_import.cpp`:

```cpp
void TestImport::readDisplaySizeOfPlainImage()
{
    const QString p = pics() + QStringLiteral("/wide.png");
    QImage img(40, 20, QImage::Format_RGB32); img.fill(Qt::red); QVERIFY(img.save(p, "PNG"));
    QCOMPARE(readDisplaySize(p, false), QSize(40, 20));
    const ImportMetadata meta = readImportMetadata(p, false);
    QCOMPARE(meta.width, 40); QCOMPARE(meta.height, 20);
    QVERIFY(!readDisplaySize(pics() + QStringLiteral("/missing.png"), false).isValid());
    writeFile(pics() + QStringLiteral("/junk.jpg"), "not an image");
    QVERIFY(!readDisplaySize(pics() + QStringLiteral("/junk.jpg"), false).isValid());
}
void TestImport::orientedSizeSwapsForRotatedExif()
{
    if (!QImageWriter::supportedImageFormats().contains("jpeg"))
        QSKIP("no JPEG writer");
    const QString p = pics() + QStringLiteral("/rotated.jpg");
    QImage img(40, 20, QImage::Format_RGB32); img.fill(Qt::blue); QVERIFY(img.save(p, "JPEG"));
    try {
        auto image = Exiv2::ImageFactory::open(p.toStdString());
        image->readMetadata();
        Exiv2::ExifData exif = image->exifData();
        exif["Exif.Image.Orientation"] = uint16_t(6); // rotate 90° CW on display
        image->setExifData(exif);
        image->writeMetadata();
    } catch (const std::exception &e) { QFAIL(e.what()); }
    QCOMPARE(readDisplaySize(p, false), QSize(20, 40));
    const ImportMetadata meta = readImportMetadata(p, false);
    QCOMPARE(meta.width, 20); QCOMPARE(meta.height, 40);
}
```
```cpp
void TestImport::readDisplaySizeHonoursVideoRotation()
{
    if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()
        || QStandardPaths::findExecutable(QStringLiteral("ffprobe")).isEmpty())
        QSKIP("ffmpeg/ffprobe not installed");
    const QString plain = pics() + QStringLiteral("/plain.mp4"), rotated = pics() + QStringLiteral("/rotated.mp4");
    auto make = [](const QString &out, const QStringList &extra) {
        QProcess p;
        p.start(QStringLiteral("ffmpeg"), QStringList{QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("color=c=red:s=64x32:d=0.2")}
                + extra + QStringList{QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), out});
        return p.waitForFinished(20000) && p.exitCode() == 0;
    };
    QVERIFY(make(plain, {}));
    QVERIFY(make(rotated, {QStringLiteral("-metadata:s:v"), QStringLiteral("rotate=90")}));
    QCOMPARE(readDisplaySize(plain, true), QSize(64, 32));
    QCOMPARE(readDisplaySize(rotated, true), QSize(32, 64)); // rotated 90°: shown tall
}
```
Add `#include <QImageWriter>`, `#include <QProcess>`, `#include <QSize>`, `#include <QStandardPaths>`. If ffmpeg writes the rotation as a display-matrix side data entry instead of (or as well as) the `rotate` tag, the reader must accept either; the test holds for both.

- [ ] **Step 2: Run** `cmake --build build && ctest --test-dir build -R tst_import --output-on-failure` — Expected: compile FAIL (`readDisplaySize` undeclared).

- [ ] **Step 3: Implement.** Factor two file-local helpers in `photometadata.cpp`: `int exifOrientation(const Exiv2::ExifData &)` (0 when absent) and `QSize orientedImageSize(const QString &path, int orientation)` (QImageReader::size, swapped for 5–8). `readImportMetadata` reads the orientation inside its existing exiv2 open and fills `width/height` from `orientedImageSize`; for videos it calls `readDisplaySize`. `readDisplaySize` for images does its own exiv2 open plus `orientedImageSize`; for videos it runs ffprobe with `-select_streams v:0 -show_entries stream=width,height:stream_tags=rotate:stream_side_data=rotation -of json` and swaps when `|rotation| % 180 == 90` (side data `rotation`, else tag `rotate`). Keep the existing 3 s / 5 s timeouts. Refactor `readPhotoMetadata` (:258-320) to use `exifOrientation`/`orientedImageSize` so the details pane and the classifier can't disagree.

- [ ] **Step 4: Run** the test — Expected: PASS (the JPEG test may SKIP on a machine without a JPEG plugin; note it).

- [ ] **Step 5: Commit**

```bash
git add src/photometadata.h src/photometadata.cpp tests/tst_import.cpp
git commit -m "Read a photo's display size at import, honouring EXIF orientation and video rotation"
```

---

### Task 4: OQL `is:<name>` predicates

**Files:**
- Modify: `src/oql.h` (`Vocabulary` :60-73, `MapVocabulary` :77-97, `EvalContext` :222-230)
- Modify: `src/oql.cpp` (`MapVocabulary::resolve/name/names`, `emitNode` Tag case, `matches` Untagged case)
- Modify: `src/oqlparser.cpp` (`parsePredicate` Is case :395-417; `tokenize` Is case :604-610 and bare/quoted tag cases :580-590, :643-650)
- Modify: `src/library.cpp` `tokenizeQuery` :1668-1710 (a Predicate token with `nameKind == Tag` and `id >= 0` is an automatic tag: `kind` stays `""`, `name` is `"is"`, `value` the display name; the `infos` lookup is skipped). Note `fillVocabulary` does not call `addAutoTag` until Task 5, so against a real library `is:portrait` only resolves after Task 5; the unit tests here use hand-built vocabularies.
- Test: `tests/tst_oql.cpp`, `tests/tst_photofiltermodel.cpp`

**Interfaces:**
- Produces on `Vocabulary` (pure virtual) and `MapVocabulary`:
  ```cpp
  virtual int resolveAuto(const QString &folded) const = 0; // automatic tag id for a display name, -1
  virtual bool isAutoTag(int tagId) const = 0;
  virtual QStringList autoNames() const = 0;                // display names, autotags::all() order
  void MapVocabulary::addAutoTag(int id, const QString &displayName);
  ```
  `MapVocabulary::resolve(Tag, folded)`: user table first, then `resolveAuto`. `name(Tag, autoId)` returns the display name. `names(Tag)` excludes automatic names.
  `EvalContext::autoTagIds` (QSet<int>): ignored by `is:untagged` alongside `albumTagIds`.
  Parser: `is:<autoName>` → `Node::tag(autoId, displayName)`. Unknown `is:` suggestions: quoted-tag suggestion, `is:fav`, `is:untagged`, then `is:<each autoName>`.
  Formatter: a Tag node whose id `isAutoTag` emits `is:<displayName>` as a non-name piece.
  Tokenizer: `is:<autoName>`, a bare name resolving to an automatic id, and a quoted name resolving to one all yield `Token::Predicate` with `name = "is"`, `value = displayName`, `id = autoId`, `nameKind = NameKind::Tag`.

- [ ] **Step 1: Write the failing tests** in `tests/tst_oql.cpp`. Extend the fixture: constants `kAutoPhoto = 400, kAutoVideo, kAutoPortrait, kAutoLandscape, kAutoSquare`; in `initTestCase` add `v->addAutoTag(kAuto…, "photo"|...)` to both vocabularies, plus a user tag `{Portrait, "portrait"}` (new enum value) **only** in `m_vocabDF` so one vocabulary has the collision and one doesn't.

```cpp
void TestOql::predicateIsAutoTags()
{
    QCOMPARE(parsed(QStringLiteral("is:portrait"), m_vocab), Node::tag(kAutoPortrait, QStringLiteral("portrait")));
    QCOMPARE(parsed(QStringLiteral("IS:Video beach"), m_vocab),
             Node::andOf({Node::tag(kAutoVideo, QStringLiteral("video")), Node::tag(Beach, QStringLiteral("beach"))}));
    QCOMPARE(canon(QStringLiteral("is:square | is:fav"), m_vocab), QStringLiteral("is:square | is:fav"));
    QCOMPARE(canon(QStringLiteral("landscape"), m_vocab), QStringLiteral("is:landscape")); // bare name, no user tag
    const ParseResult r = parse(QStringLiteral("is:tall"), m_vocab);
    QVERIFY(!r.ok());
    QCOMPARE(r.error.suggestions, QStringList({QStringLiteral("is:fav"), QStringLiteral("is:untagged"), QStringLiteral("is:photo"),
             QStringLiteral("is:video"), QStringLiteral("is:portrait"), QStringLiteral("is:landscape"), QStringLiteral("is:square")}));
}
void TestOql::bareNamePrefersUserTag()
{
    QCOMPARE(parsed(QStringLiteral("portrait"), m_vocabDF), Node::tag(Portrait, QStringLiteral("portrait")));
    QCOMPARE(parsed(QStringLiteral("is:portrait"), m_vocabDF), Node::tag(kAutoPortrait, QStringLiteral("portrait")));
    QCOMPARE(canon(QStringLiteral("portrait is:portrait"), m_vocabDF), QStringLiteral("portrait is:portrait"));
    QCOMPARE(parsed(QStringLiteral("\"portrait\""), m_vocabDF), Node::tag(Portrait, QStringLiteral("portrait")));
    QVERIFY(!m_vocabDF.names(NameKind::Tag).contains(QStringLiteral("landscape")));
    QCOMPARE(m_vocabDF.autoNames().size(), 5);
}
void TestOql::untaggedIgnoresAutoTags()
{
    EvalContext ctx; ctx.albumTagIds = {kFavorites}; ctx.autoTagIds = {kAutoPhoto, kAutoPortrait};
    QVERIFY(matches(Node::untagged(), {kAutoPhoto, kAutoPortrait, kFavorites}, ctx));
    QVERIFY(!matches(Node::untagged(), {kAutoPhoto, Beach}, ctx));
}
void TestOql::tokenizeAutoTagsAsPredicates()
{
    for (const QString &text : {QStringLiteral("is:portrait"), QStringLiteral("portrait"), QStringLiteral("\"portrait\"")}) {
        const QVector<Token> toks = tokenize(text, m_vocab);
        QCOMPARE(toks.size(), 1);
        QCOMPARE(toks[0].kind, Token::Predicate);
        QCOMPARE(toks[0].name, QStringLiteral("is"));
        QCOMPARE(toks[0].value, QStringLiteral("portrait"));
        QCOMPARE(toks[0].id, kAutoPortrait);
    }
    QCOMPARE(tokenize(QStringLiteral("portrait"), m_vocabDF)[0].kind, Token::Tag); // the user tag
}
```
Also extend `roundTripProperty`'s `randomTree` to sometimes emit an automatic tag node, so `parse(format(t)) == t` covers `is:` leaves.

In `tests/tst_photofiltermodel.cpp::albumModeEvaluatesFullQueries`, give photo 4 an extra automatic id (e.g. `{trip, 90}`) and set `ctx.autoTagIds = {90}`; the `1003` assertion stays `{4, 5}`.

- [ ] **Step 2: Run** `cmake --build build && ctest --test-dir build -R 'tst_oql|tst_photofiltermodel' --output-on-failure` — Expected: FAIL.

- [ ] **Step 3: Implement** per the Interfaces block. In `MapVocabulary` keep a second table for automatic names (`byFolded`, `byId`, ordered names). `emitNode` Tag case: `if (vocab.isAutoTag(n.id)) out.append({"is:" + leafName(n, vocab), false}) else …`. Parser `Is` case: after fav/untagged, `const int autoId = m_vocab.resolveAuto(value); if (autoId >= 0) n = Node::tag(autoId, m_vocab.name(NameKind::Tag, autoId));`. Parser bare/quoted tag: `resolve(Tag, …)` already falls through to automatic ids via `MapVocabulary::resolve`, so no parser change there; but `Note` text and `longestMatch` need nothing. Tokenizer: in the Is branch, accept `resolveAuto`; in the bare and quoted branches, when `vocab.isAutoTag(id)` build the Predicate token described above. Untagged: `if (!ctx.albumTagIds.contains(t) && !ctx.autoTagIds.contains(t)) return false;`. Update the `tst_querybuilder` `MockLibrary` only if it fails to compile (it implements its own `tokenizeQuery` over `oql::Token`, so it should not).

- [ ] **Step 4: Run** `ctest --test-dir build --output-on-failure` — Expected: PASS across the suite.

- [ ] **Step 5: Commit**

```bash
git add src/oql.h src/oql.cpp src/oqlparser.cpp src/library.cpp tests/tst_oql.cpp tests/tst_photofiltermodel.cpp
git commit -m "Query automatic tags as is:<name> in OQL"
```

---

### Task 5: Three kinds of tag in the database queries

**Files:**
- Modify: `src/photo.h` (`Photo` :35-72, `TagInfo` :74-83)
- Modify: `src/database.h`, `src/database.cpp`: `nonSystemTagClause` :1237-1245, `loadPhotos` :1247-1341, `loadTags` :1343, `activeTags` :1394, `coOccurringTags` :1440, `facetTags` :1499, `allTagNames`, `photoTags` :2496, `tagSampleCandidates`, `sidecarTagsForPhoto` :958, `backfillContentTags`, `ensureTag`, `tagIdByName` :1995, `resolveTagName` :2157, `renameTag` :2018, `setTagCategory`, `linkTagToContent`, `unlinkTagFromContent`, `rememberContentTag`, `applyTagRecorded`, `createAlias`, `addImplication`, `fillVocabulary`, `evalContext`
- Test: `tests/tst_database.cpp`

**Interfaces:**
- Consumes: Task 2 ids; Task 4's `EvalContext::autoTagIds` and `MapVocabulary::addAutoTag`.
- Produces:
  - `Photo` gains `QStringList autoTagNames;` (display names, sorted in `autotags::all()` order), included in `operator==`. `tagNames` stays user-only.
  - `TagInfo` gains `bool automatic = false;` For an automatic tag: `name` is the display name, `categoryName` empty, `colorSlot = -1`, `categoryId = autoCategoryId()`.
  - Private `QString visibleTagClause(const QString &alias) const;` = not in a system category OR in the automatic category. `nonSystemTagClause` keeps its meaning (user tags only).
  - Private `void finishTagInfo(TagInfo &) const;` applies the automatic presentation above.
  - Fills `oql::EvalContext::autoTagIds` and calls `MapVocabulary::addAutoTag`, both from Task 4.

- [ ] **Step 1: Write the failing tests** in `tests/tst_database.cpp`:

```cpp
void TestDatabase::autoTagsAreVisibleButNotUserTags()
{
    const int folder = m_db->insertFolder(QStringLiteral("/lib"));
    Q_UNUSED(folder);
    const int photo = m_db->insertPhoto(QStringLiteral("/lib/a.jpg"), QStringLiteral("H1"));
    m_db->setPhotoDimensions(photo, 3000, 4000);
    const int beach = m_db->ensureTag(QStringLiteral("beach"));
    QVERIFY(m_db->linkPhotoTag(photo, beach));

    // Sidebar / facets / chips: automatic tags present, presented by display name, flagged.
    QStringList active; bool sawAuto = false;
    for (const TagInfo &t : m_db->activeTags()) { active << t.name; if (t.automatic) { sawAuto = true; QCOMPARE(t.colorSlot, -1); QVERIFY(t.categoryName.isEmpty()); } }
    QVERIFY(sawAuto);
    QVERIFY(active.contains(QStringLiteral("portrait")) && active.contains(QStringLiteral("photo")) && active.contains(QStringLiteral("beach")));
    QVERIFY(!active.contains(QStringLiteral("_auto:portrait")));
    QStringList facet; for (const TagInfo &t : m_db->facetTags({}, {beach}, true)) facet << t.name;
    QVERIFY(facet.contains(QStringLiteral("portrait")));
    QStringList chips; for (const TagInfo &t : m_db->photoTags(photo)) chips << t.name;
    QVERIFY(chips.contains(QStringLiteral("portrait")) && chips.contains(QStringLiteral("beach")));

    // Manager / autocomplete / samples: user tags only.
    QStringList managed; for (const TagInfo &t : m_db->loadTags()) managed << t.name;
    QCOMPARE(managed, QStringList{QStringLiteral("beach")});
    QCOMPARE(m_db->allTagNames(), QStringList{QStringLiteral("beach")});
    const QVector<TagSampleCandidate> pool = m_db->tagSampleCandidates(beach, 5);
    QCOMPARE(pool.size(), 1);
    QVERIFY((pool.first().tagIds & m_db->autoTagIds()).isEmpty());

    // loadPhotos splits the names.
    for (const Photo &p : m_db->loadPhotos()) {
        QCOMPARE(p.tagNames, QStringList{QStringLiteral("beach")});
        QCOMPARE(p.autoTagNames, (QStringList{QStringLiteral("photo"), QStringLiteral("portrait")}));
        QVERIFY(p.tagIds.contains(m_db->autoTagId(autotags::Kind::Portrait)));
    }
}
void TestDatabase::autoTagsStayOutOfArchiveAndSidecar()
{
    const int photo = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("H1"));
    m_db->setPhotoDimensions(photo, 4000, 3000);
    m_db->backfillContentTags();
    const int portrait = m_db->autoTagId(autotags::Kind::Portrait), landscape = m_db->autoTagId(autotags::Kind::Landscape);
    m_db->rememberContentTag(QStringLiteral("H1"), landscape);          // refused
    const TagApplyRecord rec = m_db->applyTagRecorded(photo, portrait); // refused
    QVERIFY(!rec.changedAnything());
    QSqlQuery q(QSqlDatabase::database(m_conn));
    q.exec(QStringLiteral("SELECT COUNT(*) FROM content_tags"));
    QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 0);
    QString hash; QStringList flat, albums; QList<QPair<QString, QString>> categorized; bool fav = false;
    m_db->sidecarTagsForPhoto(photo, hash, flat, categorized, albums, fav);
    QVERIFY(flat.isEmpty()); QVERIFY(categorized.isEmpty());
}
void TestDatabase::autoTagsRefuseMutation()
{
    const int photo = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("H1"));
    m_db->setPhotoDimensions(photo, 4000, 3000);
    const int landscape = m_db->autoTagId(autotags::Kind::Landscape);
    const int portrait = m_db->autoTagId(autotags::Kind::Portrait);
    m_db->unlinkTagFromContent(photo, landscape);
    QVERIFY(m_db->photoTagIds(photo).contains(landscape));           // still there
    m_db->linkTagToContent(photo, portrait);
    QVERIFY(!m_db->photoTagIds(photo).contains(portrait));           // not added by hand
    m_db->renameTag(landscape, QStringLiteral("wide"));
    QCOMPARE(m_db->tagName(landscape), QStringLiteral("_auto:landscape"));
    m_db->deleteTag(landscape);
    QVERIFY(m_db->isAutoTag(landscape) && !m_db->tagName(landscape).isEmpty());
    const int cat = m_db->insertCategory(QStringLiteral("Mine"), 0);
    m_db->setTagCategory(landscape, cat);
    QCOMPARE(m_db->tagCategoryId(landscape), m_db->autoCategoryId());
    const int beach = m_db->ensureTag(QStringLiteral("beach"));
    m_db->setTagCategory(beach, m_db->autoCategoryId());               // a user tag can't join the category
    QCOMPARE(m_db->tagCategoryId(beach), -1);
    QVERIFY(!m_db->createAlias(QStringLiteral("tall"), portrait));
    m_db->addImplication(beach, portrait); m_db->addImplication(portrait, beach);
    QVERIFY(m_db->implications().isEmpty());
    // A typed name never reaches an _auto: row; "portrait" is a fresh user tag.
    QCOMPARE(m_db->tagIdByName(QStringLiteral("_auto:portrait")), -1);
    QCOMPARE(m_db->resolveTagName(QStringLiteral("portrait")), -1);
    const int userPortrait = m_db->ensureTag(QStringLiteral("portrait"));
    QVERIFY(userPortrait > 0 && userPortrait != portrait && !m_db->isAutoTag(userPortrait));
    QCOMPARE(m_db->ensureTag(QStringLiteral("_auto:square")), -1);
}
void TestDatabase::vocabularyAndContextCarryAutoTags()
{
    const int userPortrait = m_db->ensureTag(QStringLiteral("portrait"));
    oql::MapVocabulary v; m_db->fillVocabulary(v);
    QCOMPARE(v.resolve(oql::NameKind::Tag, QStringLiteral("portrait")), userPortrait); // user tag wins
    QCOMPARE(v.resolve(oql::NameKind::Tag, QStringLiteral("landscape")), m_db->autoTagId(autotags::Kind::Landscape));
    QVERIFY(!v.names(oql::NameKind::Tag).contains(QStringLiteral("landscape")));      // not a listed tag
    QCOMPARE(v.resolve(oql::NameKind::Category, QStringLiteral("automatic")), -1);
    const oql::EvalContext ctx = m_db->evalContext();
    QCOMPARE(ctx.autoTagIds, m_db->autoTagIds());
}
```

- [ ] **Step 2: Run** `cmake --build build && ctest --test-dir build -R tst_database --output-on-failure` — Expected: FAIL.

- [ ] **Step 3: Implement**, in `database.cpp`:
  - `visibleTagClause(alias)`: `"(%1.category_id IS NULL OR %1.category_id = <auto> OR %1.category_id NOT IN (SELECT id FROM tag_categories WHERE system = 1))"`. Use it in `activeTags`, `coOccurringTags`, `photoTags`. Leave `nonSystemTagClause` in `loadTags`, `allTagNames`, `tagSampleCandidates`.
  - `finishTagInfo`: when `categoryId == m_autoCategoryId`, set `automatic`, strip the name, blank the category name, `colorSlot = -1`. Call after every `readCategory` in those three loaders (and thereby `facetTags`).
  - `facetTags` sort: automatic first in `autotags::all()` order, then user tags by name.
  - `loadPhotos`: resolve `autoIds = autoTagIds()`; a tag in that set goes to `autoTagNames` (display name) not `tagNames`; sort `autoTagNames` by `autotags::all()` order.
  - `sidecarTagsForPhoto`: `else if (isAutoTag(tagId)) continue;` before the flat/categorized branch.
  - `backfillContentTags`: join `tags t` and add `AND (t.category_id IS NULL OR t.category_id <> <auto>)`.
  - Guards returning early for `isAutoTag(tagId)`: `linkTagToContent`, `unlinkTagFromContent`, `rememberContentTag`, `applyTagRecorded` (return the empty record), `renameTag`, `setTagCategory` (also when `categoryId == m_autoCategoryId`), `createAlias` (return false), `addImplication` (either side). `deleteTag` already refuses `system = 1`.
  - Name guards: `ensureTag`, `tagIdByName`, `resolveTagName` return -1 when `autotags::isStoredName(name)` (after sanitizing). Note `tagIdByName` is used internally by `ensureFavoritesAlbum`-style lookups only through `_album:` names, so the guard is safe; keep `ensureAutoTags` on its own raw `SELECT`.
  - `fillVocabulary`: `_auto:` names → `vocab.addAutoTag(id, display)`; the `tag_categories WHERE system = 0` filter already hides the category.
  - `evalContext`: `ctx.autoTagIds = autoTagIds();`

- [ ] **Step 4: Run** `ctest --test-dir build -R tst_database --output-on-failure` — Expected: PASS, including all pre-existing tests.

- [ ] **Step 5: Commit**

```bash
git add src/photo.h src/database.h src/database.cpp tests/tst_database.cpp
git commit -m "Treat automatic tags as visible but read-only throughout the database layer"
```

---

### Task 6: Library and worker integration

**Files:**
- Modify: `src/libraryworker.cpp` (`runMigration` :71-92; `importDirectory` :143-150; `rescan` second pass :280-300 and after; `addTagToPhotos`/`removeTagFromPhotos` rely on Task 5 guards)
- Modify: `src/library.cpp` (`applyTags` ~:1182; `removeTag` :1209; `removeTagFromPhotos` :1264; `relinkTag` :1117; `commonTags` :1843-1891; `tagSuggestions` :1960)
- Modify: `src/photomodel.h/.cpp` (`setTagsForId` signature; roles; `buildSearchFold`)
- Modify: `src/cli.cpp` (`photoJson` :340-354)
- Modify: `src/clicompletion.cpp` (:111, :116, :267, :269, :437-440)
- Test: `tests/tst_import.cpp`, `tests/tst_cli.cpp`

**Interfaces:**
- Produces:
  - `PhotoModel::setTagsForId(int photoId, const QSet<int> &ids, const QStringList &names, const QStringList &autoNames, bool favorite)`.
  - `PhotoModel` roles `AutoTagsRole` ("autoTags", QStringList) and `OrientationRole` ("orientation", QString from `autotags::orientationName`). `PhotoFilterModel::photoAt` (:252-262) adds `"orientation"` and `"autoTags"` keys.
  - `commonTags` rows gain `"automatic": bool`; automatic rows sort first (in `autotags::all()` order), then the existing order.
  - `tagSuggestions()` skips `t.automatic`.
  - CLI JSON row gains `"auto": [..]`.

- [ ] **Step 1: Write the failing import tests** in `tests/tst_import.cpp`:

```cpp
void TestImport::importAssignsAutoTags()
{
    const QString wide = pics() + QStringLiteral("/wide.png"), tall = pics() + QStringLiteral("/tall.png"), sq = pics() + QStringLiteral("/sq.png");
    { QImage i(40, 20, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(wide, "PNG")); }
    { QImage i(20, 40, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(tall, "PNG")); }
    { QImage i(30, 30, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(sq, "PNG")); }
    m_worker->importDirectory(pics());
    QCOMPARE(autoTagsOf(wide), (QStringList{QStringLiteral("photo"), QStringLiteral("landscape")}));
    QCOMPARE(autoTagsOf(tall), (QStringList{QStringLiteral("photo"), QStringLiteral("portrait")}));
    QCOMPARE(autoTagsOf(sq), (QStringList{QStringLiteral("photo"), QStringLiteral("square")}));
    QVERIFY(tagsOf(wide).isEmpty()); // user tag list untouched
}
void TestImport::migrationBackfillsDimensions()
{
    const QString tall = pics() + QStringLiteral("/tall.png");
    { QImage i(20, 40, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(tall, "PNG")); }
    { Database db; QVERIFY(db.open(dbFile(), QStringLiteral("mig"))); QVERIFY(db.insertPhoto(tall, QStringLiteral("H")) > 0); }
    QSqlDatabase::removeDatabase(QStringLiteral("mig"));
    QSignalSpy spy(m_worker, &LibraryWorker::migrationFinished);
    m_worker->runMigration();
    QCOMPARE(spy.takeFirst().at(0).toBool(), true);
    QCOMPARE(autoTagsOf(tall), (QStringList{QStringLiteral("photo"), QStringLiteral("portrait")}));
    m_worker->runMigration(); // nothing left: no change reported
    QCOMPARE(spy.takeFirst().at(0).toBool(), false);
}
void TestImport::rescanRetriesUnreadableDimensions()
{
    const QString p = pics() + QStringLiteral("/late.png");
    { QImage i(20, 40, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(p, "PNG")); }
    m_worker->importDirectory(pics());
    { Database db; QVERIFY(db.open(dbFile(), QStringLiteral("zero"))); // pretend it was unreadable at import
      for (const Photo &ph : db.loadPhotos()) if (ph.path == p) db.setPhotoDimensions(ph.id, 0, 0); }
    QSqlDatabase::removeDatabase(QStringLiteral("zero"));
    QCOMPARE(autoTagsOf(p), QStringList{QStringLiteral("photo")});
    QSignalSpy spy(m_worker, &LibraryWorker::rescanFinished);
    m_worker->rescan(0);
    QCOMPARE(spy.takeFirst().at(0).toBool(), true);
    QCOMPARE(autoTagsOf(p), (QStringList{QStringLiteral("photo"), QStringLiteral("portrait")}));
}
```
Add a helper `QStringList autoTagsOf(const QString &path)` mirroring `tagsOf` but returning `p.autoTagNames`. (`inPlaceEditRecomputesAutoTags` lands in Task 9 after the whole path is wired; it needs nothing further from this task.)

- [ ] **Step 2: Write the failing CLI test** in `tests/tst_cli.cpp`, inside `queryOutputShapes()` after the existing `tags` assertion, and in `seedLibrary()` give `a.jpg` dimensions via `db.setPhotoDimensions(id, 4000, 3000)` once its id is known:

```cpp
    QCOMPARE(a.value(QStringLiteral("auto")).toArray(), (QJsonArray{QStringLiteral("photo"), QStringLiteral("landscape")}));
```
And in `listCommands()` (or a new `tagsCommandOmitsAutoTags`): `run({"tags"}, &out)`; `QVERIFY(!out.contains(QStringLiteral("landscape")))`.

- [ ] **Step 3: Run** `cmake --build build && ctest --test-dir build -R 'tst_import|tst_cli' --output-on-failure` — Expected: FAIL.

- [ ] **Step 4: Implement**:
  - Worker `importDirectory` and the rescan insert branch: after `insertPhoto`, `m_db.setPhotoDimensions(id, meta.width, meta.height)`.
  - Worker `runMigration`: after the `taken_at` loop, walk `photosMissingDimensions()` with the same progress pattern ("Preparing library…"), `readDisplaySize` → `setPhotoDimensions(id, sz.isValid() ? sz.width() : 0, sz.isValid() ? sz.height() : 0)`; `migrationFinished(total > 0 || takenTotal > 0 || dimsTotal > 0)`.
  - Worker `rescan`: in the `newHash != r.hash` branch, re-read and `setPhotoDimensions`. After the second pass: for each `photosWithUnreadableDimensions()` whose path `QFile::exists`, `readDisplaySize`; when valid, `setPhotoDimensions` and `changed = true`.
  - `Library::applyTags`: build `names` from non-automatic `photoTags` entries and `autoNames` from automatic ones; call the new `setTagsForId`.
  - `Library::removeTag`, `removeTagFromPhotos`, `relinkTag`: early return when `m_db.isAutoTag(tagId)`.
  - `commonTags`: add `automatic` key; sort automatic first.
  - `tagSuggestions`: `if (t.automatic) continue;`
  - `PhotoModel`: new roles, `buildSearchFold` appends folded `autoTagNames`, `setTagsForId` stores them and signals `AutoTagsRole, OrientationRole` too. `TagCountRole` unchanged (`tagNames.size()`).
  - `PhotoFilterModel::photoAt`: add `orientation` and `autoTags`.
  - CLI `photoJson`: `o.insert("auto", QJsonArray::fromStringList(p.autoTagNames))`. Completion scripts: add `photo video portrait landscape square` after `fav untagged` in the zsh `values=`, the `is\::` description, the bash `_omapic_add is:...` line, and the fish `printf` lines.

- [ ] **Step 5: Run** `ctest --test-dir build --output-on-failure` — Expected: all PASS (including `completion*` syntax tests, which may SKIP without the shells).

- [ ] **Step 6: Commit**

```bash
git add src/libraryworker.cpp src/library.cpp src/photomodel.h src/photomodel.cpp src/photofiltermodel.cpp src/cli.cpp src/clicompletion.cpp tests/tst_import.cpp tests/tst_cli.cpp
git commit -m "Assign automatic tags on import, backfill and rescan, and expose them to the model and CLI"
```

---

### Task 7: Chip icon and the filter sidebar

**Files:**
- Create: `qml/AutoTagIcon.qml`
- Modify: `CMakeLists.txt:35-56` (add `qml/AutoTagIcon.qml` to QML_FILES)
- Modify: `src/tagmodel.h` (roles), `src/tagmodel.cpp` (`data`, `roleNames`)
- Modify: `qml/TagSidebar.qml` (:118-200 chip flow; :205-215 empty-state)

**Interfaces:**
- Produces: `AutoTagIcon { property string name; property color color; implicitWidth/Height: 12 }` drawing with `Canvas`: photo = frame + mountain polyline, video = frame + play triangle, portrait = tall rounded rect, landscape = wide rounded rect, square = square. Strokes 1.5px in `color`.
- `TagModel::AutomaticRole` → role name `"automatic"` (bool, from `TagInfo::automatic`).

- [ ] **Step 1: Add the role** to `TagModel` and the QML file to CMake; build: `cmake --build build` — Expected: PASS (no behaviour change yet).

- [ ] **Step 2: Implement `AutoTagIcon.qml`** per the shapes above; repaint on `color`/`name` change (`onColorChanged: requestPaint()`).

- [ ] **Step 3: Restructure `TagSidebar.qml`**: inside the `ScrollView`, replace the single `Flow` with a `ColumnLayout` holding: `Label { text: qsTr("Automatic") }` (visible when any automatic chip is visible), `Flow` A (Repeater over `root.tagModel`, delegate visible only when `automatic && matches search`), `Label { text: qsTr("Your tags") }` (visible when the Automatic caption is visible and any user chip is visible), `Flow` B (same Repeater, `!automatic`). Factor the chip into an inline `component TagChip: Rectangle` used by both. Chip styling when `automatic`: `color: selected ? sys.mid : sys.alternateBase`, `border.color: sys.mid`, `border.width: 1`, no tooltip, a `RowLayout` of `AutoTagIcon { name: chip.name; color: label color }` + the label. Caption style: `font.pixelSize: 11; color: palette.placeholderText`. `matchCount` and the empty-state label count user chips only (`rep.count` → count of non-automatic rows; add `Q_INVOKABLE int userTagCount() const` to `TagModel` if needed).

- [ ] **Step 4: Verify** by running the app against a copy of the real library. The gallery has no library flag; it reads `$XDG_DATA_HOME/omapic/library.db`, so point that at a copy (the copy keeps the real library on v17 until the user upgrades for real):
  ```bash
  D=/tmp/claude-1000/-home-ian/0992e291-ebc6-4886-913c-180ceb9ebe37/scratchpad/xdg/omapic
  mkdir -p "$D" && cp ~/.local/share/omapic/library.db "$D/" && cmake --build build && XDG_DATA_HOME="$(dirname "$D")" ./build/omapic
  ```
  Expected: an "Automatic" group of grey, iconed chips above "Your tags"; clicking `portrait` filters; match-all narrows the automatic counts. No QML warnings in the terminal.

- [ ] **Step 5: Commit**

```bash
git add qml/AutoTagIcon.qml CMakeLists.txt src/tagmodel.h src/tagmodel.cpp qml/TagSidebar.qml
git commit -m "Group automatic tags above the user's tags in the filter sidebar"
```

---

### Task 8: Details panel, triage chips, thumbnail badge, smart-album editors

**Files:**
- Modify: `qml/DetailPanel.qml` (`refreshChips` :81-106; chip delegate :313-368)
- Modify: `qml/TriageSidebar.qml` (`TagChip` :138-162; chips Repeater :219-240)
- Modify: `qml/PhotoDelegate.qml` (:19-21 properties; badge :123-141)
- Modify: `qml/Main.qml:2306` (grid delegate), `qml/TimelineView.qml:346`, `qml/FolderView.qml:233`, `qml/AlbumView.qml:259` (pass `orientation`)
- Modify: `qml/TagPicker.qml` (:97-170 chip flow)
- Modify: `qml/QueryBuilder.qml` (`predicateRows` :349-354)
- Test: `tests/tst_querybuilder.cpp` (`MockLibrary` vocab + one test)

**Interfaces:**
- Consumes: `commonTags` rows' `automatic`, `PhotoModel` role `orientation`, `photoAt().orientation`, `TagModel` role `automatic`, `AutoTagIcon`.
- Produces: `PhotoDelegate { property string orientation: "" }`.

- [ ] **Step 1: Write the failing query-builder test** in `tests/tst_querybuilder.cpp`: add `m_vocab.addAutoTag(40, "portrait")` etc. to `MockLibrary`, then:

```cpp
void TestQueryBuilder::autoTagRowsAndSerialization()
{
    load(QString());
    // Typing a prefix offers the is:portrait predicate row; Tab picks it and the
    // chip serializes as is:portrait (never as a quoted name).
    type(QStringLiteral("is:po"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(tokenType(0), QStringLiteral("pred"));
    QCOMPARE(tokens().at(0).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("portrait"));
    QCOMPARE(text(), QStringLiteral("is:portrait"));
    QVERIFY(valid());
    // A loaded bare automatic name becomes a pred chip too, and the saved text is canonical.
    load(QStringLiteral("landscape beach"));
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokenType(0), QStringLiteral("pred"));
    QCOMPARE(tokenType(1), QStringLiteral("tag"));
    QCOMPARE(text(), QStringLiteral("is:landscape beach"));
}
```
(`load`, `type`, `key`, `tokens`, `tokenType`, `text`, `valid` are the file's existing helpers; `MockLibrary::tokenizeQuery` already maps `Token::Predicate` to `"pred"` and passes `value` through.)

- [ ] **Step 2: Run** `cmake --build build && ctest --test-dir build -R tst_querybuilder --output-on-failure` — Expected: FAIL (no `is:portrait` row).

- [ ] **Step 3: Implement the QML**:
  - `QueryBuilder.predicateRows`: insert after `is:untagged`: `is:photo` "a photo", `is:video` "a video", `is:portrait` "taller than wide", `is:landscape` "wider than tall", `is:square` "about 1:1" (all `qsTr`). `serializeToken`/`chipLabel` already handle `pred` with `name === "is"`.
  - `DetailPanel.refreshChips`: carry `automatic: t.automatic === true`; in multi mode drop rows where `automatic && t.count < n`. Chip delegate: when `modelData.automatic`: `color: sys.alternateBase`, `border.color: sys.mid`, no `MouseArea` enablement, no tooltip, `AutoTagIcon` before the label, `ToolButton` ✕ `visible: !modelData.automatic`.
  - `TriageSidebar.TagChip`: add `property bool automatic: false`; grey styling and an `AutoTagIcon` when set; in the chips Repeater pass `automatic: modelData.automatic === true` and make the ✕ `visible: !modelData.automatic`.
  - `PhotoDelegate`: `property string orientation: ""`; badge `visible: root.orientation !== "" || root.tagCount > 0`; replace the single Label with a `Row { spacing: 5 }` of `AutoTagIcon { name: root.orientation; color: "white"; visible: root.orientation !== "" }`, a `Label { text: "|"; visible: icon.visible && root.tagCount > 0; color: Qt.rgba(1,1,1,0.5) }`, and `Label { text: "🏷 " + root.tagCount; visible: root.tagCount > 0 }`. Width/height follow the row's implicit size + padding.
  - Callers: `orientation: model.orientation || ""` (Main.qml grid), `orientation: hasPhoto ? (photo.orientation || "") : ""` (Timeline), `orientation: cell.photo ? (cell.photo.orientation || "") : ""` (Folder, Album).
  - `TagPicker`: same two-section layout as the sidebar (captions "Automatic" / "Your tags"), automatic chips grey with icon; `chosen` fill `sys.mid`. Selection still flows through `selectedIds`.

- [ ] **Step 4: Run** `ctest --test-dir build --output-on-failure` and the app as in Task 7 Step 4. Expected: test PASS; details panel lists grey iconed chips first with no ✕; selecting a portrait and a landscape photo shows only `photo`; thumbnails show `▯ | 🏷 3`-style badges; the smart-album Basic editor shows the Automatic group and saving a picked `portrait` produces the text `is:portrait`; the Advanced builder offers `is:portrait` when typing `is:p`.

- [ ] **Step 5: Commit**

```bash
git add qml/DetailPanel.qml qml/TriageSidebar.qml qml/PhotoDelegate.qml qml/Main.qml qml/TimelineView.qml qml/FolderView.qml qml/AlbumView.qml qml/TagPicker.qml qml/QueryBuilder.qml tests/tst_querybuilder.cpp
git commit -m "Show automatic tags as read-only chips, orientation badges and smart-album choices"
```

---

### Task 9: End-to-end edit recompute, docs

**Files:**
- Test: `tests/tst_import.cpp`
- Modify: `README.md` (feature list :7-19; OQL table :59-60; CLI json comment :117; Library compatibility :35-44)

- [ ] **Step 1: Write the failing test**:

```cpp
void TestImport::inPlaceEditRecomputesAutoTags()
{
    const QString p = pics() + QStringLiteral("/edit.png");
    { QImage i(40, 20, QImage::Format_RGB32); i.fill(Qt::red); QVERIFY(i.save(p, "PNG")); }
    m_worker->importDirectory(pics());
    QCOMPARE(autoTagsOf(p), (QStringList{QStringLiteral("photo"), QStringLiteral("landscape")}));
    QTest::qSleep(1100); // a distinct mtime second
    { QImage i(20, 40, QImage::Format_RGB32); i.fill(Qt::green); QVERIFY(i.save(p, "PNG")); } // different bytes and size
    m_worker->rescan(0);
    QCOMPARE(autoTagsOf(p), (QStringList{QStringLiteral("photo"), QStringLiteral("portrait")}));
}
```
(If the two PNGs happen to be the same byte length, the mtime change alone triggers the rehash path; the sleep guarantees it.)

- [ ] **Step 2: Run** `ctest --test-dir build -R tst_import --output-on-failure` — Expected: PASS already if Task 6 wired the edit branch; if it FAILS, fix the rescan branch in `libraryworker.cpp`, not the test.

- [ ] **Step 3: README**: add a feature bullet "**Automatic tags** — every item is tagged `photo` or `video` and `portrait`, `landscape` or `square` from its display size; filter on them or query `is:portrait`." Add rows `is:photo` … `is:square` to the OQL table and extend the `is:untagged` row to "album, Favorites and automatic tags don't count". Update the `--json` comment to list `auto`. In Library compatibility, note that the first launch after upgrading reads every photo's dimensions once (videos via ffprobe) under "Preparing library…".

- [ ] **Step 4: Full verification**: `cmake --build build && ctest --test-dir build --output-on-failure` — Expected: all tests PASS. Then run the app once more and confirm `omapic query --json is:portrait | head` shows an `auto` array and `omapic tags` lists no automatic names.

- [ ] **Step 5: Commit**

```bash
git add tests/tst_import.cpp README.md
git commit -m "Recompute automatic tags after an in-place edit and document them"
```
