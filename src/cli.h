// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QIODevice>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QUrl>
#include <QVector>

// The command-line interface: `omapic query|tags|albums|categories|folders`
// (headless, read-only), `omapic tag|untag` (headless, the one write path:
// tags are bare words, photos follow --paths or come from --query), `omapic
// view|slideshow` (resolve a query, then open the viewer)
// and `omapic completion` (print a shell completion script). main.cpp
// dispatches on the subcommand before creating any application object;
// everything here runs on omapic-core only, so the tests drive it against a
// temporary library.
//
//   omapic query [--count | --json | --jsonl | -0] [--explain] [--strict]
//                [--sort name|date|tags] [--reverse] [--all-copies]
//                [--include-disabled] [--folder <path>]... '<query>'
//   omapic tags | albums | categories [--counts | --tsv | --json | --jsonl]
//                [--all-copies] [--include-disabled] [--folder <path>]...
//   omapic folders [--counts | --tsv | --json | --jsonl]
//   omapic predicates [is] [--tsv]
//   omapic completion zsh|bash|fish
//   omapic tag   <tag>... --paths <path>... | - [-0] [--dry-run]
//   omapic tag   <tag>... --query '<query>' [--folder <path>]... [--include-disabled] [--strict] [--dry-run]
//   omapic untag (the same forms)
//   omapic categorize   <tag>... --category <name> [--no-create] [--dry-run]
//   omapic uncategorize <tag>... [--dry-run]
//   omapic category create <name> [--color <slot>] | rename <name> <new-name>
//                   | color <name> <slot> | delete <name> [--force]   [--dry-run]
//   omapic view [scope/sort flags] [--strict] [--fullscreen] '<query>'
//   omapic slideshow [scope/sort flags] [--interval S] [--shuffle]
//                    [--shuffle-folders] [--crossfade] [--start-random]
//                    [--loop-videos] [--fullscreen] '<query>'
//
// What the tool does depends only on its arguments, its environment variables
// and the library: it never reads the gallery's saved settings (QSettings),
// which are incidental UI state. The one piece of library state it honours is
// which folders are enabled, because that lives in the database (see
// --include-disabled). --folder names library folders explicitly (roots, or
// directories under them) and searches those whether or not they are enabled;
// `omapic folders` lists the roots.
//
// Every subcommand that reads the library takes --library <path>; without it
// the OMAPIC_LIBRARY environment variable is used, and without that the
// gallery's own library ($XDG_DATA_HOME/omapic/library.db).
//
// A subcommand's long options are recognised anywhere before `--`, before or
// after the query has started (`omapic query beach --count`); an unknown
// `--long` argument is a usage error. Short options (-0, -h) count only before
// the query, because a term like `-0` is valid OQL (NOT the tag "0"); so is
// `-people`, which starts the query. `--` ends option parsing and everything
// after it is query text. Several query arguments (an unquoted query the shell
// split) are joined with single spaces, and one that still holds whitespace
// (shell-quoted, the quotes eaten) is quoted in OQL. A single argument is the
// whole query as typed, unless it is exactly one known name — then it is that
// name, quoted, since `omapic query "dark forest"` arrives as `dark forest`.
//
// Exit codes: 0 = matches (for --explain: the query parses), 1 = no matches,
// 2 = parse or usage error, 3 = the library could not be opened (missing, needs
// the app to upgrade it, or newer than this build).
namespace cli {

enum class Command { None, Query, Tags, Albums, Categories, View, Slideshow, Completion, Predicates, Folders, Tag, Untag, Categorize, Uncategorize, Category };
// How a headless command prints. Plain is one path (query) or one name (tags,
// albums, categories) per line; Count and Nul are query's, Counts (name, tab,
// photo count) and Tsv (name, count, then the tag's category, the album's
// kind or the category's colour slot, for the completion scripts) are the
// name lists'; Json (an indented
// array) and Jsonl (one compact object per line) are shared.
enum class Output { Plain, Count, Json, Jsonl, Nul, Counts, Tsv };

constexpr int kExitMatches = 0;
constexpr int kExitNoMatches = 1;
constexpr int kExitUsage = 2;
constexpr int kExitLibrary = 3;

struct Options {
    Command command = Command::None;
    bool help = false;
    QString error;   // non-empty: a usage error (exit 2) with this message
    QString query;   // the joined query text
    QString shell;   // completion: zsh, bash or fish
    QString predicateKey; // predicates: "is" lists that key's values; empty lists the keys
    QString library; // --library <path>; empty when not given
    // --folder <path>, as given, in order: the library folders (roots, or
    // directories under them) to search, enabled or not. Empty: the usual scope.
    QStringList folders;
    // tag / untag: the bare words before --paths (the tags, as typed, in
    // order); the --paths value and every bare word after it (the photos, as
    // typed, without `-`); whether --paths was given at all; whether a `-`
    // among the paths asks for stdin; whether -0 makes that stdin
    // NUL-separated; and --dry-run.
    QStringList tags;
    QStringList paths;
    bool pathsGiven = false;
    bool readStdin = false;
    bool nulInput = false;
    bool dryRun = false;
    bool noCreate = false; // tag, categorize: refuse to create a missing tag or category
    QString category;      // categorize: --category <name>
    // category: the sub-verb (create, rename, color, delete), its positional
    // words after it, the colour slot (--color, or color's second word; -1 when
    // not given) and --force.
    QString verb;
    QStringList words;
    int colorSlot = -1;
    bool force = false;
    Output output = Output::Plain;
    bool explain = false;
    // Refuse any reading that depended on the library's names (every oql::Note)
    // and any smart-album expansion problem, instead of noting it on stderr.
    bool strict = false;
    QString sort = QStringLiteral("name"); // name | date | tags
    bool reverse = false;
    bool allCopies = false;       // keep duplicate copies (by content hash)
    bool includeDisabled = false; // include photos under disabled folders
    bool fullscreen = false;
    // Slideshow flags. Every behaviour is off unless its flag is given.
    double intervalSecs = 4.0;
    bool shuffle = false;
    bool shuffleFolders = false;
    bool crossfade = false;
    bool startRandom = false;
    bool loopVideos = false;
};

// True when `arg` names a subcommand. A file literally named "query" is opened
// with `omapic ./query` or `omapic -- query`.
bool isSubcommand(const QString &arg);
Command commandFor(const QString &arg); // Command::None when it isn't one
// Headless commands run on QCoreApplication; the others need a GUI.
bool isHeadless(Command c);

// Parse the arguments after argv[0]. Never prints; the caller shows `error`
// or the usage text.
Options parse(const QStringList &args);
// The usage text, for --help and usage errors. With a command, that command's
// text; otherwise the overview.
QString usage(Command command = Command::None);

// The options a subcommand accepts, in the order --help lists them, so the
// completion scripts describe exactly what parse() accepts.
struct OptionInfo {
    QString name;      // long name ("count"); "0" for -0
    QChar shortName;   // null when there is none
    bool takesValue = false;
    QString valueName; // for --help: "S", "path", "name|date|tags"
    QString help;
};
QVector<OptionInfo> optionsFor(Command command);

// The completion script for `shell` (zsh, bash or fish); empty for any other.
// The scripts complete subcommands, options and query words, fetching tag,
// album and category names from omapic itself at completion time.
QString completionScript(const QString &shell);

// The gallery's library file (~/.local/share/omapic/library.db).
QString defaultDatabasePath();
// The library a command reads: --library, else $OMAPIC_LIBRARY, else the
// default. Opened read-only, or read-write by tag and untag.
QString libraryPath(const Options &opts);

// Run a headless command against the library libraryPath(opts) names, writing
// to the streams. `in` is what `-` reads for tag and untag; null means stdin.
// Returns the exit code.
int runHeadless(const Options &opts, QTextStream &out, QTextStream &err, QIODevice *in = nullptr);

// Resolve a view/slideshow query to file URLs in gallery order, applying the
// scope flags and skipping files missing from disk (reported on `err`).
// Returns the exit code; `urls` is filled only on kExitMatches.
int resolveMedia(const Options &opts, QList<QUrl> &urls, QTextStream &err);

// The slideshow's settings, from the command-line flags alone: 4 s per photo
// and everything else off unless a flag turns it on. The gallery's saved
// slideshow settings are never consulted.
struct SlideshowSettings {
    int intervalMs = 4000;
    bool shuffle = false;
    bool shuffleFolders = false;
    bool fade = false;
    bool randomStart = false;
    bool loop = false; // loop videos
};
SlideshowSettings slideshowSettings(const Options &opts);

// Apply the shuffle / folder-shuffle / random-start settings to a playlist as
// the gallery does, returning the index to start at. `seed` fixes the
// randomness for tests; 0 draws from the global generator.
int orderPlaylist(QList<QUrl> &urls, const SlideshowSettings &s, quint32 seed = 0);

} // namespace cli
