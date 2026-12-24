# CLI categories: `categorize`, `uncategorize`, `category`, and safer `tag`

**Date:** 2026-12-23
**Status:** approved 2026-12-23

## Intent

Let a user set up and manage the tag vocabulary from the shell: put tags into
categories (creating either side on the way), take them out again, and create,
rename, recolour or delete a category. Alongside, make `omapic tag` safer for
scripts: a flag that refuses to create tags, and a dry run that says which
tags would be new.

This is the second write step, after `tag`/`untag` (PR #104). The user's
stated want: "new tag creation and categorization" from the CLI, with both
the quick `categorize` verb and the fuller management coverage of a
`category` command.

## Goals

- `omapic categorize <tag>… --category <name>` puts every named tag in that
  category, creating the category and any missing tag unless `--no-create`.
- `omapic uncategorize <tag>…` clears the category of every named tag.
- `omapic category create|rename|color|delete …` manages categories
  themselves, with `delete` refusing a non-empty category unless `--force`.
- `omapic tag … --no-create` refuses a tag name that does not exist.
- `--dry-run` on `tag`, `untag`, `categorize`, `uncategorize` and every
  `category` verb reports, on stderr, what would be created and what would
  change, in the real run's wording with "would".
- `omapic categories --tsv|--json|--jsonl` shows each category's colour slot,
  so a slot can be chosen with `category color` knowingly.
- Shell completion covers the new commands and sub-verbs.

## Non-goals

- Renaming, deleting or merging tags (`omapic tag` is the verb for applying
  tags; tag management is a later step).
- Aliases and implications from the CLI.
- Telling a running gallery about the change (unchanged: rescan or restart).
- Sidecars. The app queues a sidecar rewrite for every photo carrying a tag
  whose category changes (`Category|Tag` is how categories are exported); the
  CLI does not, by the user's standing decision for this series.
- Picking a colour the way the app does (least-used slot in the current
  theme's palette). The palette is a UI notion; the CLI takes the database's
  spread-out default or an explicit slot.
- A standalone "create a tag" verb: `tag` and `categorize` create tags as a
  side effect, and nothing else is needed.

## Anti-goals

- A CLI operation that leaves state the app never produces: a tag in a
  system category, a renamed or deleted system category, a category name
  that collides case-insensitively with another, a tag with a category id
  that no longer exists.
- Deleting a populated category by accident. The app asks first; the CLI
  refuses without `--force`.
- A dry run that accepts input the real run would refuse. A dry run validates
  everything and exits as the real run would for bad input; it does not take
  the write lock, so a library held by another writer is the one difference
  (exit 0 dry, exit 3 real), as with the existing `tag --dry-run`.
- A second grammar. The new verbs use the one `tag` established: a verb,
  bare words for the tags, a flag for the other side.

## Constraints

- Everything from the tag-write design still holds: Qt 6.5+/C++17, Qt Test
  via `ctest --test-dir build`, bash only for completion checks, the CLI
  opens read-write through `Database::openReadWrite` and writes inside
  `beginImmediateTransaction`, exit codes 0 / 1 / 2 / 3.
- Categories: `tag_categories(name UNIQUE NOCASE, color_slot, system)`. User
  categories have `system = 0`; the two reserved ones (`_system:Albums`,
  `_system:Automatic`) are never listed, matched by name, renamed, recoloured
  or deleted, and `Database::categoryIdByName` already excludes them.
  `insertCategory` returns -1 on a duplicate; `renameCategory`,
  `setCategoryColor` and `deleteCategory` are no-ops on system categories;
  `deleteCategory` uncategorises the tags and rewrites smart-album `cat:`
  terms to "missing"; `setTagCategory(tagId, -1)` clears, and refuses
  automatic tags or the Automatic category. Names go through the same
  `sanitizeName` as tags (`|` → `/`, straight quotes → typographic,
  whitespace simplified).
- A tag has at most one category. Album tags (`_album:` prefix, in the
  Albums category) must never be moved: `categorize` refuses a name that
  resolves to an album exactly as `tag` does.
- Visibility in the gallery: the tag list shows only tags applied to a photo
  in an enabled folder, and the category list shows only categories with
  such a tag. A tag or category created from the CLI and not yet used may
  therefore not appear in the gallery until it is; the CLI's own `tags` and
  `categories` lists show everything. The README says so.
- The existing `tag`/`untag` dry run prints the selected photos' paths on
  stdout, one per line, and nothing else; scripts may pipe it. That stays.

## Approaches considered

- **A. Two verbs, creation implicit.** `categorize` / `uncategorize` only; a
  category exists once something is put in it. Smallest; no rename, colour or
  delete.
- **B. A `category` command with sub-verbs** for create, rename, colour,
  delete, plus `categorize`. Full management; introduces the CLI's first
  sub-verb.
- **Chosen: A and B together**, at the user's request: `categorize` and
  `uncategorize` for the everyday job, `category …` for management. The two
  do not overlap: the verbs act on tags, `category` acts on the category.

For the colour: a palette slot number (what the database stores), exposed in
the `categories` lists so it can be read before being set; the app's
"least-used slot" rule is not reproduced.

## Design

### Command line

```
omapic categorize   <tag>… --category <name> [--no-create] [--dry-run] [--library <path>]
omapic uncategorize <tag>… [--dry-run] [--library <path>]
omapic category create <name> [--color <slot>] [--dry-run] [--library <path>]
omapic category rename <name> <new-name> [--dry-run] [--library <path>]
omapic category color  <name> <slot> [--dry-run] [--library <path>]
omapic category delete <name> [--force] [--dry-run] [--library <path>]
omapic tag <tag>… (--paths … | --query …) [--no-create] [--dry-run] …   (existing command, two additions)
```

```
omapic categorize Alice Bob 'Uncle Ted' --category People
omapic categorize beach --category Places --no-create
omapic uncategorize beach sunset
omapic category create Events --color 2
omapic category rename People Family
omapic category color Places 3
omapic category delete Events --force
omapic tag vacation --paths IMG_0012.jpg --no-create
```

- **`categorize`.** Bare words are tag names (at least one; blank is a usage
  error, as for `tag`). `--category <name>` is required (`categorize needs
  --category <name>`, exit 2; an empty value is `--category needs a name`).
  Each tag name is sanitised and checked as `tag` checks it: reserved
  prefixes and album names are refused (same messages, exit 1), every bad
  name reported, nothing written. Missing tags are created
  (`Database::ensureTag`, aliases resolve) unless `--no-create`, which makes a
  missing tag `omapic: no tag named '<name>'`, exit 1. The category is
  looked up by sanitised name (`categoryIdByName`); missing, it is created
  (`ensureCategory`) unless `--no-create`, which makes it
  `omapic: no category named '<name>'`, exit 1. A reserved category name
  (`_system:` prefix) is `omapic: '<name>' is reserved`, exit 1. Then, in
  one immediate transaction: create what needs creating, `setTagCategory`
  for every tag. A tag already in that category is fine and counts. A tag in
  another category moves. Summary on stdout:
  `Categorized 3 tags under 'People'` (`1 tag` singular).
- **`uncategorize`.** Bare words are tag names; each must exist
  (`omapic: no tag named '<name>'`, exit 1; reserved and album names refused
  as above). `setTagCategory(id, -1)` for each, one transaction. A tag with
  no category is fine and counts. Summary: `Uncategorized 2 tags`.
- **`category <verb> …`.** The first bare word is the verb; a missing or
  unknown one is a usage error naming the four
  (`category needs one of: create, rename, color, delete`, exit 2). Each verb
  takes exactly its positionals; more or fewer is a usage error
  (`category rename takes a name and a new name`). Every name is sanitised;
  a blank or `_system:`-prefixed name is a usage error or reserved error as
  above; a name no category has is `omapic: no category named '<name>'`,
  exit 1.
  - `create <name> [--color <slot>]`: the category must not exist
    (`omapic: a category named '<name>' already exists`, exit 1); `--color`
    must be a non-negative integer (`--color needs a slot number, 0 or
    more`, exit 2) and defaults to the database's spread-out choice
    (`ensureCategory`'s rule). Summary: `Created category 'Events' (color
    slot 2)`.
  - `rename <name> <new-name>`: the new name must not belong to another
    category, case-insensitively (`omapic: a category named '<new>' already
    exists`, exit 1); renaming only the casing is allowed. Summary:
    `Renamed category 'People' to 'Family'`.
  - `color <name> <slot>`: slot as for `--color`. Summary:
    `Set category 'Places' to color slot 3`.
  - `delete <name> [--force]`: when the category holds tags and `--force` is
    absent: `omapic: category 'Events' holds 12 tags; pass --force to
    uncategorize them and delete it`, exit 1, nothing written. Otherwise
    `deleteCategory` (tags become uncategorised, smart albums keep a
    "missing" term, as in the app). Summary: `Deleted category 'Events'`
    or `Deleted category 'Events'; 12 tags are now uncategorized`.
- **`--no-create` on `tag`.** A tag name that does not exist (after
  sanitising and alias resolution) is `omapic: no tag named '<name>'`,
  exit 1, nothing written, exactly as `untag` already reports it. Every
  missing name is reported. Not accepted by `untag` (it never creates).
- **`--dry-run`**, every write command. Nothing is written; validation and
  exit codes are those of the real run. stdout keeps what it already prints
  (`tag`/`untag`: the selected paths, one per line; the new commands print
  nothing on stdout). stderr gets, in this order: one `omapic: would create
  tag '<name>'` line per tag that would be created (`tag`, `categorize`),
  one `omapic: would create category '<name>'` line when the category would
  be created (`categorize`, `category create`), then one line with the real
  run's summary in "would" form, lower-cased after the prefix:
  `omapic: would tag 2 photos with 'vacation', 'beech'`,
  `omapic: would remove 'vacation' from 2 photos`,
  `omapic: would categorize 3 tags under 'People'`,
  `omapic: would uncategorize 2 tags`,
  `omapic: would create category 'Events' (color slot 2)`,
  `omapic: would rename category 'People' to 'Family'`,
  `omapic: would set category 'Places' to color slot 3`,
  `omapic: would delete category 'Events'; 12 tags would be uncategorized`.
  With `--no-create`, a dry run fails on a missing name exactly as the real
  run would, so there is never a "would create" line under `--no-create`.
- **`--library`** as for every other library command. The commands are
  headless.

Help text for every new command ends its description with "The gallery shows
the change after its next rescan or restart."

### `categories` output

`omapic categories --tsv` gains a third column, the colour slot;
`--json` / `--jsonl` objects gain `"color": <slot>`. Plain and `--counts`
output are unchanged. The bash completion ignores the extra column; zsh and
fish show a third `--tsv` field as the description prefix (as they show a
tag's category), so for categories they say `slot 2, 1 photo` rather than a
bare `2, 1 photo` (a small special case in `_omapic_names` /
`__omapic_names` when the kind is `categories`).

### Database

Nothing new is needed for the writes themselves: `ensureTag`,
`resolveTagName`, `isReservedTagName`, `sanitizeTagName`,
`albumIdByDisplayName`, `categoryIdByName`, `ensureCategory`,
`insertCategory`, `renameCategory`, `setCategoryColor`, `deleteCategory`,
`setTagCategory`, `loadCategories` and the read-write open all exist. The
CLI needs one small reader: the number of tags in a category (for `delete`'s
guard and summary), which `loadCategories()` already carries as `tagCount`,
so the builder may use that or add a one-row query. `isReservedTagName`
already covers `_system:`, and serves for category names too.

### Completion

bash, zsh and fish gain `categorize`, `uncategorize` and `category`:

- `categorize` / `uncategorize` bare words: tag names (as `tag` before
  `--paths`), via the existing tag-name completion;
- `--category` value: category names, from `omapic categories --tsv`
  (the existing name machinery with kind `categories`);
- `category`: the first word completes the four verbs; after `create`
  nothing (a new name), after `rename` / `color` / `delete` the first name
  completes category names, and nothing after that (`rename`'s new name,
  `color`'s slot);
- flags: `--no-create` (`tag`, `categorize`), `--category`, `--color`,
  `--force`, `--dry-run`, `--library`, `--help`.

### Documentation

README "Command line": the example block gains a few lines; the "Writing
tags" subsection grows into "Writing tags and categories" covering
`--no-create`, the dry-run lines, `categorize`/`uncategorize`, the `category`
verbs and `--force`, the colour-slot note, and the visibility caveat (a
tag or category not yet used may not show in the gallery until it is).
Completion paragraph updated.

### Tests

`tests/tst_cli.cpp` (all against the seeded library, asserting on rows via
`tagsOf`-style probes and `Database` reads):
- parse: each command's usage errors (missing tags, missing `--category`,
  empty values, bad `--color`, bad/missing/extra `category` positionals,
  `--no-create` rejected on `untag`), options anywhere, help text.
- `tag --no-create`: existing names write; a missing name reports and writes
  nothing; with `--dry-run` the same exit code and no "would create" line.
- `tag --dry-run` / `untag --dry-run`: paths on stdout unchanged; stderr has
  one "would create tag" line per new name then the "would …" summary; an
  existing name has no create line.
- `categorize`: creates the category and missing tags; moves a tag from
  another category; a tag already there counts; alias resolves; `--no-create`
  refuses a missing tag and a missing category separately; reserved and album
  names refused, nothing written; summary singular/plural; dry-run lines.
- `uncategorize`: clears; a tag without a category counts; unknown tag
  refused; dry run.
- `category create`: creates with the default slot and with `--color`;
  duplicate refused (case-insensitive); reserved refused; dry run.
- `category rename`: renames; casing-only rename allowed; conflict refused;
  unknown refused; the tags keep their category; dry run.
- `category color`: sets; bad slot is a usage error; dry run.
- `category delete`: empty category deletes; populated refuses without
  `--force` and names the count; `--force` deletes and uncategorises the
  tags; a smart album with `cat:` on it still parses after (as the app
  guarantees); dry run.
- `categories --tsv/--json/--jsonl` carry the slot; plain and `--counts`
  unchanged.
- completion: scripts list the new commands and options; bash completion
  offers tag names after `categorize`, category names after `--category`,
  the verbs after `category`, and category names after `category rename`.

## Left to the builder

- How the parser handles `category`'s sub-verb (first bare word) and fixed
  positional counts, within the existing `parse` structure.
- Whether `delete`'s tag count comes from `loadCategories()` or a new
  one-row query.
- The exact `omapic: …` wording where this document does not fix it.
- Whether `categorize --dry-run` reports "would move" for a tag changing
  category, or folds it into the summary count.
- Per-verb flag scoping inside `category` (`--force` only on `delete`,
  `--color` only on `create`; others a usage error).
