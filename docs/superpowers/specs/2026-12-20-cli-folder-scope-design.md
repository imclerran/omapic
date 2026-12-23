# CLI folder scoping: `--folder` and `omapic folders`

**Date:** 2026-12-20 (revised 2026-12-22)
**Status:** draft, awaiting approval

## Intent

Let the command line restrict a query to one or more of the library's root
folders (the folders registered in Settings → Library), or to any directory
under one, so `omapic query --folder ~/Pictures/Trips beach` lists only the
beach photos under Trips. The chosen folders are searched whether or not
they are enabled in the gallery: `--folder` is "enable just these for this
command", the targeted alternative to `--include-disabled`, which enables
every disabled root at once. Make the folder paths discoverable and
completable in the shell, the way tag, album and category names already are.

### Why

The gallery is organised around a handful of root folders (phone dumps, a
camera archive, a shared drive…), and a script or a one-off search often
wants just one of them. Today the CLI can only see the whole flat view, and
filtering afterwards by path prefix loses `--count`, `--sort`, `view` and
`slideshow`.

## Goals

- Every subcommand that reads photos (`query`, `view`, `slideshow`) and every
  name list whose counts depend on scope (`tags`, `albums`, `categories`)
  accepts `--folder <path>`, repeatable; several union.
- A new headless subcommand, `omapic folders`, lists the registered roots in
  the same output shapes the other name lists have, so completion scripts and
  users can see what is available.
- Shell completion offers the registered roots for `--folder`'s value, and
  directory completion for subfolders under them, in zsh, bash and fish.
- Membership follows the app's own path-prefix rule.
- Naming a folder with `--folder` searches it even when it is disabled in
  the gallery. The user's framing: the gallery's enabled set is for
  browsing; a command that names its folders has already said what it
  wants, and shouldn't need the user to flip switches in the app first, or
  to enable *every* disabled root with `--include-disabled`.

## Non-goals

- No `folder:` OQL predicate. Explicitly rejected: a saved smart album or
  an in-app query that reaches around the enable/disable switch would
  undermine the switch. A command-line flag given per invocation is a
  deliberate, visible choice and doesn't persist, so it is fine.
- No change to the app or to what smart albums can express.
- No folder scoping for `predicates` or `completion` (they read no photos).
- No write operations; those are a later, separate piece.

## Anti-goals

- `--folder` must never widen the result beyond the named folders: a photo
  outside every named folder is never listed, whatever its root's enabled
  state and whatever other flags are given.
- A folder that the library doesn't know is an error, never a silent empty
  result. Same stance as unknown tag names.

## Constraints

- The CLI is read-only and depends only on its arguments, environment and the
  library (see the header comment in `src/cli.h`). `--folder` is resolved
  against the library's `folders` table, not the file system's opinion of
  what exists.
- Root paths are stored as the app's folder picker gave them
  (`QUrl::toLocalFile()`): absolute and not canonicalised, and in practice
  without a trailing slash, though nothing enforces that
  (`Library::importDirectory` → `LibraryWorker::importDirectory` →
  `Database::insertFolder(root)`).
- Membership in the app is a path-prefix test: `p.path = f.path OR
  substr(p.path, 1, length(f.path)+1) = f.path || '/'` (`Database::activeClause`;
  `activeTags`' folderScope uses the `substr` half alone). The CLI uses the
  `activeClause` form.
- Duplicate collapsing (`Photo::isDuplicate`) is computed in
  `Database::loadPhotos` over whatever set the query returns, in `added_at, id`
  order: the first copy seen for a hash is the representative.
- `omapic folders` must win over a file literally named `folders`, like every
  other subcommand (`omapic ./folders` opens the file).
- The AUR package regenerates the completion scripts from the built binary,
  so no packaging change is needed beyond the scripts themselves.

## Approaches considered

**A. A scope flag, `--folder <path>`, repeatable** (chosen). Sits beside
`--all-copies` and `--include-disabled`; applies to the query commands and the
name lists. A new `omapic folders` subcommand feeds completion. Cheapest, no
parser change, and the shape the user asked for.

**B. An OQL predicate, `folder:<path>`.** Composable inside queries and
usable from smart albums and the app's query builder. Rejected by the user:
it would circumvent enabling and disabling folders in the app. It also would
not help the name lists, which take no query.

**C. Both, flag first.** Moot once B is rejected.

## Design

### `--folder <path>` (repeatable)

Accepted by `query`, `view`, `slideshow`, `tags`, `albums`, `categories`
(option scope `WithQuery | Names`, like `--include-disabled`). May be given
any number of times; the scopes union. A usage error on any other subcommand,
like every option outside its scope.

**Normalising the value.** The shell expands `~`. The CLI makes the path
absolute against the current directory, runs it through `QDir::cleanPath`,
and drops a trailing slash. It then matches against the registered roots
(each root also cleaned of a trailing slash for the comparison):

1. The cleaned path equals a root, or lies under one (prefix rule above) →
   accepted; the *stored* root form is what gets bound in SQL.
2. Otherwise both sides are compared canonically: the value's
   `QFileInfo::canonicalFilePath` against each root's canonical path (roots
   that no longer exist on disk have none and are skipped here). A match
   means the value lies under that root; the SQL scope value is the stored
   root path with the value's relative remainder appended, so photo paths
   (stored under the root's spelling) still match. This covers a user typing
   the real path of a root registered through a symlink, and the reverse.
3. Otherwise: usage error, exit 2:
   `omapic: --folder: '<path>' is not a library folder or under one`, followed
   by `  did you mean: <root>, <root>` when one or more roots share the
   leading path components or are close by the same fuzzy match the OQL
   parser uses for names (reuse `oql`'s suggestion helper if it fits a path;
   otherwise a longest-common-prefix ranking over roots — builder's call).

A folder is matched against *all* roots, enabled or not, and once matched
its photos are in scope regardless of the root's enabled state.

**Applying the scope.** `Database::loadPhotos` gains a second parameter,
`const QStringList &folderScope = {}`: when non-empty, the SQL's WHERE clause
becomes `(<prefix test for folder 1> OR <prefix test for folder 2> …)` *in
place of* the active clause, with the folders bound as parameters, so the
root's enabled flag plays no part. (`activeOnly` is ignored when a folder
scope is given.) Because the
duplicate pass runs over the rows the query returns, duplicate collapsing is
computed *within the scope*: a photo whose only other copy lies outside the
chosen folders is still listed once, as its in-scope representative.
**Decision:** this is intended. The alternative (global collapsing, then a
path filter) would make `omapic query --folder B beach` silently omit B's
only beach photo because an identical copy was imported earlier under A,
which a user asking about B has no way to understand. The visible
consequence is that per-folder `--count`s summed over several roots can
exceed the unscoped count when content is duplicated across roots; the
README says so in a clause. Both CLI call sites (`resolveQuery` and
`scopedPhotos` in `src/cli.cpp`) pass the resolved folders. Everything
downstream (missing-file skip, sort, output, counts, view/slideshow
playlists) is unchanged.

**Plain name lists.** Today `tags`/`albums`/`categories` without a counting
output print the whole vocabulary without walking photos, and the scope
flags are no-ops there. With one or more `--folder`s given, the plain list
is restricted to names carried by at least one in-scope photo (the list
walks `scopedPhotos` as the counting forms do), since `omapic tags --folder
~/Trips` printing every tag in the library would read as broken. Exit 1 when
nothing is left. Without `--folder`, plain output is unchanged.

**Enabled/disabled.** With `--folder`, the named folders are searched
whether their roots are enabled or not; nothing is printed about it.
`--include-disabled` together with `--folder` is accepted and has no further
effect (the scope is already exactly the named folders); the help text for
`--include-disabled` says so in a clause. Without `--folder`, behaviour is
unchanged.

**Orphans.** Photos under no registered root cannot be reached with
`--folder` (their folder isn't a library folder and the value is rejected).
That's intended; `--folder` is about library folders.

**`--explain`.** Unchanged output; the folder scope is not part of the query
reading. (`--explain` never evaluates photos.)

**JSON output.** Unchanged fields.

### `omapic folders`

A headless name-list subcommand, `Command::Folders`, listing every registered
root, enabled or disabled, in `ORDER BY path` as `Database::loadFolders`
returns them. Output shapes mirror the other lists:

| Flag | Output |
|---|---|
| (none) | one absolute path per line |
| `--counts` | path, tab, number of photos |
| `--tsv` | path, count, then `enabled` or `disabled` (the completion scripts' form) |
| `--json` / `--jsonl` | `{path, count, enabled}` with `enabled` a boolean |

**Counts** are `FolderInfo::count` as `loadFolders` computes them: every photo
row at or under the folder, regardless of enabled state, duplicates or
presence on disk. This is the number Settings → Library shows next to each
folder; the README gains a sentence saying so. `folders` therefore does *not*
take `--all-copies`, `--include-disabled` or `--folder` (usage error). It
takes `--library`.

Exit codes: 0 when at least one folder is listed, 1 when the library has no
folders, 3 if the library can't be opened. (Matches `tags` & co.)

### Shell completion

`src/clicompletion.cpp` already generates per-shell scripts from
`optionsFor()` and fetches names live. Changes:

- `folders` joins the subcommand list in all three shells, the
  `isSubcommand`/`commandFor` tables, and `isHeadless()` in `cli.cpp`
  (`main.cpp` dispatches on `isHeadless`; without it `omapic folders` would
  start a GUI application).
- A new value class for options: today `takesPath()` sends `--library` to
  file completion. Add `takesFolder()` for `--folder`, completed as the union
  of (a) the registered roots from `omapic folders --tsv` (passing along a
  `--library` already on the line, as `_omapic_names` does today) and (b)
  ordinary directory completion, so subfolders can be typed. zsh shows the
  count and `disabled` beside each root, as it does for tags; fish shows the
  count. Paths with spaces are inserted quoted, via the same quoting path the
  name completers use.
- Because `--folder` is repeatable, nothing in the scripts should stop
  offering it once it has been used (check that the generated option lists
  don't exclude already-present options; if they do, exempt `folder`).
- The name fetches (`omapic tags --tsv …` and friends behind
  `_omapic_names`) pass along every `--folder` already on the line, as they
  pass `--library` today, so `omapic query --folder ~/Trips <TAB>` offers
  only tags that occur under Trips. The `--tsv` form already walks photos
  for its counts, so this costs nothing extra.
- The completion tests (`completionZsh`, `completionBash*`, `completionFish`
  in `tests/tst_cli.cpp`) gain a case each that `--folder <TAB>` offers the
  seeded roots and that the scripts still pass their syntax checks.

### Documentation

- `README.md` Command line section: an example line
  (`omapic query --folder ~/Pictures/Trips beach   # only under that folder`),
  `folders` in the name-list sentence and table-ish prose, the resolution
  rule in a sentence (a root or any directory under one; several union;
  a named folder is searched even when disabled in the gallery, as the
  targeted form of `--include-disabled`), that duplicates
  collapse within the chosen folders, and `folders`' count semantics (the
  Settings → Library number).
- The header comment in `src/cli.h` (usage synopsis and the list of
  subcommands).
- `omapic --help` / `omapic folders --help` via the existing `usage()` and
  `kOptions` help strings.

### Tests (Qt Test, `tests/tst_cli.cpp`, seeded temp library)

- Parse: `--folder` repeatable; rejected on `predicates`, `completion`,
  `folders`; `--folder` without a value is a usage error.
- Resolution: a root; a subfolder; relative path from cwd; trailing slash;
  a symlinked path to a root, and the real path of a root registered via a
  symlink (both resolve, and the listed photo paths are the stored
  spellings); a path outside every root → exit 2 with the message and a
  suggestion; two `--folder`s union; the same folder twice is harmless.
- Scope interaction: `--folder` naming a disabled root lists its photos,
  with nothing on stderr; `--folder` naming an enabled root never lists a
  photo under a different, disabled root, with or without
  `--include-disabled`. Duplicate pair split across two roots: scoping to
  the second root lists its copy (within-scope collapsing); `--all-copies`
  unaffected.
- Name lists: `tags --counts --folder X` counts only in-scope photos;
  plain `tags --folder X` lists only tags with an in-scope photo and exits 1
  when there are none; plain `tags` without `--folder` is unchanged.
- `view`/`slideshow` resolve through the same path (one test on
  `resolveMedia`).
- `folders`: plain, `--counts`, `--tsv`, `--json`, `--jsonl` shapes; disabled
  root flagged; empty library exits 1; `omapic ./folders` is a file argument.
- Completion: per shell, `--folder <TAB>` offers seeded roots (quoted when
  they contain spaces); a tag fetch with `--folder` on the line passes it
  through; syntax checks still pass.

## Left to the builder

- Exact wording of help strings and the README sentences, in the README's
  existing voice.
- Whether the suggestion for an unknown folder reuses the OQL suggestion
  helper or a simple longest-common-prefix ranking.
- Where in `parse()` the repeatable value accumulates (`QStringList folders`
  on `Options`), and whether resolution against the library happens in
  `runHeadless`/`resolveMedia` after the library opens (it must: `parse()`
  never touches the library).
- Internal naming and the order of the zsh `_alternative` groups.
