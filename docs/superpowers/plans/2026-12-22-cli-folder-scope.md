# CLI Folder Scoping Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a repeatable `--folder <path>` scope flag to the photo-reading and name-listing subcommands, plus an `omapic folders` subcommand and shell completion for both.

**Architecture:** `Database::loadPhotos` gains an optional folder scope that replaces the active-folder clause in SQL, so duplicate collapsing happens within the scope. `src/cli.cpp` resolves `--folder` values against the registered roots after the library opens, then passes the resolved scope to the two existing photo-loading call sites. `src/clicompletion.cpp` gains a folder value completer and forwards `--folder` to its live name fetches.

**Tech Stack:** C++17, Qt 6 (Core, Sql), Qt Test, CMake/Ninja. Build with `cmake --build build`; run CLI tests with `./build/tests/tst_cli` (a single function: `./build/tests/tst_cli <functionName>`), database tests with `./build/tests/tst_database`.

**Spec:** `docs/superpowers/specs/2026-12-20-cli-folder-scope-design.md`

## Global Constraints

- The CLI opens the library read-only and never reads QSettings; `parse()` never touches the library.
- A named folder is searched whether or not its root is enabled; `--include-disabled` alongside `--folder` is accepted and has no further effect.
- Membership is the `activeClause` prefix rule: `p.path = F OR substr(p.path, 1, length(F)+1) = F || '/'`.
- Duplicate collapsing is computed within the folder scope (first in-scope copy by `added_at, id` is the representative).
- With `--folder`, a name list drops names with no in-scope photo in every output shape; exit 1 when nothing is left.
- Error message for an unknown folder, verbatim: `omapic: --folder: '<path>' is not a library folder or under one`, optional second line `  did you mean: a, b`.
- `omapic folders` counts are `FolderInfo::count` (every photo row under the folder); it takes `--library` and the output shapes only.
- Exit codes: 0 matches/listed, 1 none, 2 usage, 3 library.
- Commit messages in the repo's style: imperative, capitalised, no prefix (e.g. "Scope loadPhotos to a list of folders").

## Review Focus

1. A root whose path is a prefix of another root's name (`/p/on` and `/p/one`): scoping to `/p/on` must not include `/p/one/x.jpg`. Pinned in Task 1.
2. Overlapping scopes (`--folder on --folder on/sub`): each photo listed once. Pinned in Task 3.
3. A root that no longer exists on disk still matches by its stored path; the canonical fallback skips it rather than failing. Pinned in Task 3.
4. A root path containing a space completes as a single quoted word in bash. Pinned in Task 6.
5. `--folder=path` (equals form) and `--folder path` both accumulate; a bare `--folder` at the end of the line is a usage error. Pinned in Task 2.

---

### Task 1: Database folder scope in `loadPhotos`

**Files:**
- Modify: `src/database.h:56`
- Modify: `src/database.cpp:1462-1486` (`Database::loadPhotos`)
- Test: `tests/tst_database.cpp`

**Interfaces:**
- Produces: `QVector<Photo> Database::loadPhotos(bool activeOnly = true, const QStringList &folderScope = {});` When `folderScope` is non-empty the WHERE clause is `(<prefix test> OR <prefix test> …)` over the scope entries, bound as parameters, *instead of* `activeClause`; `activeOnly` is ignored in that case. Row order and the duplicate pass are unchanged.

- [ ] **Step 1: Write the failing test** in `tests/tst_database.cpp`, slot `loadPhotosFolderScopeReplacesActiveClause` (declare it after `activePhotoIdsExcludeDisabledFolders`):

```cpp
void TestDatabase::loadPhotosFolderScopeReplacesActiveClause()
{
    const int on = m_db->insertFolder(QStringLiteral("/lib/on"));
    const int off = m_db->insertFolder(QStringLiteral("/lib/off"));
    m_db->insertFolder(QStringLiteral("/lib/one")); // shares the prefix "on" with /lib/on
    QVERIFY(on > 0 && off > 0);
    m_db->setFolderEnabled(off, false);
    const int a = m_db->insertPhoto(QStringLiteral("/lib/on/a.jpg"), QStringLiteral("h1"));
    const int c = m_db->insertPhoto(QStringLiteral("/lib/on/sub/c.jpg"), QStringLiteral("h1")); // copy of a
    const int e = m_db->insertPhoto(QStringLiteral("/lib/off/e.jpg"), QStringLiteral("h2"));
    const int x = m_db->insertPhoto(QStringLiteral("/lib/one/x.jpg"), QStringLiteral("h3"));

    auto ids = [](const QVector<Photo> &ps) { QSet<int> s; for (const Photo &p : ps) s.insert(p.id); return s; };
    auto dup = [](const QVector<Photo> &ps, int id) { for (const Photo &p : ps) if (p.id == id) return p.isDuplicate; return false; };

    // Unscoped: active only, c is a duplicate of a.
    const QVector<Photo> all = m_db->loadPhotos();
    QCOMPARE(ids(all), (QSet<int>{a, c, x}));
    QVERIFY(dup(all, c));

    // Scoped to the disabled root: its photo is loaded regardless of activeOnly.
    QCOMPARE(ids(m_db->loadPhotos(true, {QStringLiteral("/lib/off")})), (QSet<int>{e}));
    // Scoped to /lib/on: /lib/one/x.jpg is not under it.
    QCOMPARE(ids(m_db->loadPhotos(true, {QStringLiteral("/lib/on")})), (QSet<int>{a, c}));
    // Scoped to the subfolder: c is the only copy in scope, so it is not a duplicate.
    const QVector<Photo> sub = m_db->loadPhotos(true, {QStringLiteral("/lib/on/sub")});
    QCOMPARE(ids(sub), (QSet<int>{c}));
    QVERIFY(!dup(sub, c));
    // Two folders union.
    QCOMPARE(ids(m_db->loadPhotos(true, {QStringLiteral("/lib/on/sub"), QStringLiteral("/lib/off")})), (QSet<int>{c, e}));
}
```

- [ ] **Step 2: Run it to verify it fails**

Run: `cmake --build build && ./build/tests/tst_database loadPhotosFolderScopeReplacesActiveClause`
Expected: compile error (no two-argument `loadPhotos`).

- [ ] **Step 3: Implement** the new signature in `src/database.h` (update the comment: "folderScope restricts to photos at or under any of those directories, in place of the active-folder rule") and in `src/database.cpp`. Switch the query from `exec(QString)` to `prepare` + `addBindValue` so the folder paths are bound; build the WHERE text as `"(" + N copies of "(p.path = ? OR substr(p.path, 1, length(?) + 1) = ? || '/')" joined by " OR " + ")"` binding each path three times. Keep `setForwardOnly(true)`.

- [ ] **Step 4: Run the database tests**

Run: `cmake --build build && ./build/tests/tst_database`
Expected: all PASS, including the new slot.

- [ ] **Step 5: Commit**

```bash
git add src/database.h src/database.cpp tests/tst_database.cpp
git commit -m "Let loadPhotos scope to a list of folders in place of the active rule"
```

---

### Task 2: Parse `--folder` and add `Command::Folders` to the tables

**Files:**
- Modify: `src/cli.h:62-91` (`Command` enum, `Options`)
- Modify: `src/cli.cpp:31-93` (`kCommands`, `Scope`, `kOptions`), `:628-632` (`isHeadless`), `:713-775` (option handling in `parse`), `:821-890` (`usage`)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Produces: `Command::Folders` (append to the enum after `Predicates`); `QStringList Options::folders;` (the raw `--folder` values, in order); option spec `{"folder", 0, true, WithQuery | Names, "path", "Only photos under this library folder (a root, or a directory under one); repeatable, searched even when disabled."}`; `--include-disabled` help becomes `"Include photos under disabled folders (no further effect with --folder)."`. `Folders_ = 1u << int(Command::Folders)` joins `library`, `counts`, `tsv`, `json`, `jsonl` scopes. `isHeadless(Command::Folders)` is true. `usage(Command::Folders)` prints `Usage: omapic folders [options]` and the description "List the library's root folders, one path per line, enabled or not. Counts (--counts, --tsv, --json, --jsonl) are every photo under the folder, as Settings › Library shows them." The overview gains the line `omapic folders                       list the library's root folders`.

- [ ] **Step 1: Write the failing tests.** Add to `parseValidatesOptions`:

```cpp
    // --folder: repeatable, both spellings, query commands and name lists only.
    {
        const cli::Options o = cli::parse({QStringLiteral("query"), QStringLiteral("--folder"), QStringLiteral("/a"),
                                           QStringLiteral("--folder=/b"), QStringLiteral("x")});
        QVERIFY(o.error.isEmpty());
        QCOMPARE(o.folders, (QStringList{QStringLiteral("/a"), QStringLiteral("/b")}));
    }
    QVERIFY(cli::parse({QStringLiteral("tags"), QStringLiteral("--folder"), QStringLiteral("/a")}).error.isEmpty());
    QVERIFY(cli::parse({QStringLiteral("slideshow"), QStringLiteral("--folder"), QStringLiteral("/a"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("x"), QStringLiteral("--folder")}).error.isEmpty()); // needs a value
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("--folder"), QStringLiteral("/a")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("folders"), QStringLiteral("--folder"), QStringLiteral("/a")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("folders"), QStringLiteral("--include-disabled")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("folders"), QStringLiteral("x")}).error.isEmpty()); // takes no arguments
    QVERIFY(cli::parse({QStringLiteral("folders"), QStringLiteral("--tsv"), QStringLiteral("--library=/l")}).error.isEmpty());
```

Add to `dispatchRecognisesSubcommandsOnly`:

```cpp
    QVERIFY(cli::isSubcommand(QStringLiteral("folders")));
    QVERIFY(!cli::isSubcommand(QStringLiteral("./folders")));
    QCOMPARE(cli::parse({QStringLiteral("folders")}).command, cli::Command::Folders);
    QVERIFY(cli::isHeadless(cli::Command::Folders));
```

Add to `helpAndUsage`: `QVERIFY(cli::usage().contains(QStringLiteral("omapic folders")));` and `QVERIFY(cli::usage(cli::Command::Query).contains(QStringLiteral("--folder <path>")));`.

- [ ] **Step 2: Run to verify they fail**

Run: `cmake --build build && ./build/tests/tst_cli parseValidatesOptions dispatchRecognisesSubcommandsOnly helpAndUsage`
Expected: compile error on `Command::Folders` / `o.folders`.

- [ ] **Step 3: Implement** the enum value, `Options::folders`, the `kCommands` row `{"folders", Command::Folders}`, the `Folders_` scope bit and its addition to `library`/`counts`/`tsv`/`json`/`jsonl`, the `folder` option spec, the `parse` branch (`o.folders.append(value)`; empty value → error `--folder needs a path`), `isHeadless`, and the `usage` text. In `parse`, the "takes no arguments" check already covers `folders` because `takesQuery(Command::Folders)` is false.

- [ ] **Step 4: Run the CLI tests**

Run: `./build/tests/tst_cli`
Expected: all PASS (nothing runs `folders` yet; `runHeadless` will fall into `runNameList`'s `default:` and return exit 1, which no test exercises).

- [ ] **Step 5: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Parse a repeatable --folder option and recognise the folders subcommand"
```

---

### Task 3: Resolve `--folder` against the roots and scope `query`, `view`, `slideshow`

**Files:**
- Modify: `src/cli.cpp` (new helper beside `openLibrary`; `resolveQuery:316-318`; `runHeadless:967-975`; `resolveMedia:1011-1024`)
- Test: `tests/tst_cli.cpp` (seed additions, new slot `queryFolderScope`, extend `resolveMediaForView`)

**Interfaces:**
- Consumes: `Database::loadPhotos(bool, const QStringList &)` from Task 1; `Options::folders` from Task 2.
- Produces (in the anonymous namespace of `src/cli.cpp`):
  - `QString normalizeFolderArg(const QString &arg);` — absolute against `QDir::currentPath()`, `QDir::cleanPath`, trailing `/` removed (but `/` itself stays `/`).
  - `bool isAtOrUnder(const QString &path, const QString &folder);` — the prefix rule, string-wise.
  - `int resolveFolders(const Options &opts, Database &db, QTextStream &err, QStringList &scope);` — fills `scope` with one entry per `--folder` (duplicates removed, order kept) and returns `kExitMatches`, or prints the error and returns `kExitUsage`. For each value: step 1 match the normalised value against each root's trailing-slash-stripped stored path; step 2 compare `QFileInfo(value).canonicalFilePath()` against each root's `canonicalFilePath()` (skip roots whose canonical path is empty), and on a match emit `storedRoot + canonicalValue.mid(canonicalRoot.size())`; step 3 error. Suggestions: roots ranked by the length of the common leading path components with the value, keep those with at least one component beyond `/`, at most 5.
  - `Resolved`/`resolveQuery` take the scope: change the signature to `int resolveQuery(const Options &opts, Database &db, const oql::Node &tree, const QStringList &scope, QTextStream &err, Resolved &out)` and call `db.loadPhotos(!opts.includeDisabled, scope)`.

- [ ] **Step 1: Extend the seed.** In `seedLibrary`, register a third, enabled root `path("on e")` (a space in its name, for the completion tests) with `db.insertFolder` and create the directory on disk with `QDir().mkpath`, but put no photos under it, so no existing expectation changes. Run `./build/tests/tst_cli` to confirm everything is still green.

- [ ] **Step 2: Write the failing test** `queryFolderScope` (declare after `queryScopeFlags`):

```cpp
void TestCli::queryFolderScope()
{
    seedLibrary();
    const QString on = path(QStringLiteral("on")), off = path(QStringLiteral("off"));
    QString out, err;
    auto lines = [&] { return out.split('\n', Qt::SkipEmptyParts); };

    // A root: a and b (c is a copy of a within the scope too, gone.jpg is missing).
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on, QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines(), (QStringList{path(QStringLiteral("on/a.jpg")), path(QStringLiteral("on/b.jpg"))}));
    // A subfolder: c is the only copy in scope, so it is listed.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/sub"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines(), QStringList{path(QStringLiteral("on/sub/c.jpg"))});
    // A disabled root is searched when named; --include-disabled adds nothing.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), off, QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    QCOMPARE(lines(), QStringList{path(QStringLiteral("off/e.jpg"))});
    QVERIFY(err.isEmpty());
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on, QStringLiteral("--include-disabled"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines().size(), 2);
    // Several folders union; overlapping ones list each photo once.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/sub"), QStringLiteral("--folder"), off, QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines(), (QStringList{path(QStringLiteral("on/sub/c.jpg")), path(QStringLiteral("off/e.jpg"))}));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on, QStringLiteral("--folder"), on + QStringLiteral("/sub"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines().size(), 2);
    // Trailing slash, and a relative path from the current directory.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/"), QStringLiteral("--count"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out.trimmed(), QStringLiteral("2"));
    {
        const QString cwd = QDir::currentPath();
        QVERIFY(QDir::setCurrent(m_dir->path()));
        QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), QStringLiteral("on/sub"), QStringLiteral("beach")}, &out), cli::kExitMatches);
        QDir::setCurrent(cwd);
        QCOMPARE(lines(), QStringList{path(QStringLiteral("on/sub/c.jpg"))});
    }
    // A symlinked path to a root resolves, and the listed paths are the stored ones.
    QVERIFY(QFile::link(on, path(QStringLiteral("link"))));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), path(QStringLiteral("link/sub")), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines(), QStringList{path(QStringLiteral("on/sub/c.jpg"))});
    // A root registered through a symlink is found by its real path, and the
    // listed path keeps the stored (symlinked) spelling.
    {
        QVERIFY(QDir().mkpath(path(QStringLiteral("real"))));
        QVERIFY(QFile::link(path(QStringLiteral("real")), path(QStringLiteral("alias"))));
        touch(path(QStringLiteral("real/r.jpg")));
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("more")));
        db.insertFolder(path(QStringLiteral("alias")));
        db.linkPhotoTag(db.insertPhoto(path(QStringLiteral("alias/r.jpg")), QStringLiteral("hr"), 100), m_beach);
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("more"));
    }
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), path(QStringLiteral("real")), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(lines(), QStringList{path(QStringLiteral("alias/r.jpg"))});
    // A root that no longer exists on disk still resolves by its stored path:
    // exit 1 (its only photo is gone from disk), not a usage error.
    QVERIFY(QDir(off).removeRecursively());
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), off, QStringLiteral("--count"), QStringLiteral("beach")}, &out), cli::kExitNoMatches);
    QCOMPARE(out.trimmed(), QStringLiteral("0"));
    // Not a library folder: exit 2, the message, and a suggestion.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--folder"), path(QStringLiteral("nowhere")), QStringLiteral("beach")}, &out, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("--folder: '") + path(QStringLiteral("nowhere")) + QStringLiteral("' is not a library folder or under one")));
    QVERIFY(err.contains(QStringLiteral("did you mean: ")));
    QVERIFY(err.contains(on));
}
```

Extend `resolveMediaForView` with:

```cpp
    urls.clear();
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("--folder"), path(QStringLiteral("on/sub")), QStringLiteral("beach")}), urls, err),
             cli::kExitMatches);
    QCOMPARE(urls, QList<QUrl>{QUrl::fromLocalFile(path(QStringLiteral("on/sub/c.jpg")))});
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("--folder"), path(QStringLiteral("nowhere")), QStringLiteral("beach")}), urls, err),
             cli::kExitUsage);
```

- [ ] **Step 3: Run to verify failure**

Run: `cmake --build build && ./build/tests/tst_cli queryFolderScope resolveMediaForView`
Expected: FAIL (the scope is ignored, so the subfolder case lists a and b).

- [ ] **Step 4: Implement** `normalizeFolderArg`, `isAtOrUnder`, `resolveFolders`, the `resolveQuery` signature change, and the two call sites: in `runHeadless` after `openLibrary` succeeds and before `parseQuery`, and in `resolveMedia` likewise, call `resolveFolders` and return its code on failure. Add `#include <QDir>`.

- [ ] **Step 5: Run the CLI tests**

Run: `./build/tests/tst_cli`
Expected: all PASS.

- [ ] **Step 6: Commit**

```bash
git add src/cli.cpp tests/tst_cli.cpp
git commit -m "Scope query, view and slideshow to the library folders named with --folder"
```

---

### Task 4: Scope the name lists

**Files:**
- Modify: `src/cli.cpp` (`scopedPhotos:389-400`, `nameRows:402-512`, `runHeadless`)
- Test: `tests/tst_cli.cpp` (new slot `listCommandsFolderScope`)

**Interfaces:**
- Consumes: `resolveFolders` and `Options::folders` from Tasks 2–3.
- Produces: `QVector<Photo> scopedPhotos(const Options &opts, Database &db, const QStringList &scope)`; `QVector<NameRow> nameRows(const Options &opts, Database &db, const QStringList &scope)`; `int runNameList(const Options &opts, Database &db, const QStringList &scope, QTextStream &out)`. With a non-empty scope, `nameRows` always counts (`counting = opts.output != Output::Plain || !scope.isEmpty()`) and drops rows whose `count == 0` before sorting.

- [ ] **Step 1: Write the failing test**

```cpp
void TestCli::listCommandsFolderScope()
{
    seedLibrary();
    const QString on = path(QStringLiteral("on")), sub = on + QStringLiteral("/sub");
    QString out;
    // Counts within the scope; names with no in-scope photo are dropped in every shape.
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--folder"), sub}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\t1\n"));
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--folder"), sub}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\n"));
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--tsv"), QStringLiteral("--folder"), on}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\t2\t\nParis\t1\tPlace\npeople\t1\t\nsunset\t1\t\n"));
    // No album has a photo under on/sub: empty, exit 1.
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--folder"), sub}, &out), cli::kExitNoMatches);
    QVERIFY(out.isEmpty());
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--counts"), QStringLiteral("--folder"), on}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Beachy\t1\nFavorites\t1\nTrip\t1\n"));
    QCOMPARE(run({QStringLiteral("categories"), QStringLiteral("--json"), QStringLiteral("--folder"), on}, &out), cli::kExitMatches);
    QCOMPARE(QJsonDocument::fromJson(out.toUtf8()).array().first().toObject().value(QStringLiteral("count")).toInt(), 1);
    // A disabled root is counted when named.
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--folder"), path(QStringLiteral("off"))}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\t1\n"));
    // An unknown folder is the same usage error as for query.
    QString err;
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--folder"), path(QStringLiteral("nowhere"))}, &out, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("is not a library folder or under one")));
    // Without --folder the plain list is still the whole vocabulary.
    QCOMPARE(run({QStringLiteral("tags")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\nParis\npeople\nsunset\n"));
}
```

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build && ./build/tests/tst_cli listCommandsFolderScope`
Expected: FAIL (plain `tags --folder` prints every tag).

- [ ] **Step 3: Implement** the three signature changes and the count-0 drop; `runHeadless` passes the resolved scope.

- [ ] **Step 4: Run the CLI tests**

Run: `./build/tests/tst_cli`
Expected: all PASS.

- [ ] **Step 5: Commit**

```bash
git add src/cli.cpp tests/tst_cli.cpp
git commit -m "Scope the tag, album and category lists with --folder"
```

---

### Task 5: The `omapic folders` subcommand

**Files:**
- Modify: `src/cli.cpp` (new `runFolders` beside `runNameList`; dispatch in `runHeadless`)
- Test: `tests/tst_cli.cpp` (new slot `foldersCommand`)

**Interfaces:**
- Consumes: `Database::loadFolders()` (`FolderInfo{id, path, count, enabled}`, `ORDER BY path`), `printJson`.
- Produces: `int runFolders(const Options &opts, Database &db, QTextStream &out);` Plain: `path\n`; `Counts`: `path\tcount\n`; `Tsv`: `path\tcount\t(enabled|disabled)\n`; `Json`/`Jsonl`: objects `{"path": …, "count": N, "enabled": bool}`. Returns `kExitNoMatches` when there are no folders.

- [ ] **Step 1: Write the failing test**

```cpp
void TestCli::foldersCommand()
{
    seedLibrary();
    const QString on = path(QStringLiteral("on")), off = path(QStringLiteral("off")), one = path(QStringLiteral("on e"));
    QString out;
    // Every root, enabled or not, ordered by path ("off" < "on" < "on e").
    QCOMPARE(run({QStringLiteral("folders")}, &out), cli::kExitMatches);
    QCOMPARE(out, off + '\n' + on + '\n' + one + '\n');
    // Counts are every photo row under the folder: on has a, b, sub/c, d and the
    // missing gone.jpg; "on e" is registered but empty.
    QCOMPARE(run({QStringLiteral("folders"), QStringLiteral("--counts")}, &out), cli::kExitMatches);
    QCOMPARE(out, off + QStringLiteral("\t1\n") + on + QStringLiteral("\t5\n") + one + QStringLiteral("\t0\n"));
    QCOMPARE(run({QStringLiteral("folders"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QCOMPARE(out, off + QStringLiteral("\t1\tdisabled\n") + on + QStringLiteral("\t5\tenabled\n") + one + QStringLiteral("\t0\tenabled\n"));
    QCOMPARE(run({QStringLiteral("folders"), QStringLiteral("--json")}, &out), cli::kExitMatches);
    const QJsonArray arr = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(arr.size(), 3);
    QCOMPARE(arr.first().toObject(), (QJsonObject{{QStringLiteral("path"), off}, {QStringLiteral("count"), 1}, {QStringLiteral("enabled"), false}}));
    QCOMPARE(run({QStringLiteral("folders"), QStringLiteral("--jsonl")}, &out), cli::kExitMatches);
    QCOMPARE(out.split('\n', Qt::SkipEmptyParts).size(), 3);
    // A library with no folders: nothing listed, exit 1.
    {
        Database db;
        QVERIFY(db.open(path(QStringLiteral("empty.db")), QStringLiteral("empty")));
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("empty"));
    }
    QCOMPARE(runRaw({QStringLiteral("folders"), QStringLiteral("--library=") + path(QStringLiteral("empty.db"))}, &out), cli::kExitNoMatches);
    QVERIFY(out.isEmpty());
    // --help names the subcommand.
    QCOMPARE(runRaw({QStringLiteral("folders"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("Usage: omapic folders")));
}
```

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build && ./build/tests/tst_cli foldersCommand`
Expected: FAIL (falls into `runNameList`'s default branch, prints nothing, exit 1 on the seeded library).

- [ ] **Step 3: Implement** `runFolders` and dispatch it in `runHeadless` right after `openLibrary` succeeds (before `resolveFolders`, since `folders` takes none).

- [ ] **Step 4: Run the CLI tests**

Run: `./build/tests/tst_cli`
Expected: all PASS.

- [ ] **Step 5: Commit**

```bash
git add src/cli.cpp tests/tst_cli.cpp
git commit -m "Add omapic folders, listing the library's root folders"
```

---

### Task 6: Shell completion for `folders` and `--folder`

**Files:**
- Modify: `src/clicompletion.cpp` (`kSubcommands:27-36`, `takesPath:53-56`, the three templates and their generators)
- Test: `tests/tst_cli.cpp` (extend `completionBashCompletesInsideQuotes`; add `completionBashFolderValues`)

**Interfaces:**
- Consumes: `omapic folders --tsv` (path, count, enabled|disabled) from Task 5; `optionsFor(Command::Folders)`.
- Produces: `bool takesFolder(const OptionInfo &o)` (true for `folder`); `kSubcommands` row `{Command::Folders, "folders", "List the library's root folders"}`. In each template the single `--library` pass-through becomes a pass-through of `--library=…` and every `--folder=…` on the line (zsh `_omapic_passthrough` printing one per line, bash `_omapic_passthrough` likewise, fish `__omapic_passthrough`), used by every name fetch. A folder-value completer per shell: zsh `_omapic_folders` = `_alternative 'folders:library folder:_omapic_folder_roots' 'directories:directory:_files -/'` where `_omapic_folder_roots` describes each root with `"<count> photos, disabled"` or `"<count> photos"`; bash `_omapic_folders` = roots from `omapic folders --tsv` plus `compgen -d -- "$cur"` entries not already present, through `_omapic_add`; fish `__omapic_folders` prints `path\tdesc` lines for the roots followed by `__fish_complete_directories (commandline -ct)`. The folder option's value action uses these (`zshOptionSpecs`, `bashScript`'s `@VALUES@`, `fishScript`'s `-x -a '(__omapic_folders)'`). The `folders` subcommand gets the name-list treatment (`-f`, no positional).

- [ ] **Step 1: Write the failing tests.** Factor the `complete` lambda out of `completionBashCompletesInsideQuotes` into a private helper `QStringList completeBash(const QStringList &words)` (same body; QSKIPs move to the callers via a `bool bashCompletionAvailable()` check or stay duplicated — builder's call). Add:

```cpp
void TestCli::completionBashFolderValues()
{
    // (same two QSKIP guards as completionBashCompletesInsideQuotes)
    seedLibrary();
    const QString on = path(QStringLiteral("on")), off = path(QStringLiteral("off")), one = path(QStringLiteral("on e"));
    // --folder offers the library roots (a space-containing one quoted) plus directories.
    QStringList got = completeBash({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), m_dir->path() + QStringLiteral("/o")});
    QVERIFY(got.contains(on));
    QVERIFY(got.contains(off));
    QVERIFY(got.contains(QStringLiteral("%1/on\\ e").arg(m_dir->path())));
    QCOMPARE(got.count(on), 1); // the directory pass does not repeat a root
    // A subdirectory that is not a root still completes as a directory.
    got = completeBash({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/s")});
    QCOMPARE(got, QStringList{on + QStringLiteral("/sub")});
    // The same after --folder= and for the name lists.
    got = completeBash({QStringLiteral("omapic"), QStringLiteral("tags"), QStringLiteral("--folder"), QStringLiteral("="), m_dir->path() + QStringLiteral("/of")});
    QCOMPARE(got, QStringList{off});
    // A --folder on the line narrows the tags offered.
    got = completeBash({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/sub"), QStringLiteral("")});
    QVERIFY(got.contains(QStringLiteral("beach")));
    QVERIFY(!got.contains(QStringLiteral("sunset")));
    // The folders subcommand completes and takes the list options.
    QVERIFY(completeBash({QStringLiteral("omapic"), QStringLiteral("fol")}).contains(QStringLiteral("folders")));
    got = completeBash({QStringLiteral("omapic"), QStringLiteral("folders"), QStringLiteral("--")});
    QVERIFY(got.contains(QStringLiteral("--tsv")));
    QVERIFY(!got.contains(QStringLiteral("--folder")));
}
```

The zsh and fish scripts are only syntax-checked when those shells are installed (`checkCompletionSyntax`); they are not on this machine, so also eyeball-check them by diffing `omapic completion zsh` / `fish` before and after and confirming the `@VALUES@`/option lines for `folder` and `folders` look right.

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build && ./build/tests/tst_cli completionBashFolderValues`
Expected: FAIL (no roots offered; `folders` not a known subcommand).

- [ ] **Step 3: Implement** the template and generator changes in all three shells. Update each script's header comment ("--library and --folder already on the line are honoured"). In bash, the value case for `folder` is `_omapic_folders; return`; in zsh the action is `_omapic_folders`; in fish `-x -a '(__omapic_folders)'`.

- [ ] **Step 4: Run the CLI tests**

Run: `./build/tests/tst_cli`
Expected: all PASS (zsh/fish syntax checks QSKIP here).

- [ ] **Step 5: Commit**

```bash
git add src/clicompletion.cpp tests/tst_cli.cpp
git commit -m "Complete --folder values and the folders subcommand in the shell scripts"
```

---

### Task 7: Documentation

**Files:**
- Modify: `README.md:118-233` (Command line section)
- Modify: `src/cli.h:14-56` (header comment)

- [ ] **Step 1: README.** In the example block add, after the `omapic tags --library` line:

```sh
omapic query --folder ~/Pictures/Trips beach       # only under that library folder (repeat --folder for several)
omapic folders --counts                            # the library's root folders, enabled or not
```

Change `omapic tags | albums | categories` to `omapic tags | albums | categories | folders`. In the paragraph that begins "`--json` prints an indented array", add `folders` `{path, count, enabled}` to the object list and a sentence: "`folders` lists every root folder, enabled or not, and its count is every photo under it, the number Settings › Library shows." After the paragraph beginning "`query`, `view` and `slideshow` share the scope and sort flags", add a paragraph:

> `--folder <path>` restricts any of these, and the name lists, to photos under one library folder: a root from Settings › Library, or any directory under one. Repeat it for several folders. A folder named this way is searched even when it is disabled in the gallery, so `--folder` is the targeted form of `--include-disabled`, which has no further effect beside it. Duplicate copies collapse within the chosen folders, so a photo whose other copy lies elsewhere is still listed once. A path that is not under any library folder is an error with suggestions.

In the Shell completion section's first paragraph, add "and library folders after `--folder`" to the list of what is completed, and "`--folder` … already on the line" to the honoured flags.

- [ ] **Step 2: `src/cli.h` header comment.** Add `[--folder <path>]...` to the `query`, `tags|albums|categories`, `view` and `slideshow` synopsis lines; add `omapic folders [--counts | --tsv | --json | --jsonl]`; replace the sentence "The one piece of library state it honours is which folders are enabled" with one that also says `--folder` names folders explicitly and searches them regardless.

- [ ] **Step 3: Verify** `omapic query --help`, `omapic folders --help` and `omapic --help` read correctly:

Run: `./build/omapic --help | grep folders && ./build/omapic folders --help && ./build/omapic query --help | grep -- --folder`
Expected: each prints the new line.

- [ ] **Step 4: Commit**

```bash
git add README.md src/cli.h
git commit -m "Document --folder and the folders subcommand"
```

---

### Task 8: Whole-feature check

- [ ] **Step 1: Full test run**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all tests pass (zsh/fish syntax checks skip).

- [ ] **Step 2: Smoke test against the real library, read-only**

Run: `./build/omapic folders --tsv && ./build/omapic query --count --folder "$(./build/omapic folders | head -1)" is:photo`
Expected: the roots print; the count is a number and the exit is 0 or 1.

- [ ] **Step 3: Commit the spec and plan if not yet committed**

```bash
git add docs/superpowers/specs/2026-12-20-cli-folder-scope-design.md docs/superpowers/plans/2026-12-22-cli-folder-scope.md
git commit -m "Add the CLI folder scoping design and plan"
```
