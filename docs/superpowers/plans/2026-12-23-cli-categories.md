# CLI Categories Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add `omapic categorize`, `omapic uncategorize` and `omapic category create|rename|color|delete`, give `omapic tag` a `--no-create` flag, and make every write command's `--dry-run` report on stderr what it would create and do.

**Architecture:** Everything is metadata on `tags` / `tag_categories`; no photo rows are touched, so the new commands reuse the tag-name resolution, read-write open and immediate transaction that `tag`/`untag` introduced, with three new `run*` functions in `cli.cpp`. The parser gains two more "bare words are tags" commands and one command whose first word is a sub-verb. `Database` already has every primitive. Completion and README follow the existing generators and sections.

**Tech Stack:** Qt 6.5+ / C++17, CMake + Ninja, Qt Test (`ctest --test-dir build`), SQLite via Qt SQL.

**Spec:** `docs/superpowers/specs/2026-12-23-cli-categories-design.md` (builds on `docs/superpowers/specs/2026-12-22-cli-tag-write-design.md`)

## Global Constraints

- Only `Database` touches SQL; the CLI calls `ensureTag`, `resolveTagName`, `isReservedTagName`, `sanitizeTagName`, `albumIdByDisplayName`, `categoryIdByName`, `ensureCategory`, `insertCategory`, `renameCategory`, `setCategoryColor`, `deleteCategory`, `setTagCategory`, `loadCategories`, `categoryName`, `tagName`.
- Every write goes through `openLibrary(db, opts, err, /*write=*/true)` and `beginImmediateTransaction()` … `commitTransaction()`, with `rollbackTransaction()` and the existing `could not write to the library at <path>: …` message (exit 3) on failure. Validation happens before the transaction; a dry run never opens one.
- Exit codes: 0 done, 1 bad name / nothing to do, 2 usage, 3 library cannot be opened or written. Error lines start with `omapic: `; exact wording below is fixed where the spec fixes it.
- The two system categories are never listed, matched, renamed, recoloured or deleted; `categoryIdByName` already excludes them, `isReservedTagName` refuses the `_system:` prefix. Album names are refused by `categorize` as `tag` refuses them.
- No sidecar queueing, no gallery notification. The gallery shows CLI changes after rescan or restart; every new command's help description ends with that sentence.
- `ctest --test-dir build` stays green after every task. Commits: imperative, capitalised, no prefix, ending `Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>`.
- Only bash is installed; zsh and fish scripts are string-checked.

## Review Focus

1. `categorize` with a tag that is currently in another category: it moves, and the summary counts it. Test: Task 3 `categorizeCommand`.
2. `category rename` to the same name with different casing: allowed, not a conflict. Test: Task 4 `categoryRename`.
3. `category delete --force` on a category a smart album's `cat:` term names: the smart album still parses and the tags are uncategorised. Test: Task 4 `categoryDelete`.
4. `tag --no-create --dry-run` with a missing name: exit 1 and no "would create" line, the same as the real run. Test: Task 2 `tagNoCreate`.
5. `categorize --no-create` where the tag exists but the category does not: refused for the category, nothing written, the tag untouched. Test: Task 3 `categorizeCommand`.

---

### Task 1: Colour slot in the `categories` lists

**Files:**
- Modify: `src/cli.cpp` (`nameRows`, `case Command::Categories` ~line 608; `runNameList` Tsv branch ~line 650)
- Modify: `src/clicompletion.cpp` (zsh `_omapic_names` ~line 122; fish `__omapic_names` ~line 590)
- Test: `tests/tst_cli.cpp` (`listCommands`, `listCommandJson`, `completionCommand`)

**Interfaces:**
- Produces: `omapic categories --tsv` rows are `name \t count \t slot`; `--json`/`--jsonl` objects are `{name, count, color}`; plain and `--counts` unchanged. zsh/fish describe a category as `slot N, M photos`.

- [ ] **Step 1: Write the failing tests**

In `listCommands`, change the `categories --tsv` expectation:
```cpp
    QCOMPARE(out, QStringLiteral("Place\t1\t0\n"));
```
In `listCommandJson`, change the categories object:
```cpp
    QCOMPARE(cats.first().toObject(), (QJsonObject{{QStringLiteral("name"), QStringLiteral("Place")}, {QStringLiteral("count"), 1}, {QStringLiteral("color"), 0}}));
```
In `completionCommand`, after the fish assertions:
```cpp
    QVERIFY(zsh.contains(QStringLiteral("slot $extra")));
    QVERIFY(fish.contains(QStringLiteral("slot $f[3]")));
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli listCommands listCommandJson completionCommand 2>&1 | grep -E "FAIL|Totals"`
Expected: three FAILs.

- [ ] **Step 3: Implement**

In `nameRows`' categories branch, build `QHash<int, int> slotById` from `db.loadCategories()` once, then per row set `r.extra = QString::number(slot)` and add `{"color", slot}` to `r.json`. In `runNameList`'s Tsv branch, drop the `if (opts.command != Command::Categories)` guard so the third field prints for every list. In `kZsh`'s `_omapic_names`, make the description `[[ $kind == categories ]] && desc="slot $extra, $desc" || desc="$extra, $desc"` when `$extra` is set; same idea in fish with `$f[3]` and `$kind`.

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && ctest --test-dir build 2>&1 | grep -E "tests passed|Failed"`
Expected: `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/cli.cpp src/clicompletion.cpp tests/tst_cli.cpp
git commit -m "Show each category's colour slot in the categories lists

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 2: `tag --no-create` and the dry-run report for `tag` / `untag`

**Files:**
- Modify: `src/cli.h` (`Options`: `bool noCreate = false;`)
- Modify: `src/cli.cpp` (`kOptions`; `parse`; `resolveWriteTags`; `runWrite` dry-run branch; `usage`)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Consumes: existing `WriteTag { int id; QString name; }`, `resolveWriteTags`, `runWrite`.
- Produces:
  - `Options::noCreate` set by `--no-create`; option spec `{"no-create", 0, false, Tag_, "", "Refuse to create a tag (or category) that does not exist yet."}` (Task 3 widens the scope).
  - `resolveWriteTags(const Options&, Database&, QTextStream &err, QList<WriteTag>&)` treats a missing tag as `omapic: no tag named '<name>'` when `opts.command == Command::Untag || opts.noCreate`.
  - Dry run on `tag`/`untag`: stdout unchanged (paths); stderr gets `omapic: would create tag '<name>'` per `WriteTag` with `id < 0` (in order), then `omapic: would tag <N photo(s)> with 'a', 'b'` or `omapic: would remove 'a', 'b' from <N photo(s)>`. Names in the summary: existing tags by `db.tagName(id)`, new ones by their sanitised name.
- Usage error: `--no-create` on `untag` is `Unknown option --no-create` (scope).

- [ ] **Step 1: Write the failing tests**

New slot `tagNoCreate` (declare after `tagDryRun`), and extend `tagDryRun`:

```cpp
void TestCli::tagNoCreate()
{
    seedLibrary();
    QString out, err;
    const QString b = path(QStringLiteral("on/b.jpg"));
    // Existing names (an alias counts) write as usual.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("seaside"), QStringLiteral("people"), QStringLiteral("--no-create"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'beach', 'people'\n"));
    // A missing name is refused like untag refuses it; every missing name listed; nothing written.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("people"), QStringLiteral("nope"), QStringLiteral("nada"), QStringLiteral("--no-create"), QStringLiteral("--paths"), path(QStringLiteral("on/d.jpg"))}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no tag named 'nope'\nomapic: no tag named 'nada'\n"));
    QVERIFY(out.isEmpty());
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("nope")}, &out, &err), cli::kExitUsage); // never created
    // The dry run exits the same way and never says "would create".
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("nope"), QStringLiteral("--no-create"), QStringLiteral("--dry-run"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitNoMatches);
    QVERIFY(!err.contains(QStringLiteral("would create")));
    QVERIFY(out.isEmpty());
    // untag never creates, so it does not take the flag.
    QVERIFY(cli::parse({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("--no-create"), QStringLiteral("--paths"), b}).error.startsWith(QStringLiteral("Unknown option")));
}
```

In `tagDryRun`, after the first `QCOMPARE(out, …a.jpg…b.jpg…)`:
```cpp
    QCOMPARE(err, QStringLiteral("omapic: would create tag 'planned'\n"
                                 "omapic: would tag 2 photos with 'planned'\n"));
```
and after the `untag … --dry-run` `QCOMPARE(out, …b.jpg…)`:
```cpp
    QCOMPARE(err, QStringLiteral("omapic: would remove 'beach' from 1 photo\n"));
```
Add, before the untag dry run, an existing-plus-new mix:
```cpp
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("fresh"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would create tag 'fresh'\n"
                                 "omapic: would tag 1 photo with 'beach', 'fresh'\n"));
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli tagNoCreate tagDryRun 2>&1 | grep -E "FAIL|Totals|Actual|Expected"`
Expected: `tagNoCreate` fails at the first parse (`Unknown option --no-create`); `tagDryRun` fails on the stderr comparison.

- [ ] **Step 3: Implement**

Add the option and field; in `parse`, `no-create` → `o.noCreate = true`. In `resolveWriteTags`, replace the `removing` test for the missing-name error with `const bool mustExist = opts.command == Command::Untag || opts.noCreate;`. In `runWrite`'s dry-run branch, after printing the paths, print the create lines and the summary to `err` (factor the count/names formatting into a small helper shared with the real summary: `QString photoCount(int n)` → `"1 photo"` / `"N photos"`, and `QString quotedNames(const QList<WriteTag>&, Database&)`). Add `--no-create` to `tag`'s usage description sentence list if the generated option table does not already show it (it does; nothing more).

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && ctest --test-dir build 2>&1 | grep -E "tests passed|Failed"`
Expected: `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Add --no-create and a dry-run report to tag and untag

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 3: `categorize` and `uncategorize`

**Files:**
- Modify: `src/cli.h` (`Command` enum: append `Categorize, Uncategorize`; `Options`: `QString category;`; header synopsis)
- Modify: `src/cli.cpp` (`kCommands`; `Scope`; `kOptions`; `parse`; `isHeadless`; `usage`; new `runCategorize`; `runHeadless` dispatch)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Consumes: Task 2's `noCreate`, `resolveWriteTags` (its `mustExist` rule must also fire for `opts.noCreate` on `Categorize`, and for `Uncategorize` always), `photoCount`/`quotedNames` helpers (rename to `countOf(int n, const char *noun)` if a noun parameter is needed: `"1 tag"` / `"3 tags"`).
- Produces:
  - `enum class Command { …, Tag, Untag, Categorize, Uncategorize };`
  - `Scope`: `Categorize_`, `Uncategorize_`, `TagWords = Write | Categorize_ | Uncategorize_` (commands whose bare words are tags); `WithLibrary |= Categorize_ | Uncategorize_`. `no-create` scope becomes `Tag_ | Categorize_`; `dry-run` scope `Write | Categorize_ | Uncategorize_` (Task 4 adds `Category_`).
  - Option `{"category", 0, true, Categorize_, "name", "The category to put the tags in (created if missing)."}` → `Options::category`.
  - `parse`: for `Categorize`/`Uncategorize`, bare words go to `o.tags` (the `word` lambda's tag branch; no `--paths`). Validation, exact text: no tags → `categorize needs at least one tag name` / `uncategorize needs at least one tag name`; blank tag → `a tag name must not be blank`; `categorize` without `--category` → `categorize needs --category <name>`; `--category` blank after `simplified()` → `--category needs a name`.
  - `int runCategorize(const Options&, Database&, QTextStream &out, QTextStream &err)`:
    1. `resolveWriteTags` (reserved/album refusals, `no tag named` when `Uncategorize` or `noCreate`, dedupe).
    2. `Categorize` only: `name = Database::sanitizeTagName(opts.category)`; `isReservedTagName(name)` → `omapic: '<as typed>' is reserved`, exit 1; `catId = db.categoryIdByName(name)`; `catId < 0 && opts.noCreate` → `omapic: no category named '<as typed>'`, exit 1.
    3. Dry run: stderr `omapic: would create tag '<name>'` per new tag, `omapic: would create category '<name>'` if `catId < 0`, then `omapic: would categorize <N tag(s)> under '<category>'` / `omapic: would uncategorize <N tag(s)>`; exit 0.
    4. Transaction: `ensureCategory` if needed, `ensureTag` for new tags, `setTagCategory(tagId, catId)` (or `-1`) for each; commit. Summary on stdout: `Categorized 3 tags under 'People'` / `Uncategorized 2 tags` (`1 tag` singular). The category name in summaries is `db.categoryName(catId)`.
  - `isHeadless` true for both. `usage`: synopsis `Usage: omapic categorize [options] <tag>... --category <name>` and `Usage: omapic uncategorize [options] <tag>...`; overview lines in `usage()`; descriptions ending with the rescan sentence.

- [ ] **Step 1: Write the failing tests**

New slots `parseCategoryWords`, `categorizeCommand`, `uncategorizeCommand` (declare after `tagNoCreate`). Add a probe helper beside `tagsOf`:
```cpp
    // The category name of the tag called `name`, "" when uncategorised, "<none>" when no such tag.
    QString categoryOf(const QString &name);
```
(open read-only, `resolveTagName`, then `tagCategoryId` and `categoryName`.)

```cpp
void TestCli::parseCategoryWords()
{
    using cli::parse;
    cli::Options o = parse({QStringLiteral("categorize"), QStringLiteral("Alice"), QStringLiteral("Uncle Ted"), QStringLiteral("--category"), QStringLiteral("People")});
    QCOMPARE(o.command, cli::Command::Categorize);
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.tags, QStringList({QStringLiteral("Alice"), QStringLiteral("Uncle Ted")}));
    QCOMPARE(o.category, QStringLiteral("People"));
    o = parse({QStringLiteral("categorize"), QStringLiteral("--category=People"), QStringLiteral("--no-create"), QStringLiteral("--dry-run"), QStringLiteral("x")});
    QVERIFY(o.error.isEmpty() && o.noCreate && o.dryRun && o.tags == QStringList{QStringLiteral("x")});
    o = parse({QStringLiteral("uncategorize"), QStringLiteral("beach"), QStringLiteral("sunset"), QStringLiteral("--dry-run")});
    QCOMPARE(o.command, cli::Command::Uncategorize);
    QVERIFY(o.error.isEmpty() && o.dryRun);
    QCOMPARE(o.tags, QStringList({QStringLiteral("beach"), QStringLiteral("sunset")}));
    QCOMPARE(parse({QStringLiteral("categorize"), QStringLiteral("--category"), QStringLiteral("People")}).error, QStringLiteral("categorize needs at least one tag name"));
    QCOMPARE(parse({QStringLiteral("uncategorize")}).error, QStringLiteral("uncategorize needs at least one tag name"));
    QCOMPARE(parse({QStringLiteral("categorize"), QStringLiteral("x")}).error, QStringLiteral("categorize needs --category <name>"));
    QCOMPARE(parse({QStringLiteral("categorize"), QStringLiteral("x"), QStringLiteral("--category"), QStringLiteral(" ")}).error, QStringLiteral("--category needs a name"));
    QCOMPARE(parse({QStringLiteral("categorize"), QStringLiteral(" "), QStringLiteral("--category"), QStringLiteral("P")}).error, QStringLiteral("a tag name must not be blank"));
    QVERIFY(parse({QStringLiteral("uncategorize"), QStringLiteral("x"), QStringLiteral("--category"), QStringLiteral("P")}).error.startsWith(QStringLiteral("Unknown option")));
    QVERIFY(parse({QStringLiteral("uncategorize"), QStringLiteral("x"), QStringLiteral("--no-create")}).error.startsWith(QStringLiteral("Unknown option")));
    QVERIFY(parse({QStringLiteral("categorize"), QStringLiteral("x"), QStringLiteral("--category"), QStringLiteral("P"), QStringLiteral("--paths"), QStringLiteral("a")}).error.startsWith(QStringLiteral("Unknown option")));
    QVERIFY(cli::isHeadless(cli::Command::Categorize) && cli::isHeadless(cli::Command::Uncategorize));
    QString out;
    QCOMPARE(runRaw({QStringLiteral("categorize"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic categorize [options] <tag>... --category <name>")));
    QVERIFY(out.contains(QStringLiteral("next rescan or restart")));
    QCOMPARE(runRaw({QStringLiteral("uncategorize"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic uncategorize [options] <tag>...")));
}

void TestCli::categorizeCommand()
{
    seedLibrary();
    QString out, err;
    // Creates the category and the missing tag; an existing tag joins; a tag in
    // another category (Paris in Place) moves; the alias resolves to beach.
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Alice"), QStringLiteral("seaside"), QStringLiteral("Paris"), QStringLiteral("--category"), QStringLiteral("People")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Categorized 3 tags under 'People'\n"));
    QVERIFY2(err.isEmpty(), qPrintable(err));
    QCOMPARE(categoryOf(QStringLiteral("Alice")), QStringLiteral("People"));
    QCOMPARE(categoryOf(QStringLiteral("beach")), QStringLiteral("People"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("People"));
    QCOMPARE(categoryOf(QStringLiteral("sunset")), QString());
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("People\nPlace\n"));
    // Already there: fine, still counted. Case-insensitive category match; singular.
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Alice"), QStringLiteral("--category"), QStringLiteral("people")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Categorized 1 tag under 'People'\n"));
    // --no-create: a missing tag, then a missing category, each refused alone; nothing written.
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Bob"), QStringLiteral("--category"), QStringLiteral("People"), QStringLiteral("--no-create")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no tag named 'Bob'\n"));
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Alice"), QStringLiteral("--category"), QStringLiteral("Events"), QStringLiteral("--no-create")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no category named 'Events'\n"));
    QCOMPARE(categoryOf(QStringLiteral("Alice")), QStringLiteral("People"));
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("People\nPlace\n"));
    // Reserved and album names refused; reserved category refused.
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Trip"), QStringLiteral("--category"), QStringLiteral("People")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'Trip' is an album")));
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("_auto:x"), QStringLiteral("--category"), QStringLiteral("People")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'_auto:x' is reserved")));
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Alice"), QStringLiteral("--category"), QStringLiteral("_system:Albums")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: '_system:Albums' is reserved\n"));
    // Dry run: create lines, then the would-summary; nothing written.
    QCOMPARE(run({QStringLiteral("categorize"), QStringLiteral("Carol"), QStringLiteral("Alice"), QStringLiteral("--category"), QStringLiteral("Friends"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QVERIFY(out.isEmpty());
    QCOMPARE(err, QStringLiteral("omapic: would create tag 'Carol'\n"
                                 "omapic: would create category 'Friends'\n"
                                 "omapic: would categorize 2 tags under 'Friends'\n"));
    QCOMPARE(categoryOf(QStringLiteral("Carol")), QStringLiteral("<none>"));
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("People\nPlace\n"));
}

void TestCli::uncategorizeCommand()
{
    seedLibrary();
    QString out, err;
    // Paris leaves Place; beach (no category) still counts.
    QCOMPARE(run({QStringLiteral("uncategorize"), QStringLiteral("Paris"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Uncategorized 2 tags\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QString());
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitMatches); // the category itself stays
    QCOMPARE(out, QStringLiteral("Place\n"));
    QCOMPARE(run({QStringLiteral("uncategorize"), QStringLiteral("nosuch")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no tag named 'nosuch'\n"));
    QCOMPARE(run({QStringLiteral("uncategorize"), QStringLiteral("Trip")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("'Trip' is an album")));
    cleanup();
    init();
    seedLibrary(); // fresh library: the dry run leaves Paris in Place
    QCOMPARE(run({QStringLiteral("uncategorize"), QStringLiteral("Paris"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would uncategorize 1 tag\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("Place"));
}
```
(`seedLibrary()` on an existing file would fail on the duplicate smart album, hence the `cleanup(); init();` before the second seed.)

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile errors (`Command::Categorize`, `o.category`, `categoryOf`).

- [ ] **Step 3: Implement**

Follow the Interfaces block. In `parse`, widen the `write`-style handling: `const bool tagWords = write || o.command == Command::Categorize || o.command == Command::Uncategorize;` and use it for `isShort` and the `word` lambda (for the two new commands every bare word is a tag; `--paths` is not in their scope so `pathsGiven` stays false). Validation for them is a separate block after `write`'s. `runHeadless` dispatches to `runCategorize` for both. Add the header-comment synopsis lines in `cli.h`.

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli parseCategoryWords categorizeCommand uncategorizeCommand 2>&1 | grep -E "FAIL|Totals|Actual|Expected"; ctest --test-dir build 2>&1 | grep -E "tests passed|Failed"`
Expected: all PASS; `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Add the categorize and uncategorize commands

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 4: `category create | rename | color | delete`

**Files:**
- Modify: `src/cli.h` (`Command` enum: append `Category`; `Options`: `QString verb; QStringList words; int colorSlot = -1; bool force = false;`; header synopsis)
- Modify: `src/cli.cpp` (`kCommands`; `Scope`; `kOptions`; `parse`; `isHeadless`; `usage`; new `runCategory`; `runHeadless` dispatch)
- Test: `tests/tst_cli.cpp`

**Interfaces:**
- Consumes: Task 3's helpers (`countOf`), the `dry-run` option scope (add `Category_`), `--library` via `WithLibrary`.
- Produces:
  - `enum class Command { …, Uncategorize, Category };` `Scope`: `Category_`; `WithLibrary |= Category_`; `dry-run` scope += `Category_`.
  - Options: `{"color", 0, true, Category_, "slot", "The colour slot for category create (default: spread out)."}`, `{"force", 0, false, Category_, "", "category delete: uncategorize the category's tags and delete it anyway."}`.
  - `parse` for `Category`: bare words → `o.words`; `o.verb = words.first()` must be one of `create`, `rename`, `color`, `delete` (missing/unknown → `category needs one of: create, rename, color, delete`); positional counts after the verb: create 1 (`category create takes a name`), rename 2 (`category rename takes a name and a new name`), color 2 (`category color takes a name and a slot number`), delete 1 (`category delete takes a name`); any name blank after `simplified()` → `a category name must not be blank`; `--color` only with create (`--color needs category create`), its value a non-negative integer parsed into `o.colorSlot` (`--color needs a slot number, 0 or more`); `color`'s slot word likewise into `o.colorSlot` (`category color needs a slot number, 0 or more`); `--force` only with delete (`--force needs category delete`).
  - `int runCategory(const Options&, Database&, QTextStream &out, QTextStream &err)`; names via `Database::sanitizeTagName`; `isReservedTagName` → `omapic: '<as typed>' is reserved`, exit 1; lookups via `categoryIdByName`; `no category named '<as typed>'`, exit 1, where the verb needs an existing one.
    - create: exists → `omapic: a category named '<name>' already exists`, exit 1. Slot: `opts.colorSlot` if ≥ 0 else `int(db.loadCategories().size())` (the same count `ensureCategory` uses). Dry run: `omapic: would create category '<name>' (color slot <n>)`. Real: `insertCategory(name, slot)`; summary `Created category '<name>' (color slot <n>)`.
    - rename: `new` exists with a different id → `omapic: a category named '<new>' already exists`, exit 1 (same id, casing change: allowed). Dry run: `omapic: would rename category '<old>' to '<new>'`. Real: `renameCategory`; summary `Renamed category '<old>' to '<new>'`. Names in messages are the stored/sanitised forms.
    - color: dry run `omapic: would set category '<name>' to color slot <n>`; real `setCategoryColor`; summary `Set category '<name>' to color slot <n>`.
    - delete: `tagCount` from `loadCategories()`; `tagCount > 0 && !opts.force` → `omapic: category '<name>' holds <N tag(s)>; pass --force to uncategorize them and delete it`, exit 1. Dry run: `omapic: would delete category '<name>'` or `omapic: would delete category '<name>'; <N tag(s)> would be uncategorized`. Real: `deleteCategory`; summary `Deleted category '<name>'` or `Deleted category '<name>'; <N tag(s)> are now uncategorized`.
  - `isHeadless` true. `usage`: `Usage: omapic category [options] create <name> | rename <name> <new-name> | color <name> <slot> | delete <name>`; overview line; description ending with the rescan sentence.

- [ ] **Step 1: Write the failing tests**

New slots `parseCategoryCommand`, `categoryCreate`, `categoryRename`, `categoryColor`, `categoryDelete`. Add a probe `int colorSlotOf(const QString &category)` (-1 when none) beside `categoryOf`, reading `loadCategories()`.

```cpp
void TestCli::parseCategoryCommand()
{
    using cli::parse;
    cli::Options o = parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Events"), QStringLiteral("--color"), QStringLiteral("2")});
    QCOMPARE(o.command, cli::Command::Category);
    QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
    QCOMPARE(o.verb, QStringLiteral("create"));
    QCOMPARE(o.words, QStringList({QStringLiteral("Events")}));
    QCOMPARE(o.colorSlot, 2);
    o = parse({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("People"), QStringLiteral("Family"), QStringLiteral("--dry-run")});
    QVERIFY(o.error.isEmpty() && o.dryRun && o.verb == QStringLiteral("rename"));
    QCOMPARE(o.words, QStringList({QStringLiteral("People"), QStringLiteral("Family")}));
    o = parse({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("Places"), QStringLiteral("3")});
    QVERIFY(o.error.isEmpty() && o.colorSlot == 3);
    o = parse({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Events"), QStringLiteral("--force")});
    QVERIFY(o.error.isEmpty() && o.force);
    QCOMPARE(parse({QStringLiteral("category")}).error, QStringLiteral("category needs one of: create, rename, color, delete"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("drop"), QStringLiteral("x")}).error, QStringLiteral("category needs one of: create, rename, color, delete"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("create")}).error, QStringLiteral("category create takes a name"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("a"), QStringLiteral("b")}).error, QStringLiteral("category create takes a name"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("a")}).error, QStringLiteral("category rename takes a name and a new name"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("a")}).error, QStringLiteral("category color takes a name and a slot number"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("a"), QStringLiteral("blue")}).error, QStringLiteral("category color needs a slot number, 0 or more"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("a"), QStringLiteral("-1")}).error, QStringLiteral("category color needs a slot number, 0 or more"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("delete")}).error, QStringLiteral("category delete takes a name"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral(" ")}).error, QStringLiteral("a category name must not be blank"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("a"), QStringLiteral("--color"), QStringLiteral("x")}).error, QStringLiteral("--color needs a slot number, 0 or more"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("--color"), QStringLiteral("1")}).error, QStringLiteral("--color needs category create"));
    QCOMPARE(parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("a"), QStringLiteral("--force")}).error, QStringLiteral("--force needs category delete"));
    QVERIFY(parse({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("a"), QStringLiteral("--no-create")}).error.startsWith(QStringLiteral("Unknown option")));
    QVERIFY(cli::isHeadless(cli::Command::Category));
    QString out;
    QCOMPARE(runRaw({QStringLiteral("category"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic category [options] create <name> | rename <name> <new-name> | color <name> <slot> | delete <name>")));
    QVERIFY(out.contains(QStringLiteral("next rescan or restart")));
    QVERIFY(cli::usage().contains(QStringLiteral("omapic category")));
}

void TestCli::categoryCreate()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Events")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Created category 'Events' (color slot 1)\n")); // one user category existed
    QCOMPARE(colorSlotOf(QStringLiteral("Events")), 1);
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Trips"), QStringLiteral("--color"), QStringLiteral("5")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Created category 'Trips' (color slot 5)\n"));
    QCOMPARE(colorSlotOf(QStringLiteral("Trips")), 5);
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("events")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: a category named 'events' already exists\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("_system:Albums")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: '_system:Albums' is reserved\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Later"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QVERIFY(out.isEmpty());
    QCOMPARE(err, QStringLiteral("omapic: would create category 'Later' (color slot 3)\n"));
    QCOMPARE(colorSlotOf(QStringLiteral("Later")), -1);
}

void TestCli::categoryRename()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("Place"), QStringLiteral("Where")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Renamed category 'Place' to 'Where'\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("Where")); // tags follow
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("where"), QStringLiteral("WHERE")}, &out, &err), cli::kExitMatches); // casing only
    QCOMPARE(out, QStringLiteral("Renamed category 'Where' to 'WHERE'\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Other")}, &out, &err), cli::kExitMatches);
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("WHERE"), QStringLiteral("other")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: a category named 'other' already exists\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("nosuch"), QStringLiteral("x")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no category named 'nosuch'\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("WHERE"), QStringLiteral("Place"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would rename category 'WHERE' to 'Place'\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("WHERE"));
}

void TestCli::categoryColor()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("Place"), QStringLiteral("4")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Set category 'Place' to color slot 4\n"));
    QCOMPARE(colorSlotOf(QStringLiteral("Place")), 4);
    QCOMPARE(run({QStringLiteral("categories"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Place\t1\t4\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("nosuch"), QStringLiteral("1")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no category named 'nosuch'\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("color"), QStringLiteral("Place"), QStringLiteral("0"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would set category 'Place' to color slot 0\n"));
    QCOMPARE(colorSlotOf(QStringLiteral("Place")), 4);
}

void TestCli::categoryDelete()
{
    seedLibrary();
    QString out, err;
    // Populated: refused without --force, with the count.
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Place")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: category 'Place' holds 1 tag; pass --force to uncategorize them and delete it\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("Place"));
    // Dry run with --force says what would happen.
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Place"), QStringLiteral("--force"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would delete category 'Place'; 1 tag would be uncategorized\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QStringLiteral("Place"));
    // A smart album naming the category keeps working after the delete.
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("smart_cat")));
        QVERIFY(db.createSmartAlbum(QStringLiteral("Placey"), oql::Node::category(m_place, QStringLiteral("Place"))) > 0);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("smart_cat"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Place"), QStringLiteral("--force")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Deleted category 'Place'; 1 tag is now uncategorized\n"));
    QCOMPARE(categoryOf(QStringLiteral("Paris")), QString());
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitNoMatches);
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("album:Placey")}, &out, &err), cli::kExitMatches);
    // Empty: deletes without ceremony.
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("Empty")}, &out, &err), cli::kExitMatches);
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Empty")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Deleted category 'Empty'\n"));
    QCOMPARE(run({QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("Empty")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(err, QStringLiteral("omapic: no category named 'Empty'\n"));
}
```
(`#include "oql.h"` in the test if not present.) Plural forms in the delete messages: `holds 1 tag` / `holds 3 tags`, `1 tag would be` / `3 tags would be`, `1 tag is now` / `3 tags are now`.

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -3`
Expected: compile errors (`Command::Category`, `o.verb`, `colorSlotOf`).

- [ ] **Step 3: Implement**

Follow the Interfaces block. In `parse`, the `Category` command collects bare words into `o.words` (a third branch of the `word` lambda), counts among the commands where short options are recognised anywhere (so `-1` as a slot reaches the positional path and is then rejected as not a slot number), and validates in its own block; `--color` and the `color` verb's slot parse with `toInt(&ok)` and `ok && n >= 0`. `runHeadless` dispatches to `runCategory`. Add the synopsis line to `cli.h`.

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli parseCategoryCommand categoryCreate categoryRename categoryColor categoryDelete 2>&1 | grep -E "FAIL|Totals|Actual|Expected"; ctest --test-dir build 2>&1 | grep -E "tests passed|Failed"`
Expected: all PASS; `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/cli.h src/cli.cpp tests/tst_cli.cpp
git commit -m "Add the category command with create, rename, color and delete

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 5: Shell completion

**Files:**
- Modify: `src/clicompletion.cpp` (`kSubcommands`; helpers; zsh `kZsh`/`zshScript`; bash `kBash`/`bashScript`; fish `kFish`/`fishScript`)
- Test: `tests/tst_cli.cpp` (`completionCommand`; new `completionBashCategoryWords`)

**Interfaces:**
- Consumes: Tasks 3–4's `Command` values and `optionsFor()` (which now yields `category`, `no-create`, `color`, `force`).
- Produces: `kSubcommands` rows `{Command::Categorize, "categorize", "Put tags in a category"}`, `{Command::Uncategorize, "uncategorize", "Take tags out of their category"}`, `{Command::Category, "category", "Create, rename, recolour or delete a category"}`. Helpers `bool takesCategoryName(const OptionInfo&)` (`o.name == "category"`), `bool isTagWords(Command)` (`Categorize`/`Uncategorize`).
  - `categorize`/`uncategorize` bare words: tag names (`_omapic_names tags` / `_omapic_names tags ''` / `__omapic_names tags`), with no `--paths` check.
  - `--category` value: category names (`_omapic_names categories` / `_omapic_names categories ''` / `__omapic_names categories`).
  - `category`: first bare word → the four verbs; second word after `rename`, `color` or `delete` → category names; anything else nothing. zsh: a `_omapic_category_word` function reading `${words[2]}` after the shift; bash: `_omapic_category_word` reading `COMP_WORDS[2]` and `COMP_CWORD`; fish: conditions `__omapic_category_verb` (exactly `category` typed so far) and `__omapic_category_name` (verb is rename/color/delete and no name yet).

- [ ] **Step 1: Write the failing tests**

Extend `completionCommand`'s word list with `QStringLiteral("categorize"), QStringLiteral("uncategorize"), QStringLiteral("category"), QStringLiteral("no-create"), QStringLiteral("force"), QStringLiteral("color")` and add after the fish assertions:
```cpp
    QVERIFY(zsh.contains(QStringLiteral("_omapic_category_word")));
    QVERIFY(zsh.contains(QStringLiteral("'--category=[")));
    QVERIFY(fish.contains(QStringLiteral("-l category -x -a '(__omapic_names categories)'")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_category_verb")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_category_name")));
```
New slot `completionBashCategoryWords`:
```cpp
void TestCli::completionBashCategoryWords()
{
    QString why;
    const QString file = bashCompletionFile(&why);
    if (file.isEmpty())
        QSKIP(qPrintable(why));
    seedLibrary();
    auto complete = [&](const QStringList &words) { return completeBash(file, words); };
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("categ")}).contains(QStringLiteral("categorize")));
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("categ")}).contains(QStringLiteral("category")));
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("categorize"), QStringLiteral("sun")}), QStringList{QStringLiteral("sunset")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("uncategorize"), QStringLiteral("beach"), QStringLiteral("peo")}), QStringList{QStringLiteral("people")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("categorize"), QStringLiteral("x"), QStringLiteral("--category"), QStringLiteral("Pl")}), QStringList{QStringLiteral("Place")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("categorize"), QStringLiteral("x"), QStringLiteral("--category"), QStringLiteral("="), QStringLiteral("Pl")}), QStringList{QStringLiteral("Place")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("")}), QStringList({QStringLiteral("create"), QStringLiteral("rename"), QStringLiteral("color"), QStringLiteral("delete")}));
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("re")}), QStringList{QStringLiteral("rename")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("Pl")}), QStringList{QStringLiteral("Place")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("delete"), QStringLiteral("")}), QStringList{QStringLiteral("Place")});
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("create"), QStringLiteral("")}).isEmpty());
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("rename"), QStringLiteral("Place"), QStringLiteral("")}).isEmpty());
    const QStringList opts = complete({QStringLiteral("omapic"), QStringLiteral("category"), QStringLiteral("--")});
    QVERIFY(opts.contains(QStringLiteral("--force")) && opts.contains(QStringLiteral("--color")) && opts.contains(QStringLiteral("--dry-run")));
    QVERIFY(!opts.contains(QStringLiteral("--paths")));
    const QStringList copts = complete({QStringLiteral("omapic"), QStringLiteral("categorize"), QStringLiteral("--")});
    QVERIFY(copts.contains(QStringLiteral("--category")) && copts.contains(QStringLiteral("--no-create")));
    QVERIFY(!copts.contains(QStringLiteral("--paths")));
}
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmake --build build 2>&1 | tail -1 && build/tests/tst_cli completionCommand completionBashCategoryWords 2>&1 | grep -E "FAIL|Totals"`
Expected: both FAIL (or the bash one QSKIPs without the binary; then run via ctest).

- [ ] **Step 3: Implement**

Per the Interfaces block. zsh positional specs: `'*: :_omapic_tag_names'` for the two tag-word commands (add `_omapic_tag_names() { _omapic_names tags; }` if not present), `'*: :_omapic_category_word'` for `category`; `--category=` action `_omapic_names categories` via a `_omapic_category_names` wrapper. bash: `@VALUES@` entry `categorize:--category) _omapic_names categories ''; return ;;`; final `case $sub in` adds `categorize|uncategorize) _omapic_names tags '' ;;` and `category) _omapic_category_word ;;`. fish: `-l category -x -a '(__omapic_names categories)'`; `complete -c omapic -n '__omapic_sub categorize; or __omapic_sub uncategorize' -f -a '(__omapic_names tags)'` (adjust to the file's condition style); `complete -c omapic -n __omapic_category_verb -f -a 'create rename color delete'`; `complete -c omapic -n __omapic_category_name -f -a '(__omapic_names categories)'`; `category` keeps a `-f` line (it takes no files).

- [ ] **Step 4: Run the tests, then the suite**

Run: `cmake --build build 2>&1 | tail -1 && ctest --test-dir build 2>&1 | grep -E "tests passed|Failed"`
Expected: `100% tests passed`.

- [ ] **Step 5: Commit**

```bash
git add src/clicompletion.cpp tests/tst_cli.cpp
git commit -m "Complete the category commands in every shell

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```

---

### Task 6: README

**Files:**
- Modify: `README.md` (example block ~line 141; `### Writing tags` ~line 220; completion paragraph ~line 249)

- [ ] **Step 1: Write the documentation**

Example block, after the `omapic query 'is:untagged' | omapic tag triage --paths -` line:
```sh
omapic tag vacation --paths IMG_0012.jpg --no-create # refuse to create a tag that does not exist
omapic categorize Alice Bob --category People       # put tags in a category (created if missing)
omapic uncategorize beach                           # take tags out of their category
omapic category create Events --color 2             # manage categories: create, rename, color, delete
omapic category delete Events --force               # a populated category needs --force
```
Rename `### Writing tags` to `### Writing tags and categories`. After its second paragraph, add:

```markdown
`--no-create` makes `tag` (and `categorize`) refuse a name that does not
exist yet, so a typo in a script can never leave a stray tag behind. Every
write command takes `--dry-run`: the photo paths still go to stdout for
`tag` and `untag`, and stderr says what would be created (`would create tag
'beech'`) and what would change (`would tag 2 photos with 'vacation',
'beech'`), with the real run's exit codes for bad input.

`omapic categorize <tag>... --category <name>` puts tags in a category,
creating the category and any missing tag unless `--no-create`; a tag in
another category moves. `omapic uncategorize <tag>...` clears their
category. `omapic category create|rename|color|delete` manages the
categories themselves: `create <name> [--color <slot>]`, `rename <name>
<new-name>`, `color <name> <slot>`, and `delete <name>`, which refuses a
category that still holds tags unless `--force` uncategorises them first.
Colours are palette slots (the actual colour comes from the active Omarchy
theme); `omapic categories --tsv`, `--json` and `--jsonl` show each
category's slot. Album names and the internal namespaces are refused
everywhere. A tag or category created from the terminal but not yet used
may not appear in the gallery's lists until it is applied to a photo; the
CLI's own `tags` and `categories` lists show everything.
```
Completion paragraph: after "tag names on `tag` and `untag` until `--paths` and files after it,", add "tag names on `categorize` and `uncategorize`, category names after `--category` and after `category rename|color|delete`,".

- [ ] **Step 2: Check**

Run: `grep -n "Writing tags and categories\|omapic categorize\|omapic category " README.md`
Expected: the heading, and each example line once.

- [ ] **Step 3: Commit**

```bash
git add README.md
git commit -m "Document the category commands and --no-create

Co-Authored-By: Claude Fable 5.1 <noreply@anthropic.com>"
```
