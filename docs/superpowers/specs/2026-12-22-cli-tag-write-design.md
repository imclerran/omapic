# CLI write commands: `tag` and `untag`

**Date:** 2026-12-22
**Status:** approved 2026-12-23

## Intent

Let a user add a tag to, or remove a tag from, photos in their Omapic library
from the shell. This is the first write operation in a CLI that has so far been
read-only, and it sets the pattern later write commands follow.

The user's stated want: "add some write functions to the CLI, such as the
ability to tag a photo", one step at a time, after the read-side folder scoping
(merged as PR #103). The CLI already answers "which photos" well (`query` with
OQL, `--folder`, `-0`); this step lets that answer feed a write, and lets a
script or classifier that produces paths tag them without opening the gallery.

## Goals

- `omapic tag <tag>… --paths <photo>…` and `omapic untag <tag>… --paths
  <photo>…` apply or remove one or more tags on a set of photos chosen by path
  (arguments or stdin) or by OQL query (`--query`). Every given tag is applied
  to every selected photo.
- A CLI tag write is indistinguishable, in the database, from the same tag
  applied in the gallery: it links every copy of the content, archives the tag
  against the content hash, and applies tag rules (implications), exactly as
  the app does. The app and the CLI run the same code for this.
- All-or-nothing: a write either applies to every selected photo or to none.
  Bad input (an unknown path, an unknown tag) is reported before anything is
  written.
- `--dry-run` shows what would be written without writing.
- Shell completion covers the new commands: tag names, file paths, `--query`
  values and `--folder` values.

## Non-goals

- Telling a running gallery about the change. The user accepts that the
  gallery shows CLI changes after its next rescan or restart. The command's
  help and the README say so.
- XMP sidecars. The CLI does not queue or write sidecar files. (The app's
  sidecar queue is fed from its UI layer, which the CLI does not go through.)
- Other write operations: favourites, albums, categories, aliases,
  implications, import, rescan, delete. Later steps. In particular, albums and
  favourites get their own commands (user's decision): `tag`/`untag` never
  touch an album.
- Upgrading an old library. The CLI never migrates the schema; the app does.
- Renaming or deleting tags.

## Anti-goals

- A CLI write that leaves the library in a state the app never produces (for
  example a `photo_tags` row with no `content_tags` archive row, or a tag on
  one copy of a photo but not its duplicate).
- Silently reading stdin when the user named tags but no photos and the
  terminal just sits there.
- A command line where the reader cannot tell which words are tags and which
  are photos. Bare words before `--paths` are tags; everything after it is a
  photo. A forgotten `--paths` fails safe: the stray filename is read as a
  tag and the command stops for want of photos before creating anything.
- A loose query tagging the whole library with no way to have seen it coming.
  `--dry-run` exists for this, and `--query` is an explicit flag rather than
  the default meaning of a bare word.

## Constraints

- Qt 6.5+ / C++17, CMake + Ninja; tests are Qt Test suites run with
  `ctest --test-dir build`. Only `bash` is installed, so zsh and fish
  completion scripts can be generated and read but not executed locally.
- The library is SQLite at `~/.local/share/omapic/library.db`, in WAL mode
  with `busy_timeout = 5000` set by the app. A second process may write while
  the gallery is open; SQLite serialises them. A write that cannot get the lock
  within the timeout fails rather than waits forever.
- The CLI currently opens the library read-only (`PRAGMA query_only = 1`) and
  refuses a schema older or newer than its own. The write path keeps both
  refusals.
- Existing exit codes: 0 success (matches), 1 nothing matched, 2 usage,
  3 library could not be opened.
- Existing option parser: `kOptions` table with per-command scope bits; long
  options with optional single-letter aliases; `--` ends options; `-0` already
  means NUL-separated output for `query`.
- Tag-name semantics live in `Database::ensureTag`: names are sanitised
  (`|` → `/`, straight quotes → curly, whitespace simplified), an alias resolves
  to its canonical tag, and the reserved `_auto:` namespace is refused. Tag
  names compare case-insensitively. Albums (including Favorites) are tags
  stored under an internal `_album:` prefix in a hidden system category, so an
  album and a user tag may share a display name; `ensureTag("Favorites")`
  would create a plain user tag, not touch the album. The internal `_album:`
  and `_system:` prefixes are not refused by `ensureTag` today (only `_auto:`
  is).

## Approaches considered

How the user names the photos to write to:

- **A. Paths only** (arguments or stdin). Composes with `query`, which already
  scopes and filters. Smallest and safest. Cost: the bulk case is two commands
  in a pipe, and the CLI must resolve paths itself.
- **B. Query only** (`--query <oql>`). One command, natural dry-run. Cost: a
  loose query is a large accident; tagging one file by name means wrapping it
  in OQL.
- **C. Both.** Paths (arguments or stdin) or `--query`. Most flexible; about
  twice the parsing and tests of A. The paths were first positional, then
  moved behind a `--paths` separator so that several tags can be bare words
  without a reader having to know which words are which.

**Chosen: C**, at the user's request. A was my recommendation for a first step;
C was preferred for not having to leave the command to do the common bulk
case. The two selection modes are mutually exclusive in one invocation, which
keeps each mode's behaviour simple.

Where the shared write logic lives:

- Duplicate the four-call loop from `Library`/`LibraryWorker` into the CLI.
  Rejected: three copies of an invariant.
- Have the CLI drive a `LibraryWorker`. Rejected: it is a QObject with
  progress signals and thread affinity the CLI does not want.
- **Chosen:** move the per-photo work into `Database` and have `Library`,
  `LibraryWorker` and the CLI call it.

## Design

### Command line

```
omapic tag   <tag>… --paths <path>… | - [-0] [--dry-run] [--library <path>]
omapic tag   <tag>… --query <oql> [--folder <path>]… [--include-disabled] [--strict] [--dry-run] [--library <path>]
omapic untag <tag>… (same forms)
```

```
omapic tag vacation --paths IMG_0012.jpg IMG_0013.jpg
omapic tag vacation 'summer trip' --paths IMG_0012.jpg
omapic tag vacation --query 'camera:x100 taken:2024' --folder ~/Pictures
omapic query 'camera:x100' | grep 2024-07 | omapic tag july --paths -
omapic untag vacation --paths IMG_0012.jpg
```

- **Tags.** Every bare word before `--paths` is a tag name; at least one is
  required (`omapic: tag needs at least one tag name`, exit 2), and a name
  that is blank after whitespace is simplified is an error
  (`omapic: a tag name must not be blank`, exit 2). A multi-word name is
  quoted for the shell, as any argument with a space is. A name beginning
  with a single dash that is not one of the command's options (`-draft`) is
  a tag, as the parser already treats such words for `query`; a name
  beginning with `--` is not reachable from the command line. The same tag
  given twice (after sanitising and alias resolution) counts once.
- **Path selection.** `--paths` is the separator: the word after it and every
  bare word after that are photo paths (options are still recognised among
  them; `--paths=<path>` is accepted). A lone `-` among them reads paths from
  stdin, one per line; with `-0`, NUL-separated (so
  `omapic query -0 … | omapic tag <tag> --paths - -0` works; plain `query`
  output pipes into plain `-`). `-0` without `-` is a usage error
  (`omapic: -0 needs --paths -`). Paths may be relative; they are resolved
  against the current directory. A path that begins with a dash goes after
  `--`, which ends option parsing (every later word joins whichever side,
  tags or paths, is current), or is written `./-x.jpg`.
- **Query selection.** `--query <oql>` selects photos exactly as
  `omapic query <oql>` would with the same `--folder`, `--include-disabled`
  and `--strict` options: same parsing, same scope resolution, same error
  messages and exit codes for a bad query or a bad folder. Duplicate copies
  are not relevant to selection: the write reaches every copy regardless, so
  `--all-copies` is not accepted here.
- **Exclusivity.** Giving both paths (or `-`) and `--query` is a usage error
  (exit 2). Giving neither is a usage error (exit 2): the command never reads
  stdin implicitly. `--folder`, `--include-disabled` and `--strict` without
  `--query` are usage errors (exit 2).
- **`--dry-run`** prints the stored path of each photo that would be affected,
  one per line, writes nothing, and exits 0 if there was at least one, else 1.
  It still validates everything (paths, tag name) exactly as a real run would,
  so its exit codes for bad input match the real run's.
- **`--library`** works as for every other library command.

The description in both commands' help text ends with: "The gallery shows the
change after its next rescan or restart."

### Resolving paths to photos

Each given path must resolve to exactly one photo row, by the same two-stage
match `--folder` uses: first a string match against the stored path, then
canonical-path equality (resolving symlinks on both the given path and stored
paths) so a path typed through a symlink still finds its photo. A photo under a
disabled folder is still found: an explicit path is explicit intent.

A path that is a directory is an error that points at the alternative:
`omapic: <path> is a directory; use --query with --folder to select photos
under it`. A path that resolves to no photo is an error:
`omapic: <path> is not in the library`. Every bad path is reported (one line
each, path as typed), then the command exits 1 with nothing written. Duplicate
mentions of the same photo collapse to one.

An empty selection from stdin (nothing read) is reported as
`omapic: no paths given` and exits 1.

### Resolving the tag names

Every tag name is checked before anything is written; one bad name fails the
whole command (first bad name reported, or all of them, builder's choice),
exit 1, nothing written.

- `tag`: each name goes through `Database::ensureTag`, so it is sanitised,
  aliases resolve, and a missing tag is created, as in the app. A name in
  the `_auto:` namespace is refused like the other internal prefixes (below):
  `omapic: '<name>' is reserved`, exit 1. On `--dry-run`
  no tag is created; names are checked for the reserved namespaces and album
  collisions only. The summary line uses each name as it ended up in the
  library (sanitised, or the alias target's name). Because a missing tag is
  created inside the same transaction as the links, a failed write leaves no
  new tag row behind.
- `untag`: the name is looked up case-insensitively, consulting aliases, and
  must exist: `omapic: no tag named '<name>'`, exit 1. An automatic tag cannot
  be removed, as in the app: `omapic: '<name>' is an automatic tag and
  follows the file`, exit 1.
- A name that matches an existing album's display name, case-insensitively
  (including Favorites), is refused by both commands:
  `omapic: '<name>' is an album; albums have their own commands`, exit 1. A
  name beginning with the internal `_album:` or `_system:` prefix is refused
  like `_auto:`: `omapic: '<name>' is reserved`, exit 1. Both checks happen
  before any write, and on `--dry-run`. This is the CLI's choice, not the
  app's: typing "Favorites" into the gallery's tag entry creates a plain user
  tag, which the user judged a trap at the command line. The `Database` gains
  the small lookup the CLI needs for the album check (the prefixes are private
  to `database.cpp`).

### Writing

One read-write connection, one transaction, over the whole selected set. The
transaction is opened with `BEGIN IMMEDIATE` through a new
`Database::beginImmediateTransaction()` (the app's existing deferred
`beginTransaction()` is unchanged), so the write lock is taken, or refused
after the busy timeout, before the first statement runs rather than part way
through the set. A refused begin is reported as the write failure below. For
each photo and each tag, `tag` does what the app does: look up the content
hash, link the tag to every copy of that content, archive the tag against the
hash, apply implications. `untag` unlinks the tag from every copy and drops
the archive row when no live photo still carries it. On success the
transaction commits and one summary line goes to stdout, tags in the order
given:

```
Tagged 12 photos with 'vacation'
Tagged 12 photos with 'vacation', 'summer trip'
Removed 'vacation', 'summer trip' from 12 photos
```

The count is the number of selected photos. (Reporting how many already had
the tags is left to the builder; see below.) Exit 0.

If the begin or the commit fails (for example another process held the write
lock past the busy timeout), nothing is written and the command reports
`omapic: could not write to the library at <path>: <sqlite message>`, exit 3.
The existing per-row write primitives discard their statement results; with
the lock held up front, the remaining failure modes are I/O errors, which the
commit reports.

### Shared write logic in `Database`

Add two `Database` methods that do the per-photo work currently inlined in
`Library` (`addTagToPhotos`, `removeTag`, `removeTagFromPhotos`),
`LibraryWorker` (`addTagToPhotos`, `removeTagFromPhotos`, the import path's
tag linking) and `Database::applyTagRecorded`. Every call site calls them
inside its existing transaction and keeps its own progress reporting, model
updates and sidecar queueing. The album path in `Library` that deliberately
applies no implications is left alone. Behaviour of the
app does not change; the existing app tests must stay green.

### Opening for writing

Add `Database::openReadWrite(path, connectionName) -> OpenStatus` beside
`openReadOnly`. It returns `CannotOpen` for a missing file (never creating
one), `SchemaOlder` and `SchemaNewer` exactly as the read-only open does, and
on `Ok` has set `PRAGMA foreign_keys = ON` and `PRAGMA busy_timeout = 5000`
and resolved the reserved ids (albums category, Favorites, automatic tags)
the write path consults. It does not run migrations, does not change the
journal mode, and does not create any rows. The CLI's existing `openLibrary`
error messages are reused for the three failure statuses.

### Completion

bash, zsh and fish scripts gain `tag` and `untag`:

- a bare word before `--paths` on the line: tag names, fetched with
  `omapic tags --tsv` through the existing `--library` passthrough, quoted on
  insertion as query words are;
- the value of `--paths` and every bare word after it: files (plus `-`);
- `--query` value: the existing OQL word completion used for `query`;
- `--folder` value: the existing folder completion;
- flags: `--paths`, `-0`, `--dry-run`, `--include-disabled`, `--strict`,
  `--library`, `--help`.

### Documentation

README "Command line" section: a short "Writing tags" subsection with the two
forms, the pipe from `query` (and `-0`), `--dry-run`, the note that the gallery shows
changes after a rescan or restart, and the note that album names are refused
because albums and favourites get their own commands.

### Tests

`tests/tst_database.cpp`:
- `openReadWrite` returns each status for missing file, older schema, newer
  schema, and current schema; on `Ok` a write succeeds and reserved ids are
  resolved.
- The new per-photo methods produce the same rows as the app's path did:
  tag on two copies of one hash links both and archives once; implications
  applied; untag unlinks both and drops the archive; untag leaves the archive
  when another live copy still carries the tag.

`tests/tst_cli.cpp`:
- parse: no tag name, blank tag name, neither selection, both selections,
  `-0` without `-`, `--folder` without `--query`, `--all-copies` rejected, a
  tag with a leading single dash, `--paths=` form, options after `--paths`,
  path after `--`, help text.
- two tags in one command: both applied to every photo; the same tag twice
  (and once via an alias) applied once; one bad name among good ones writes
  nothing.
- tag by `--paths` (relative and absolute), by `--paths -` with newlines, by
  `--paths - -0` with NULs, by `--query` with `--folder` (including a
  disabled root).
- symlinked path resolves to its photo; directory path errors; unknown path
  errors with nothing written; mixed good and bad paths write nothing.
- `--dry-run` lists paths and writes nothing; does not create the tag.
- new tag created; alias resolves; `_auto:`, `_album:` and `_system:` names
  refused; a name matching an album (and `Favorites`) refused by both
  commands, nothing written; untag unknown tag (an automatic tag is reachable
  only through its reserved `_auto:` name, which the reserved check covers).
- every copy of the content is tagged; implications applied; archive row
  present after tag and gone after untag.
- older-schema library refused with the existing message, nothing written.
- a second connection holding a write lock: exit 3, nothing written.
- completion scripts list `tag`/`untag` and their options; bash completion
  offers tag names before `--paths` and files after it.

## Left to the builder

- Exact names and signatures of the two `Database` per-photo methods and how
  the four app call sites adopt them.
- How positionals are parsed for these commands (the existing parser treats
  trailing words as query parts for query commands; `tag`/`untag` split
  them into tags and, after `--paths`, paths).
- Whether the summary line also reports how many photos already had (or
  lacked) the tags, and how that is counted.
- Whether a bad tag name report lists the first offender or all of them.
- Whether path lookup is one query per path or one load plus a map; both are
  fine at current library sizes.
- The exact `omapic: …` wording where this document does not fix it, matching
  the tone of the existing messages.
- Sanitising the `untag` name the way `ensureTag` sanitises for `tag`, so
  `a|b` finds `a/b` in both directions.
