# CLI `tag` / `untag` Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add `omapic tag` and `omapic untag`, the CLI's first write commands: apply or remove one or more tags (bare words) on photos chosen with `--paths` (arguments or stdin) or `--query`, through the same database code the gallery uses.

**Architecture:** The per-photo tag/untag work that `Library` and `LibraryWorker` inline today moves into two `Database` methods, which the app's call sites and the CLI both call. `Database` gains a read-write open that refuses schema mismatches without migrating, a `BEGIN IMMEDIATE` transaction so the CLI takes the write lock up front, and three small lookups (reserved names, album display names, photo by exact path). `cli.cpp` gains the two commands (parsing, selection, validation, the one-transaction write) and `clicompletion.cpp` the completions for them.

**Tech Stack:** Qt 6.5+ / C++17, CMake + Ninja, Qt Test (`ctest --test-dir build`), SQLite via Qt SQL.

**Spec:** `docs/superpowers/specs/2026-12-22-cli-tag-write-design.md`

## Global Constraints

- Only `Database` touches SQL. A CLI tag write must produce exactly the rows the gallery would: links on every copy of the content hash, a `content_tags` archive row, implication closure.
- The CLI never migrates the library and never creates a library file. `openReadWrite` returns `SchemaOlder` / `SchemaNewer` / `CannotOpen` for those cases, and the CLI reuses `openLibrary`'s existing messages.
- No sidecar queueing from the CLI (`enqueueSidecarDirty` stays in `Library` only). No notification to a running gallery.
- Exit codes: 0 success, 1 nothing selected / bad path / bad tag name, 2 usage, 3 library cannot be opened or written.
- Error lines start with `omapic: ` and the exact wording below is fixed where the spec fixes it.
- Behaviour of the gallery does not change: every existing test in `ctest --test-dir build` stays green after every task.
- Commits: imperative, capitalised, no prefix, ending with `Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>`.
- zsh and fish scripts cannot be executed locally (only bash is installed); their tests remain the existing QSKIP syntax checks plus string assertions.

## Review Focus

1. A tag word that is blank or only whitespace (`omapic tag '' --paths a.jpg`): usage error, not a tag named `''`. Test: Task 3 `parseWriteCommands`.
2. The same photo selected twice (listed twice, or a path and its byte-identical copy): the summary counts distinct photos and the write is idempotent. Test: Task 4 `tagByPaths`.
3. A photo under a disabled folder given by explicit path: it is tagged, because an explicit path is explicit intent. Test: Task 4 `tagByPaths`.
4. `--dry-run` with a bad path or bad name exits exactly as the real run would and writes nothing. Test: Task 4 `tagDryRun`.
5. Stdin with blank lines between paths: blanks are skipped, not reported as `'' is not in the library`. Test: Task 4 `tagFromStdin`.

---

### Task 1: Shared per-photo tag and untag in `Database`

**Files:**
- Modify: `src/database.h` (near `linkTagToContent`, line ~110)
- Modify: `src/database.cpp` (near `linkTagToContent`, line ~2303; `applyTagRecorded`, line ~2695)
- Modify: `src/library.cpp:1237-1238`, `src/library.cpp:1278-1280`, `src/library.cpp:1313-1314`
- Modify: `src/libraryworker.cpp:415-417`, `src/libraryworker.cpp:487-489`, `src/libraryworker.cpp:539-540`
- Test: `tests/tst_database.cpp`

**Interfaces:**
- Produces:
  - `void Database::applyTagToPhoto(int photoId, int tagId);` — `photoHash`, `linkTagToContent`, `rememberContentTag`, `applyImplications`, in that order. No-op when either id is negative.
  - `void Database::removeTagFromPhoto(int photoId, int tagId);` — `unlinkTagFromContent`, then `forgetContentTag(photoHash(photoId), tagId)`. No-op when either id is negative.
  - Both run inside whatever transaction the caller holds; neither opens one.

- [ ] **Step 1: Write the failing tests**

Add two slots to `TestDatabase` (declare them under `// Tags`), using the existing `m_db` in-memory database:

```cpp
void TestDatabase::applyTagToPhotoLinksEveryCopyArchivesAndImplies()
{
    const int a = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("h1"));
    const int b = m_db->insertPhoto(QStringLiteral("/p/b.jpg"), QStringLiteral("h1")); // same content
    const int other = m_db->insertPhoto(QStringLiteral("/p/c.jpg"), QStringLiteral("h2"));
    const int beach = m_db->ensureTag(QStringLiteral("beach"));
    const int coast = m_db->ensureTag(QStringLiteral("coast"));
    m_db->addImplication(beach, coast);

    m_db->applyTagToPhoto(a, beach);

    QVERIFY(m_db->photoTagIds(a).contains(beach));
    QVERIFY(m_db->photoTagIds(b).contains(beach));   // every copy
    QVERIFY(m_db->photoTagIds(a).contains(coast));   // implied
    QVERIFY(m_db->photoTagIds(b).contains(coast));
    QVERIFY(!m_db->photoTagIds(other).contains(beach));
    // Archived against the content hash: a fresh row of the same content gets it back.
    const int again = m_db->insertPhoto(QStringLiteral("/p/d.jpg"), QStringLiteral("h1"));
    m_db->applyContentTags(again, QStringLiteral("h1"));
    QVERIFY(m_db->photoTagIds(again).contains(beach));
    QVERIFY(m_db->photoTagIds(again).contains(coast));
    // Negative ids are ignored.
    m_db->applyTagToPhoto(-1, beach);
    m_db->applyTagToPhoto(a, -1);
}

void TestDatabase::removeTagFromPhotoUnlinksCopiesAndKeepsSharedArchive()
{
    const int a = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("h1"));
    const int b = m_db->insertPhoto(QStringLiteral("/p/b.jpg"), QStringLiteral("h1"));
    const int beach = m_db->ensureTag(QStringLiteral("beach"));
    m_db->applyTagToPhoto(a, beach);

    m_db->removeTagFromPhoto(a, beach);

    QVERIFY(!m_db->photoTagIds(a).contains(beach));
    QVERIFY(!m_db->photoTagIds(b).contains(beach)); // every copy
    // Archive dropped: a new copy of the content does not get the tag back.
    const int again = m_db->insertPhoto(QStringLiteral("/p/c.jpg"), QStringLiteral("h1"));
    m_db->applyContentTags(again, QStringLiteral("h1"));
    QVERIFY(!m_db->photoTagIds(again).contains(beach));

    // The archive survives while a live copy still carries the tag: link one
    // row directly (as an older library may hold), forget via the other.
    const int x = m_db->insertPhoto(QStringLiteral("/q/x.jpg"), QStringLiteral("h3"));
    const int y = m_db->insertPhoto(QStringLiteral("/q/y.jpg"), QStringLiteral("h3"));
    m_db->applyTagToPhoto(x, beach);
    m_db->unlinkPhotoTag(x, beach);               // x alone loses it; y still has it
    m_db->forgetContentTag(QStringLiteral("h3"), beach);
    const int z = m_db->insertPhoto(QStringLiteral("/q/z.jpg"), QStringLiteral("h3"));
    m_db->applyContentTags(z, QStringLiteral("h3"));
    QVERIFY(m_db->photoTagIds(z).contains(beach)); // y kept the archive alive
    Q_UNUSED(y);
}
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile error, `applyTagToPhoto` is not a member of `Database`.

- [ ] **Step 3: Declare and implement the two methods**

In `src/database.h`, after `unlinkTagFromContent`:

```cpp
    // The gallery's tag application / removal for one photo, as one call, so
    // Library, LibraryWorker and the command line run identical code: apply
    // links every live copy of the content, archives the tag against the hash
    // and materialises its implications; remove unlinks every copy and drops
    // the archive row once no live copy carries the tag. Neither opens a
    // transaction; callers wrap many in one.
    void applyTagToPhoto(int photoId, int tagId);
    void removeTagFromPhoto(int photoId, int tagId);
```

Implement in `src/database.cpp` beside `linkTagToContent` as the four / two existing calls. Then make `applyTagRecorded` call `applyTagToPhoto(photoId, tagId)` in place of its three inlined calls (it already has `rec.hash`; the method re-reads the hash, which is one indexed query).

- [ ] **Step 4: Run the new tests**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_database applyTagToPhotoLinksEveryCopyArchivesAndImplies removeTagFromPhotoUnlinksCopiesAndKeepsSharedArchive`
Expected: both PASS.

- [ ] **Step 5: Adopt the methods at the six app call sites**

Replace, keeping each site's surrounding transaction, progress and model code:
- `src/library.cpp:1278-1280` (in `addTagToPhotos`) → `m_db.applyTagToPhoto(pid, tagId);` and delete the now-unused `hash` local.
- `src/library.cpp:1237-1238` (in `removeTag`) → `m_db.removeTagFromPhoto(photoId, tagId);`
- `src/library.cpp:1313-1314` (in `removeTagFromPhotos`) → `m_db.removeTagFromPhoto(pid, tagId);`
- `src/libraryworker.cpp:415-417` (import `linkTag` lambda) → `m_db.applyTagToPhoto(photoId, tagId);`
- `src/libraryworker.cpp:487-489` → `m_db.applyTagToPhoto(pid, tagId);` and delete the `hash` local.
- `src/libraryworker.cpp:539-540` → `m_db.removeTagFromPhoto(pid, tagId);`

Leave `src/library.cpp:1145-1146` alone: that album path deliberately applies no implications. (The spec's "Shared write logic" names these same sites.)

- [ ] **Step 6: Run the whole suite**

Run: `cmake --build build 2>&1 | tail -1 && ctest --test-dir build 2>&1 | tail -4`
Expected: `100% tests passed, 0 tests failed out of 13`.

- [ ] **Step 7: Commit**

```bash
git add src/database.h src/database.cpp src/library.cpp src/libraryworker.cpp tests/tst_database.cpp
git commit -m "Share per-photo tag apply and remove in Database

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 2: Read-write open, immediate transaction, and the CLI's lookups

**Files:**
- Modify: `src/database.h` (near `openReadOnly`, line 38; transactions, line 51; `tagIdByName`, line 102; albums, line ~160; `photoPath`, line ~306)
- Modify: `src/database.cpp` (after `openReadOnly`, line ~119; after `commitTransaction`, line ~991; after `tagIdByName`; after `createAlbum`; after `photoPath`)
- Test: `tests/tst_database.cpp`

**Interfaces:**
- Produces:
  - `Database::OpenStatus Database::openReadWrite(const QString &path, const QString &connectionName = {});` — `CannotOpen` when the file does not exist (never creates it) or cannot be opened; `SchemaOlder` / `SchemaNewer` as `openReadOnly`; on `Ok` has run `PRAGMA foreign_keys = ON`, `PRAGMA busy_timeout = 5000` and `resolveReservedIds()`. No migration, no `journal_mode` change, no rows created.
  - `bool Database::beginImmediateTransaction();` — executes `BEGIN IMMEDIATE`; false (with `lastError()` set to the SQLite message) when the lock cannot be taken within the busy timeout.
  - `bool Database::rollbackTransaction();` — `m_db.rollback()`.
  - `static bool Database::isReservedTagName(const QString &name);` — true when the trimmed name starts, case-insensitively, with `_auto:`, `_album:` or `_system:`.
  - `int Database::albumIdByDisplayName(const QString &name);` — the album tag whose display name is `name` (sanitised, case-insensitive), -1 when there is none or the stored name belongs to a non-album tag.
  - `int Database::photoIdByPath(const QString &path);` — exact string match on `photos.path`, -1 if none.

- [ ] **Step 1: Write the failing tests**

Add slots to `TestDatabase` (a new `// Command-line write support` group; add `#include <QFile>`, `<QSqlDatabase>` and `<QSqlQuery>` if the file lacks them):

```cpp
void TestDatabase::openReadWriteStatuses()
{
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("lib.db"));
    {
        Database db;
        QCOMPARE(db.openReadWrite(file, QStringLiteral("rw_missing")), Database::OpenStatus::CannotOpen);
        QVERIFY(!QFile::exists(file)); // never created
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_missing"));
    {
        Database db;
        QVERIFY(db.open(file, QStringLiteral("rw_seed")));
        db.ensureTag(QStringLiteral("beach"));
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_seed"));
    auto setVersion = [&](int v) {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("rw_ver"));
        db.setDatabaseName(file);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = %1").arg(v)));
        db.close();
        QSqlDatabase::removeDatabase(QStringLiteral("rw_ver"));
    };
    setVersion(Database::currentSchemaVersion() - 1);
    {
        Database db;
        QCOMPARE(db.openReadWrite(file, QStringLiteral("rw_old")), Database::OpenStatus::SchemaOlder);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_old"));
    setVersion(Database::currentSchemaVersion() + 1);
    {
        Database db;
        QCOMPARE(db.openReadWrite(file, QStringLiteral("rw_new")), Database::OpenStatus::SchemaNewer);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_new"));
    setVersion(Database::currentSchemaVersion());
    {
        Database db;
        QCOMPARE(db.openReadWrite(file, QStringLiteral("rw_ok")), Database::OpenStatus::Ok);
        QVERIFY(db.favoritesTagId() >= 0);               // reserved ids resolved
        QVERIFY(db.tagIdByName(QStringLiteral("beach")) >= 0);
        QVERIFY(db.beginImmediateTransaction());
        const int id = db.ensureTag(QStringLiteral("written"));
        QVERIFY(id >= 0);
        QVERIFY(db.commitTransaction());
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_ok"));
    {
        Database db;
        QCOMPARE(db.openReadOnly(file, QStringLiteral("rw_check")), Database::OpenStatus::Ok);
        QVERIFY(db.tagIdByName(QStringLiteral("written")) >= 0); // persisted
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rw_check"));
}

void TestDatabase::beginImmediateTransactionFailsWhileLocked()
{
    // Another connection holds the write lock; BEGIN IMMEDIATE gives up after
    // the busy timeout (5 s) instead of succeeding and blocking on the first
    // write. This test therefore takes about five seconds.
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("lib.db"));
    {
        Database db;
        QVERIFY(db.open(file, QStringLiteral("lock_seed")));
    }
    QSqlDatabase::removeDatabase(QStringLiteral("lock_seed"));
    QSqlDatabase holder = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("lock_holder"));
    holder.setDatabaseName(file);
    QVERIFY(holder.open());
    QSqlQuery hold(holder);
    QVERIFY(hold.exec(QStringLiteral("BEGIN IMMEDIATE")));
    {
        Database db;
        QCOMPARE(db.openReadWrite(file, QStringLiteral("lock_try")), Database::OpenStatus::Ok);
        QVERIFY(!db.beginImmediateTransaction());
        QVERIFY(!db.lastError().isEmpty());
    }
    QSqlDatabase::removeDatabase(QStringLiteral("lock_try"));
    QVERIFY(hold.exec(QStringLiteral("ROLLBACK")));
    holder.close();
    holder = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("lock_holder"));
}

void TestDatabase::isReservedTagNameCoversEveryInternalPrefix()
{
    QVERIFY(Database::isReservedTagName(QStringLiteral("_auto:photo")));
    QVERIFY(Database::isReservedTagName(QStringLiteral("_auto:anything")));
    QVERIFY(Database::isReservedTagName(QStringLiteral("_album:Trip")));
    QVERIFY(Database::isReservedTagName(QStringLiteral("_system:Albums")));
    QVERIFY(Database::isReservedTagName(QStringLiteral("  _ALBUM:x")));
    QVERIFY(!Database::isReservedTagName(QStringLiteral("beach")));
    QVERIFY(!Database::isReservedTagName(QStringLiteral("_other:x")));
    QVERIFY(!Database::isReservedTagName(QStringLiteral("album:Trip")));
}

void TestDatabase::albumIdByDisplayNameFindsAlbumsOnly()
{
    const int trip = m_db->createAlbum(QStringLiteral("Trip"));
    const int beach = m_db->ensureTag(QStringLiteral("beach"));
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral("Trip")), trip);
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral("trip")), trip);     // case-insensitive
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral(" Trip ")), trip);   // sanitised
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral("Favorites")), m_db->favoritesTagId());
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral("beach")), -1);      // a tag, not an album
    QCOMPARE(m_db->albumIdByDisplayName(QStringLiteral("nothing")), -1);
    Q_UNUSED(beach);
}

void TestDatabase::photoIdByPathIsExact()
{
    const int a = m_db->insertPhoto(QStringLiteral("/p/a.jpg"), QStringLiteral("h1"));
    QCOMPARE(m_db->photoIdByPath(QStringLiteral("/p/a.jpg")), a);
    QCOMPARE(m_db->photoIdByPath(QStringLiteral("/p/A.jpg")), -1);
    QCOMPARE(m_db->photoIdByPath(QStringLiteral("/p/")), -1);
}
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile errors for `openReadWrite`, `beginImmediateTransaction`, `isReservedTagName`, `albumIdByDisplayName`, `photoIdByPath`.

- [ ] **Step 3: Implement**

`openReadWrite`: copy `openReadOnly`'s shape (missing-file check, `addDatabase`, open, version checks) with `PRAGMA foreign_keys = ON` and `PRAGMA busy_timeout = 5000` instead of `query_only`, then `resolveReservedIds()`.

`beginImmediateTransaction`: `QSqlQuery q(m_db); if (!q.exec("BEGIN IMMEDIATE")) { m_lastError = q.lastError().text(); return false; } return true;`. `rollbackTransaction`: `return m_db.rollback();`. Add a comment on `beginTransaction` that it stays deferred for the app.

`isReservedTagName`: trimmed, `startsWith(prefix, Qt::CaseInsensitive)` over the three prefixes; `kAlbumPrefix` and `kSystemPrefix` already exist in `database.cpp`; use `"_auto:"` literally (or `autotags`' prefix constant if one exists).

`albumIdByDisplayName`: `const int id = tagIdByName(albumStoredName(sanitizeName(name))); return id >= 0 && tagCategoryId(id) == m_albumCategoryId ? id : -1;`.

`photoIdByPath`: `SELECT id FROM photos WHERE path = ?`.

- [ ] **Step 4: Run the new tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_database openReadWriteStatuses beginImmediateTransactionFailsWhileLocked isReservedTagNameCoversEveryInternalPrefix albumIdByDisplayNameFindsAlbumsOnly photoIdByPathIsExact && ctest --test-dir build 2>&1 | tail -3`
Expected: all five PASS (the locked one after ~5 s); `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/database.h src/database.cpp tests/tst_database.cpp
git commit -m "Add read-write open and lookups for CLI writes

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 3: Parse `tag` and `untag`

**Files:**
- Modify: `src/cli.h` (`Command` enum line 61; `Options` struct; header synopsis comment)
- Modify: `src/cli.cpp` (`kCommands` line 37; `Scope` line 50; `kOptions` line 71; `parse` lines 800-965; `usage` lines 967-1080; `isHeadless` line 777)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Produces (in `cli.h`):
  - `enum class Command { ..., Folders, Tag, Untag };` (appended, so existing bit positions hold).
  - `Options` gains: `QStringList tags;` (every bare word before `--paths`, as typed, in order), `QStringList paths;` (the `--paths` value and every bare word after it, as typed, in order, without `-`), `bool pathsGiven = false;` (`--paths` was on the line), `bool readStdin = false;` (a `-` among the paths), `bool nulInput = false;` (`-0` on a write command), `bool dryRun = false;`. `opts.query` carries the `--query` value.
  - `bool isHeadless(Command)` true for `Tag` and `Untag`.
- Options accepted by both write commands: `--paths <path>` (the separator; `--paths=<path>` too), `--query <query>`, `--folder <path>` (repeatable), `--include-disabled`, `--strict`, `--dry-run`, `-0`, `--library <path>`, `-h/--help`. Options are recognised anywhere before `--`, on either side of `--paths`. Short options count anywhere on a write command (there is no query text to confuse them).
- Word rules: a bare word before `--paths` is a tag; `--paths <word>` and every bare word after it is a path, `-` meaning stdin; after `--`, every word is literal and joins the current side. A word beginning with one dash that is not an option (`-draft`) is a bare word, as for `query`.
- Usage errors (exit 2), exact text, `tag`/`untag` substituted:
  - no tag word: `tag needs at least one tag name`
  - a tag word blank after `simplified()`: `a tag name must not be blank`
  - neither `--paths` nor `--query`: `tag needs --paths <path>... or --query <query>`
  - both: `tag takes --paths or --query, not both`
  - `-0` without `-`: `-0 needs --paths -`
  - `--folder`, `--include-disabled` or `--strict` without `--query`: `--folder needs --query` (naming the option given)
  - `--query ''`: `--query needs a query`
  - `--paths` as the last word: the existing `Option --paths needs a value`
  - any option not in the list above (`--count`, `--all-copies`, `--sort`, …): the existing `Unknown option …` error.

- [ ] **Step 1: Write the failing tests**

Add to `TestCli`: slot `parseWriteCommands`, and extend `dispatchRecognisesSubcommandsOnly` and `helpAndUsage`.

```cpp
void TestCli::parseWriteCommands()
{
    using cli::parse;
    cli::Options o = parse({QStringLiteral("tag"), QStringLiteral("vacation"), QStringLiteral("--paths"),
                            QStringLiteral("a.jpg"), QStringLiteral("b.jpg")});
    QCOMPARE(o.command, cli::Command::Tag);
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.tags, QStringList({QStringLiteral("vacation")}));
    QCOMPARE(o.paths, QStringList({QStringLiteral("a.jpg"), QStringLiteral("b.jpg")}));
    QVERIFY(o.pathsGiven && !o.readStdin);
    // Several tags, one with a leading dash; --paths= form; options after --paths.
    o = parse({QStringLiteral("untag"), QStringLiteral("-draft"), QStringLiteral("summer trip"), QStringLiteral("--paths=x.jpg"),
               QStringLiteral("y.jpg"), QStringLiteral("--dry-run")});
    QCOMPARE(o.command, cli::Command::Untag);
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.tags, QStringList({QStringLiteral("-draft"), QStringLiteral("summer trip")}));
    QCOMPARE(o.paths, QStringList({QStringLiteral("x.jpg"), QStringLiteral("y.jpg")}));
    QVERIFY(o.dryRun);
    // Options before the tags, and between tags and --paths.
    o = parse({QStringLiteral("tag"), QStringLiteral("--library=l.db"), QStringLiteral("v"), QStringLiteral("-0"),
               QStringLiteral("--paths"), QStringLiteral("-")});
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.library, QStringLiteral("l.db"));
    QVERIFY(o.readStdin && o.nulInput && o.paths.isEmpty());
    // stdin beside arguments.
    o = parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("-")});
    QVERIFY(o.error.isEmpty() && o.readStdin && o.paths == QStringList{QStringLiteral("a.jpg")});
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("-0"), QStringLiteral("--paths"), QStringLiteral("a.jpg")}).error,
             QStringLiteral("-0 needs --paths -"));
    // After --, every word is literal and joins the current side.
    o = parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--"),
               QStringLiteral("-t.jpg"), QStringLiteral("--dry-run")});
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.paths, QStringList({QStringLiteral("a.jpg"), QStringLiteral("-t.jpg"), QStringLiteral("--dry-run")}));
    QVERIFY(!o.dryRun);
    // --query with the query scope flags.
    o = parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("w"), QStringLiteral("--query"), QStringLiteral("beach sunset"),
               QStringLiteral("--folder"), QStringLiteral("/x"), QStringLiteral("--include-disabled"), QStringLiteral("--strict"),
               QStringLiteral("--dry-run")});
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.tags, QStringList({QStringLiteral("v"), QStringLiteral("w")}));
    QCOMPARE(o.query, QStringLiteral("beach sunset"));
    QCOMPARE(o.folders, QStringList({QStringLiteral("/x")}));
    QVERIFY(o.includeDisabled && o.strict && o.dryRun && !o.pathsGiven);
    // Usage errors.
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("--paths"), QStringLiteral("a.jpg")}).error, QStringLiteral("tag needs at least one tag name"));
    QCOMPARE(parse({QStringLiteral("untag"), QStringLiteral("--query"), QStringLiteral("x")}).error, QStringLiteral("untag needs at least one tag name"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral(" "), QStringLiteral("--paths"), QStringLiteral("a.jpg")}).error, QStringLiteral("a tag name must not be blank"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v")}).error, QStringLiteral("tag needs --paths <path>... or --query <query>"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("a.jpg")}).error,          // a forgotten --paths fails safe
             QStringLiteral("tag needs --paths <path>... or --query <query>"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--query"), QStringLiteral("x")}).error,
             QStringLiteral("tag takes --paths or --query, not both"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths")}).error, QStringLiteral("Option --paths needs a value"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--folder"), QStringLiteral("/x")}).error,
             QStringLiteral("--folder needs --query"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--strict")}).error,
             QStringLiteral("--strict needs --query"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--query"), QStringLiteral("")}).error, QStringLiteral("--query needs a query"));
    QVERIFY(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--all-copies")}).error
                .startsWith(QStringLiteral("Unknown option")));
    QVERIFY(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("--count")}).error
                .startsWith(QStringLiteral("Unknown option")));
    // Other commands do not take the write options.
    QVERIFY(parse({QStringLiteral("query"), QStringLiteral("--dry-run"), QStringLiteral("x")}).error.startsWith(QStringLiteral("Unknown option")));
    QVERIFY(parse({QStringLiteral("tags"), QStringLiteral("--paths"), QStringLiteral("x")}).error.startsWith(QStringLiteral("Unknown option")));
}
```

In `dispatchRecognisesSubcommandsOnly`, add:
```cpp
    QCOMPARE(cli::parse({QStringLiteral("tag")}).command, cli::Command::Tag);
    QCOMPARE(cli::parse({QStringLiteral("untag")}).command, cli::Command::Untag);
    QVERIFY(cli::isHeadless(cli::Command::Tag));
    QVERIFY(cli::isHeadless(cli::Command::Untag));
```

In `helpAndUsage`, add:
```cpp
    QCOMPARE(runRaw({QStringLiteral("tag"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic tag [options] <tag>... --paths <path>...|- | --query '<query>'")));
    QVERIFY(out.contains(QStringLiteral("--paths <path>")));
    QVERIFY(out.contains(QStringLiteral("--dry-run")));
    QVERIFY(out.contains(QStringLiteral("next rescan or restart")));
    QVERIFY(!out.contains(QStringLiteral("--all-copies")));
    QCOMPARE(runRaw({QStringLiteral("untag"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic untag [options] <tag>... --paths")));
    QVERIFY(cli::usage().contains(QStringLiteral("omapic tag")));
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile errors (`Command::Tag`, `o.tags`, …).

- [ ] **Step 3: Implement the parsing**

- `cli.h`: append `Tag, Untag` to `Command`; add the six `Options` fields; add the synopsis lines to the header comment:
  ```
  //   omapic tag   <tag>... --paths <path>... | - [-0] [--dry-run]
  //   omapic tag   <tag>... --query '<query>' [--folder <path>]... [--include-disabled] [--strict] [--dry-run]
  //   omapic untag (the same forms)
  ```
  and change `libraryPath`'s comment "Always opened read-only" to "Opened read-only, or read-write by tag and untag".
- `cli.cpp`: `kCommands` += `{"tag", Command::Tag}, {"untag", Command::Untag}`; `Scope` += `Tag_`, `Untag_`, `Write = Tag_ | Untag_`; `WithLibrary |= Write`. `kOptions`: add `Write` to the scope of `library`, `strict`, `include-disabled`, `folder`, and `0` (help for `0` becomes `"NUL-separated paths instead of one per line (query: the output, for xargs -0; tag, untag: the paths read from -)."`); add
  ```cpp
  {"paths", 0, true, Write, "path", "The photos: this path and every bare word after it (- reads paths from stdin, one per line)."},
  {"query", 0, true, Write, "query", "The photos: those matching this OQL query, as `omapic query` would list them."},
  {"dry-run", 0, false, Write, "", "List the photos that would change and write nothing."},
  ```
- `parse`: a local `const bool write = o.command == Command::Tag || o.command == Command::Untag;`. `isShort` becomes `!isLong && (write || queryParts.isEmpty()) && …`. For `write`, non-option words (including literal words after `--`) go to `o.paths` when `o.pathsGiven`, a `-` there setting `o.readStdin`, else to `o.tags`; `queryParts` is not used. Handlers: `paths` → `o.pathsGiven = true` and the value treated as the first path (`-` → `readStdin`); `query` → empty is `--query needs a query`, else `o.query = value`; `dry-run` → `o.dryRun = true`; `0` → when `write`, `o.nulInput = true` (not an output shape), else as today. After the loop, for `write`, run the validations in the order listed under Interfaces and return before the query-joining code. `takesQuery` stays false for write commands.
- `isHeadless`: add the two.
- `usage`: synopsis `Usage: omapic tag [options] <tag>... --paths <path>...|- | --query '<query>'`; overview line `       omapic tag | untag <tag>... --paths <path>...  apply or remove tags (or --query)`; description:
  ```
  Apply every tag named to every selected photo (untag: remove them), exactly as
  the gallery would: every copy of the same content, tag rules included. The
  bare words before --paths are the tags; the photos are the words after it
  (- reads paths from stdin), or the matches of --query. Nothing is written
  unless every path and tag name is valid. The gallery shows the change after
  its next rescan or restart.
  ```

- [ ] **Step 4: Run the tests**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli parseWriteCommands dispatchRecognisesSubcommandsOnly helpAndUsage parseValidatesOptions optionsAnywhereBeforeDoubleDash`
Expected: all PASS.

- [ ] **Step 5: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Parse the tag and untag commands

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 4: Run `tag` and `untag`

**Files:**
- Modify: `src/cli.h` (`runHeadless` signature)
- Modify: `src/cli.cpp` (`openLibrary` line 128; new `runWrite` in the anonymous namespace; `runHeadless` line 1105)
- Modify: `src/main.cpp:56` (unchanged call still compiles: the new parameter defaults)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Consumes: Task 1 `applyTagToPhoto` / `removeTagFromPhoto`; Task 2 `openReadWrite`, `beginImmediateTransaction`, `rollbackTransaction`, `isReservedTagName`, `albumIdByDisplayName`, `photoIdByPath`; Task 3 `Options` fields (`tags`, `paths`, `pathsGiven`, `readStdin`, `nulInput`, `dryRun`, `query`); existing `resolveFolders`, `parseQuery`, `resolveQuery`, `normalizeFolderArg`.
- Produces:
  - `int runHeadless(const Options &opts, QTextStream &out, QTextStream &err, QIODevice *in = nullptr);` — `in` is where `-` reads paths; `nullptr` means the process's stdin (a `QFile` opened on `stdin`).
  - `int openLibrary(Database &db, const Options &opts, QTextStream &err, bool write = false);` (internal) — `write` uses `openReadWrite`; messages unchanged.
  - `int runWrite(const Options &opts, Database &db, QIODevice *in, QTextStream &out, QTextStream &err);` (internal).
- Behaviour, in order (stop at the first failing stage, nothing written):
  1. **Names.** For each word in `opts.tags`: `Database::isReservedTagName` → `omapic: '<name>' is reserved`; `db.albumIdByDisplayName(name) >= 0` → `omapic: '<name>' is an album; albums have their own commands`; for `untag`, `db.resolveTagName(name) < 0` → `omapic: no tag named '<name>'`, and `db.isAutoTag(id)` → `omapic: '<name>' is an automatic tag and follows the file`. Every bad name is reported, one line each, then exit 1. Duplicates collapse: existing tags by resolved id, new ones (`tag` only) by `simplified()` name compared case-insensitively; first occurrence keeps its position.
  2. **Photos.** `--query` (`!opts.pathsGiven`): `resolveFolders` (exit 2 on error) → `parseQuery` (exit 2) → `resolveQuery` with `opts` (so `--include-disabled`, `--strict`, and the missing-from-disk note behave as for `query`; sort is the default name order); none → `omapic: no photos match`, exit 1. Paths: `opts.paths` plus, when `readStdin`, `in` read to the end and split on `'\n'` (or `'\0'` with `nulInput`), each entry `trimmed()` of a trailing `'\r'` and dropped when empty; nothing at all → `omapic: no paths given`, exit 1. Each path: `QFileInfo(arg).isDir()` → `omapic: <path> is a directory; use --query with --folder to select photos under it`; else `db.photoIdByPath(normalizeFolderArg(arg))`; else canonical fallback: `QFileInfo(arg).canonicalFilePath()`, matched against a lazily built map of canonical stored paths (from `db.allPhotoRefs()`, computed once on the first miss); none → `omapic: <path> is not in the library`. Every bad path reported (path as typed), then exit 1. The same photo id twice collapses to one, first position kept.
  3. **Dry run.** Print each selected photo's stored path, one per line, exit 0.
  4. **Write.** `db.beginImmediateTransaction()` fails → `omapic: could not write to the library at <libraryPath>: <lastError>`, exit 3. `tag`: ids = `db.ensureTag(name)` per deduped name (a -1 here is impossible after stage 1, but rolls back with the reserved message, exit 1); then `applyTagToPhoto(pid, tagId)` for every photo × tag. `untag`: `removeTagFromPhoto` likewise. `commitTransaction()` fails → `rollbackTransaction()`, the same `could not write` message, exit 3.
  5. **Summary** on stdout, names via `db.tagName(id)` in the deduped order, quoted with `'…'`, joined by `, `; count is distinct photos, `1 photo` singular:
     `Tagged 12 photos with 'vacation', 'summer trip'` / `Removed 'vacation' from 1 photo`. Exit 0.

- [ ] **Step 1: Extend the test harness**

In `TestCli`, change the helpers to take input:
```cpp
    int run(const QStringList &args, QString *out = nullptr, QString *err = nullptr, QIODevice *in = nullptr);
    int runRaw(const QStringList &args, QString *out = nullptr, QString *err = nullptr, QIODevice *in = nullptr);
    // The user-visible tag names on the seeded photo at `rel`, sorted; "<none>"
    // when the path is not in the library. Opens the library read-only.
    QStringList tagsOf(const QString &rel);
    // True when content_tags holds (hash, tag name).
    bool archived(const QString &hash, const QString &tagName);
    int photoId(const QString &rel);
```
`runRaw` passes `in` to `cli::runHeadless`. `tagsOf` / `archived` / `photoId` open a `Database` with `openReadOnly(dbPath(), QStringLiteral("probe_%1").arg(++counter))`, look up `photoIdByPath(path(rel))`, and read `photoTags` (names) / a direct `SELECT 1 FROM content_tags ct JOIN tags t ON t.id = ct.tag_id WHERE ct.hash = ? AND t.name = ?` through `QSqlDatabase::database(conn)`; remove the connection afterwards.

- [ ] **Step 2: Write the failing tests**

New slots (declare them after `foldersCommand`):

```cpp
void TestCli::tagByPaths()
{
    seedLibrary();
    QString out, err;
    // Absolute paths; a.jpg's byte-identical copy sub/c.jpg is tagged too.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("vacation"), QStringLiteral("--paths"),
                  path(QStringLiteral("on/b.jpg")), path(QStringLiteral("on/a.jpg"))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 2 photos with 'vacation'\n"));
    QVERIFY2(err.isEmpty(), qPrintable(err));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("vacation")));
    QVERIFY(tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("vacation")));
    QVERIFY(tagsOf(QStringLiteral("on/sub/c.jpg")).contains(QStringLiteral("vacation")));
    QVERIFY(!tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("vacation")));
    QVERIFY(archived(QStringLiteral("ha"), QStringLiteral("vacation")));
    QVERIFY(archived(QStringLiteral("hb"), QStringLiteral("vacation")));
    // Relative to the current directory; the same photo twice (and via its
    // copy) counts once; re-tagging is idempotent; a photo under a disabled
    // folder is tagged when named explicitly.
    const QString cwd = QDir::currentPath();
    QVERIFY(QDir::setCurrent(m_dir->path()));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("vacation"), QStringLiteral("two"), QStringLiteral("--paths"),
                  QStringLiteral("on/a.jpg"), QStringLiteral("./on/a.jpg"), QStringLiteral("on/sub/c.jpg"), QStringLiteral("off/e.jpg")}, &out, &err),
             cli::kExitMatches);
    QVERIFY(QDir::setCurrent(cwd));
    QCOMPARE(out, QStringLiteral("Tagged 3 photos with 'vacation', 'two'\n"));
    QVERIFY(tagsOf(QStringLiteral("off/e.jpg")).contains(QStringLiteral("two")));
    QVERIFY(tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("two")));
    // One photo: singular.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("solo"), QStringLiteral("--paths"), path(QStringLiteral("on/d.jpg"))}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'solo'\n"));
}

void TestCli::tagNamesResolveAndDedupe()
{
    seedLibrary();
    QString out, err;
    // An alias resolves to its tag; case folds; both collapse to one 'beach'.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("seaside"), QStringLiteral("Beach"), QStringLiteral("beach"),
                  QStringLiteral("New One"), QStringLiteral("new  one"), QStringLiteral("--paths"), path(QStringLiteral("on/d.jpg"))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'beach', 'New One'\n"));
    QVERIFY(tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("beach")));
    QVERIFY(tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("New One")));
    QVERIFY(!tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("seaside")));
    // Implications apply: sunset -> people, then tagging a.jpg with sunset adds people.
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("imply")));
        db.addImplication(m_sunset, m_people);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("imply"));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("sunset"), QStringLiteral("--paths"), path(QStringLiteral("on/a.jpg"))}, &out), cli::kExitMatches);
    QVERIFY(tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("people")));
    QVERIFY(tagsOf(QStringLiteral("on/sub/c.jpg")).contains(QStringLiteral("people")));
    QVERIFY(archived(QStringLiteral("ha"), QStringLiteral("people")));
}

void TestCli::tagRefusesBadNames()
{
    seedLibrary();
    QString out, err;
    const QString b = path(QStringLiteral("on/b.jpg"));
    for (const QString &reserved : {QStringLiteral("_auto:x"), QStringLiteral("_album:x"), QStringLiteral("_system:x")}) {
        QCOMPARE(run({QStringLiteral("tag"), reserved, QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
        QVERIFY2(err.contains(QStringLiteral("omapic: '%1' is reserved\n").arg(reserved)), qPrintable(err));
        QVERIFY(out.isEmpty());
    }
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("Trip"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: 'Trip' is an album; albums have their own commands\n"));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("favorites"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'favorites' is an album")));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("Trip"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'Trip' is an album")));
    // One bad name among good ones: every bad one reported, nothing written.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("good"), QStringLiteral("Trip"), QStringLiteral("_auto:z"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'Trip' is an album")));
    QVERIFY(err.contains(QStringLiteral("'_auto:z' is reserved")));
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("good")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("good")}, &out, &err), cli::kExitUsage); // the tag was never created
    // untag: the tag must exist and not be automatic.
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("nosuch"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no tag named 'nosuch'\n"));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("seaside"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches); // alias resolves
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("beach")));
}

void TestCli::tagUnknownPathWritesNothing()
{
    seedLibrary();
    QString out, err;
    const QString b = path(QStringLiteral("on/b.jpg"));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), b, QStringLiteral("nope.jpg"),
                  path(QStringLiteral("on"))}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("omapic: nope.jpg is not in the library\n")));
    QVERIFY(err.contains(QStringLiteral("omapic: %1 is a directory; use --query with --folder to select photos under it\n").arg(path(QStringLiteral("on")))));
    QVERIFY(out.isEmpty());
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("x")));
    // A file on disk that the library does not know is still "not in the library".
    touch(path(QStringLiteral("on/new.jpg")));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), path(QStringLiteral("on/new.jpg"))}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("is not in the library")));
    // A photo whose file is missing from disk can still be tagged by path.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), path(QStringLiteral("on/gone.jpg"))}, &out, &err), cli::kExitMatches);
    QVERIFY(tagsOf(QStringLiteral("on/gone.jpg")).contains(QStringLiteral("x")));
}

void TestCli::tagSymlinkedPathResolves()
{
    seedLibrary();
    QString out, err;
    const QString link = path(QStringLiteral("link"));
    if (!QFile::link(path(QStringLiteral("on")), link))
        QSKIP("cannot create a symlink here");
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), link + QStringLiteral("/b.jpg")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'x'\n"));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("x")));
    // A symlink to the file itself.
    QVERIFY(QFile::link(path(QStringLiteral("on/d.jpg")), path(QStringLiteral("dlink.jpg"))));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("y"), QStringLiteral("--paths"), path(QStringLiteral("dlink.jpg"))}, &out, &err), cli::kExitMatches);
    QVERIFY(tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("y")));
}

void TestCli::tagFromStdin()
{
    seedLibrary();
    QString out, err;
    QByteArray text = (path(QStringLiteral("on/b.jpg")) + QStringLiteral("\n\n") + path(QStringLiteral("on/d.jpg")) + QStringLiteral("\r\n")).toUtf8();
    QBuffer in(&text);
    QVERIFY(in.open(QIODevice::ReadOnly));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("piped"), QStringLiteral("--paths"), QStringLiteral("-")}, &out, &err, &in), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 2 photos with 'piped'\n"));
    QVERIFY2(err.isEmpty(), qPrintable(err));
    QVERIFY(tagsOf(QStringLiteral("on/d.jpg")).contains(QStringLiteral("piped")));
    // NUL-separated, as `query -0` prints it.
    QByteArray nul = path(QStringLiteral("on/a.jpg")).toUtf8() + '\0' + path(QStringLiteral("on/b.jpg")).toUtf8() + '\0';
    QBuffer in0(&nul);
    QVERIFY(in0.open(QIODevice::ReadOnly));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("nul"), QStringLiteral("--paths"), QStringLiteral("-"), QStringLiteral("-0")}, &out, &err, &in0), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 2 photos with 'nul'\n"));
    // A path from stdin may be mixed with arguments.
    QByteArray one = path(QStringLiteral("on/d.jpg")).toUtf8() + '\n';
    QBuffer in1(&one);
    QVERIFY(in1.open(QIODevice::ReadOnly));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("mix"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("-")}, &out, &err, &in1), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 2 photos with 'mix'\n"));
    // Nothing on stdin.
    QByteArray empty;
    QBuffer inEmpty(&empty);
    QVERIFY(inEmpty.open(QIODevice::ReadOnly));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("none"), QStringLiteral("--paths"), QStringLiteral("-")}, &out, &err, &inEmpty), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no paths given\n"));
}

void TestCli::tagByQuery()
{
    seedLibrary();
    QString out, err;
    // query's default scope: b (sunset) only.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("golden"), QStringLiteral("--query"), QStringLiteral("sunset")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'golden'\n"));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("golden")));
    // beach in the default scope: a and b (c collapses as a copy but is tagged
    // through the content; gone.jpg is missing from disk and skipped; e is
    // under a disabled folder).
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("shore"), QStringLiteral("--query"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 2 photos with 'shore'\n"));
    QVERIFY(err.contains(QStringLiteral("1 matching file is missing from disk")));
    QVERIFY(tagsOf(QStringLiteral("on/sub/c.jpg")).contains(QStringLiteral("shore")));
    QVERIFY(!tagsOf(QStringLiteral("off/e.jpg")).contains(QStringLiteral("shore")));
    QVERIFY(!tagsOf(QStringLiteral("on/gone.jpg")).contains(QStringLiteral("shore")));
    // --folder reaches a disabled root; --include-disabled widens the default.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("offbeach"), QStringLiteral("--query"), QStringLiteral("beach"),
                  QStringLiteral("--folder"), path(QStringLiteral("off"))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'offbeach'\n"));
    QVERIFY(tagsOf(QStringLiteral("off/e.jpg")).contains(QStringLiteral("offbeach")));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("--query"), QStringLiteral("beach"),
                  QStringLiteral("--include-disabled")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Removed 'beach' from 3 photos\n"));
    QVERIFY(!tagsOf(QStringLiteral("off/e.jpg")).contains(QStringLiteral("beach")));
    // No match: nothing written, exit 1. A bad query or folder: exit 2.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("never"), QStringLiteral("--query"), QStringLiteral("people sunset")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no photos match\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("never")}, &out, &err), cli::kExitUsage); // never created
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--query"), QStringLiteral("(beach")}, &out, &err), cli::kExitUsage);
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--query"), QStringLiteral("beach"),
                  QStringLiteral("--folder"), path(QStringLiteral("elsewhere"))}, &out, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("is not a library folder")));
}

void TestCli::tagDryRun()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("planned"), QStringLiteral("--query"), QStringLiteral("beach"), QStringLiteral("--dry-run")}, &out, &err),
             cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + QLatin1Char('\n') + path(QStringLiteral("on/b.jpg")) + QLatin1Char('\n'));
    QVERIFY(!tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("planned")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("planned")}, &out, &err), cli::kExitUsage); // not created
    // Dry run validates like the real thing.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("Trip"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("is an album")));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), QStringLiteral("nope.jpg"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("is not in the library")));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/b.jpg")) + QLatin1Char('\n'));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("beach")));
}

void TestCli::untagByPaths()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("--paths"), path(QStringLiteral("on/a.jpg"))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Removed 'beach' from 1 photo\n"));
    QVERIFY(!tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("beach")));
    QVERIFY(!tagsOf(QStringLiteral("on/sub/c.jpg")).contains(QStringLiteral("beach"))); // the copy too
    QVERIFY(!archived(QStringLiteral("ha"), QStringLiteral("beach")));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("beach")));         // others untouched
    // Removing a tag the photo lacks is fine and still counts the photo.
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("sunset"), QStringLiteral("--paths"),
                  path(QStringLiteral("on/a.jpg")), path(QStringLiteral("on/b.jpg"))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Removed 'beach', 'sunset' from 2 photos\n"));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).isEmpty());
}

void TestCli::tagRefusesUnopenableLibrary()
{
    QString out, err;
    const QString b = path(QStringLiteral("on/b.jpg"));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitLibrary);
    QVERIFY(err.contains(QStringLiteral("no library exists at")));
    QVERIFY(!QFile::exists(dbPath())); // never created
    seedLibrary();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("rewind_w"));
        db.setDatabaseName(dbPath());
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = %1").arg(Database::currentSchemaVersion() - 1)));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rewind_w"));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitLibrary);
    QVERIFY(err.contains(QStringLiteral("needs upgrading")));
}

void TestCli::tagFailsWhileAnotherWriterHoldsTheLock()
{
    // Takes about five seconds: the busy timeout.
    seedLibrary();
    QSqlDatabase holder = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("holder"));
    holder.setDatabaseName(dbPath());
    QVERIFY(holder.open());
    QSqlQuery hold(holder);
    QVERIFY(hold.exec(QStringLiteral("BEGIN IMMEDIATE")));
    QString out, err;
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg"))}, &out, &err), cli::kExitLibrary);
    QVERIFY2(err.startsWith(QStringLiteral("omapic: could not write to the library at ") + dbPath()), qPrintable(err));
    QVERIFY(out.isEmpty());
    QVERIFY(hold.exec(QStringLiteral("ROLLBACK")));
    holder.close();
    holder = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("holder"));
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("x")));
}
```

Add `#include <QBuffer>` to the test.

- [ ] **Step 3: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile error, `runHeadless` takes three arguments (or, after fixing only the harness, the new slots fail with exit 2 / `Unknown option`).

- [ ] **Step 4: Implement**

- `cli.h`: `int runHeadless(const Options &opts, QTextStream &out, QTextStream &err, QIODevice *in = nullptr);` with a comment: "`in` is what `-` reads for tag and untag; null means stdin."
- `cli.cpp`: `openLibrary(..., bool write = false)` chooses `openReadWrite`. `runHeadless`: after the help/completion/predicates early-outs, `const bool write = opts.command == Command::Tag || opts.command == Command::Untag;` → `openLibrary(db, opts, err, write)`; then `if (write) return runWrite(opts, db, in, out, err);` before the `Folders` branch. `runWrite` implements stages 1–5 above; for stdin, when `in == nullptr` open a `QFile` with `file.open(stdin, QIODevice::ReadOnly)`. Add `#include <QBuffer>`/`<QIODevice>`/`<QFile>` as needed.
- Dedupe helper (stage 1): keep a `QList<int> ids` for existing tags and a `QStringList pending` of new names (`tag` only); a name whose `resolveTagName` is ≥ 0 goes to `ids` unless present; otherwise its `simplified()` form goes to `pending` unless one compares equal case-insensitively. Summary order is the first-occurrence order across both lists (keep a single ordered list of variants, or record positions).

- [ ] **Step 5: Run the new tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli tagByPaths tagNamesResolveAndDedupe tagRefusesBadNames tagUnknownPathWritesNothing tagSymlinkedPathResolves tagFromStdin tagByQuery tagDryRun untagByPaths tagRefusesUnopenableLibrary tagFailsWhileAnotherWriterHoldsTheLock && ctest --test-dir build 2>&1 | tail -3`
Expected: all PASS; `100% tests passed`.

- [ ] **Step 6: Smoke test against a scratch copy of the real library**

```bash
cp ~/.local/share/omapic/library.db /tmp/claude-1000/s/790650200371/scratchpad/lib.db
build/omapic tag cli-smoke --query 'is:photo' --library /tmp/claude-1000/s/790650200371/scratchpad/lib.db --dry-run | head -3
build/omapic query --count cli-smoke --library /tmp/claude-1000/s/790650200371/scratchpad/lib.db
```
Expected: three paths, then a parse error for the unknown tag (exit 2): the dry run created nothing.

- [ ] **Step 7: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Run the tag and untag commands

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 5: Shell completion for `tag` and `untag`

**Files:**
- Modify: `src/clicompletion.cpp` (`kSubcommands` line 29; helpers after `takesFolder` line 63; zsh `kZsh` after `_omapic_query_word` and `zshScript` lines 240-258; bash `kBash` dispatch lines 430-455 and `bashScript` lines 460-490; fish `kFish` conditions near `__omapic_query_sub` and `fishScript` lines 620-660)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Consumes: Task 3's `optionsFor(Command::Tag)` / `Untag` (the `paths`, `query`, `dry-run` options).
- Produces: scripts where
  - `tag` and `untag` are subcommands (`{Command::Tag, "tag", "Apply tags to photos"}`, `{Command::Untag, "untag", "Remove tags from photos"}`);
  - a bare word on a write command completes tag names until `--paths` (or `--paths=…`) appears earlier on the line, and files from then on: zsh `_omapic_tag_or_path` (`_omapic_names tags` / `_files`), bash `_omapic_tag_or_path` (`_omapic_names tags ''` / `compopt -o default`), fish a condition `__omapic_before_paths` on `(__omapic_names tags)` with ordinary file completion otherwise;
  - the value of `--paths` completes files (`takesPath` gains `paths`);
  - the value of `--query` completes one query word (`_omapic_query_word` / `__omapic_query_words`);
  - `--folder` is repeatable in zsh as today.
- Internal helpers: `bool takesQueryText(const OptionInfo &o)` (`o.name == "query"`), `bool isWrite(Command c)`.

- [ ] **Step 1: Write the failing tests**

Extend `completionCommand`'s word list with `QStringLiteral("tag"), QStringLiteral("untag"), QStringLiteral("dry-run"), QStringLiteral("paths")`, and after the loop add:
```cpp
    const QString zsh = cli::completionScript(QStringLiteral("zsh"));
    QVERIFY(zsh.contains(QStringLiteral("_omapic_tag_or_path")));
    QVERIFY(zsh.contains(QStringLiteral("'--paths=[")));
    QVERIFY(zsh.contains(QStringLiteral("--query=[")));
    const QString fish = cli::completionScript(QStringLiteral("fish"));
    QVERIFY(fish.contains(QStringLiteral("-l paths -r -F")));
    QVERIFY(fish.contains(QStringLiteral("-l query -x -a '(__omapic_query_words)'")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_before_paths")));
    QVERIFY(!fish.contains(QStringLiteral("'__omapic_sub tag' -f\n")));
```

New slot `completionBashTagWords`:
```cpp
void TestCli::completionBashTagWords()
{
    QString why;
    const QString file = bashCompletionFile(&why);
    if (file.isEmpty())
        QSKIP(qPrintable(why));
    seedLibrary();
    auto complete = [&](const QStringList &words) { return completeBash(file, words); };
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("ta")}).contains(QStringLiteral("tag")));
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("un")}).contains(QStringLiteral("untag")));
    // Bare words before --paths are tag names, for both commands, however many.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("sun")}), QStringList{QStringLiteral("sunset")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("sun")}), QStringList{QStringLiteral("sunset")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("untag"), QStringLiteral("peo")}), QStringList{QStringLiteral("people")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("--dry-run"), QStringLiteral("sun")}), QStringList{QStringLiteral("sunset")});
    // From --paths on, words are files: no names offered (readline's default completion takes over).
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("--paths"), QStringLiteral("sun")}).isEmpty());
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("sun")}).isEmpty());
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("--paths"), QStringLiteral("="), QStringLiteral("sun")}).isEmpty());
    // --query completes a query word; --folder the folders.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--query"), QStringLiteral("is:po")}),
             QStringList{QStringLiteral("is:portrait")});
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--folder"), m_dir->path() + QStringLiteral("/o")}).contains(path(QStringLiteral("on"))));
    // The options: the write set, not query's output shapes.
    const QStringList opts = complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("--")});
    for (const QString &o : {QStringLiteral("--paths"), QStringLiteral("--query"), QStringLiteral("--dry-run"), QStringLiteral("--folder"),
                             QStringLiteral("--include-disabled"), QStringLiteral("--strict"), QStringLiteral("--library"), QStringLiteral("-0")})
        QVERIFY2(opts.contains(o), qPrintable(o));
    QVERIFY(!opts.contains(QStringLiteral("--count")));
    QVERIFY(!opts.contains(QStringLiteral("--all-copies")));
}
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli completionCommand completionBashTagWords`
Expected: `completionCommand` FAILS (`zsh lacks tag`); `completionBashTagWords` FAILS at the first bare-word assertion (empty reply) or QSKIPs if the binary is not beside the tests (then run the suite via ctest, which builds it).

- [ ] **Step 3: Implement**

- `kSubcommands`: append the two rows. `takesPath` returns true for `paths` as well as `library`.
- zsh: add to `kZsh` after `_omapic_query_word`:
  ```zsh
  # A bare word of tag/untag: a tag name until --paths has appeared, a file after.
  _omapic_tag_or_path() {
    local i
    for (( i = 1; i < CURRENT; i++ )); do
      [[ ${words[i]} == --paths(|=*) ]] && { _files; return; }
    done
    _omapic_names tags
  }
  ```
  In `zshOptionSpecs`, `--query=` gets the action `_omapic_query_word`; `--paths=` gets `_files` through `takesPath`. In `zshScript`, the write commands' positional is `'*: :_omapic_tag_or_path'`.
- bash: add to `kBash` after `_omapic_query_word`:
  ```bash
  # A bare word of tag/untag: a tag name until --paths has appeared, a file after.
  _omapic_tag_or_path() {
    local i
    for (( i = 2; i < COMP_CWORD; i++ )); do
      [[ ${COMP_WORDS[i]} == --paths ]] && { compopt -o default; return; }
    done
    _omapic_names tags ''
  }
  ```
  In `kBash`'s final `case $sub in`, add `tag|untag) _omapic_tag_or_path ;;`. In `bashScript`, `takesQueryText` → `_omapic_query_word`; `--paths` falls under `takesPath` → `compopt -o default`.
- fish: add to `kFish` beside `__omapic_query_sub`:
  ```fish
  # tag/untag, before --paths: bare words are tag names.
  function __omapic_before_paths
      set -l tokens (commandline -opc)
      test (count $tokens) -ge 2; and contains -- "$tokens[2]" tag untag; or return 1
      for t in $tokens
          string match -q -- '--paths*' $t; and return 1
      end
      return 0
  end
  ```
  and the line `complete -c omapic -n __omapic_before_paths -f -a '(__omapic_names tags)'` after the `__omapic_query_sub` one. In `fishScript`, skip the `-f` line for write commands; `takesQueryText` → ` -x -a '(__omapic_query_words)'`; `--paths` gets ` -r -F` through `takesPath`.

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && ctest --test-dir build 2>&1 | tail -3`
Expected: `100% tests passed` (zsh/fish syntax checks QSKIP as before).

- [ ] **Step 5: Commit**

```bash
git add src/clicompletion.cpp tests/tst_cli.cpp
git commit -m "Complete the tag and untag commands in every shell

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 6: README

**Files:**
- Modify: `README.md` (Command line section, lines 118-250)

**Interfaces:** none (documentation).

- [ ] **Step 1: Write the documentation**

In the example block, after the `omapic folders --counts` line, add:
```sh
omapic tag vacation 'summer trip' --paths IMG_0012.jpg  # apply tags to photos (untag removes them)
omapic tag july --query 'camera:x100 taken:2024'        # ...to a query's matches
omapic query 'is:untagged' | omapic tag triage --paths - # ...to paths on stdin (-0 for NUL-separated)
```

Change "The gallery's library can be queried from a terminal, read-only" to "… from a terminal, and tags applied or removed, …", and "The library is only ever opened read-only" to "The library is opened read-only except by `tag` and `untag`".

Add a subsection before `### Shell completion`:

```markdown
### Writing tags

`omapic tag <tag>... --paths <photo>...` applies every tag named to every
selected photo, and `omapic untag` removes them. The bare words before
`--paths` are the tags (quote a name with spaces for the shell); everything
after `--paths` is a photo. Among the photos, `-` reads paths from stdin, one
per line, or NUL-separated with `-0`, as `omapic query -0` prints them.
Instead of `--paths`, `--query '<query>'` selects exactly what `omapic query`
would list with the same `--folder`, `--include-disabled` and `--strict`.
Forgetting `--paths` is harmless: the stray filename is read as a tag and the
command stops for want of photos before creating anything.

The write is what the gallery itself does: it reaches every copy of the same
content, the tag is remembered for the content so it survives a delete and
re-import, and tag rules apply. Everything is checked first and written in one
transaction: an unknown path, a directory, or a bad tag name writes nothing
and exits 1 with every problem listed. `--dry-run` lists the photos that would
change and writes nothing. A tag that does not exist yet is created; an alias
resolves to its tag; a name that belongs to an album (Favorites included) is
refused, because albums and favourites get their own commands. The gallery
shows the change after its next rescan or restart. Exit codes: 0 written,
1 nothing selected or invalid input, 2 usage, 3 the library could not be
opened or written (for example another writer held it for more than five
seconds).
```

In the completion paragraph, after "library folders after `--folder` (the roots, then any directory),", add "tag names on `tag` and `untag` until `--paths`, files after it,".

- [ ] **Step 2: Check the rendering**

Run: `grep -n "Writing tags\|omapic tag " README.md`
Expected: the heading and the three example lines are present once each.

- [ ] **Step 3: Commit**

```bash
git add README.md
git commit -m "Document the tag and untag commands

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```
