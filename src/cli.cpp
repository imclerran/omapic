// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cli.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>
#include <QStandardPaths>
#include <QVector>

#include <algorithm>

#include "autotags.h"
#include "database.h"
#include "oql.h"
#include "oqlsyntax.h"
#include "photo.h"
#include "photosort.h"

namespace cli {
namespace {

// --- The command and option tables -------------------------------------------

struct CommandName {
    const char *name;
    Command command;
};
const CommandName kCommands[] = {
    {"query", Command::Query},
    {"tags", Command::Tags},
    {"albums", Command::Albums},
    {"categories", Command::Categories},
    {"predicates", Command::Predicates},
    {"view", Command::View},
    {"slideshow", Command::Slideshow},
    {"completion", Command::Completion},
    {"folders", Command::Folders},
    {"tag", Command::Tag},
    {"untag", Command::Untag},
    {"categorize", Command::Categorize},
    {"uncategorize", Command::Uncategorize},
    {"category", Command::Category},
};

// Which commands an option belongs to.
enum Scope : unsigned {
    All = 0xffff,
    Query_ = 1u << int(Command::Query),
    View_ = 1u << int(Command::View),
    Slideshow_ = 1u << int(Command::Slideshow),
    Predicates_ = 1u << int(Command::Predicates),
    Folders_ = 1u << int(Command::Folders),
    Tag_ = 1u << int(Command::Tag),
    Untag_ = 1u << int(Command::Untag),
    Write = Tag_ | Untag_, // the commands that write photo tags
    Categorize_ = 1u << int(Command::Categorize),
    Uncategorize_ = 1u << int(Command::Uncategorize),
    TagWords = Write | Categorize_ | Uncategorize_, // commands whose bare words are tag names
    Category_ = 1u << int(Command::Category),
    WithQuery = Query_ | View_ | Slideshow_,
    Gui = View_ | Slideshow_,
    Names = (1u << int(Command::Tags)) | (1u << int(Command::Albums)) | (1u << int(Command::Categories)),
    WithLibrary = WithQuery | Names | Folders_ | TagWords | Category_, // every command that opens the library
};

struct OptionSpec {
    const char *name;   // long name
    char shortName;     // 0 for none
    bool takesValue;
    unsigned scope;
    const char *valueName;
    const char *help;
};
const OptionSpec kOptions[] = {
    {"help", 'h', false, All, "", "Show this help."},
    // predicates reads no library but accepts --library, since the completion
    // scripts pass the line's --library along with every list they fetch.
    {"library", 0, true, WithLibrary | Predicates_, "path", "The library to read (default: $OMAPIC_LIBRARY, else the gallery's)."},
    {"count", 0, false, Query_, "", "Print only the number of matches."},
    {"counts", 0, false, Names | Folders_, "", "Print each name, a tab, and its number of photos."},
    {"tsv", 0, false, Names | Predicates_ | Folders_, "", "Tab-separated: name, photos, then a tag's category or an album's kind (predicates: name, description; folders: enabled or disabled)."},
    {"json", 0, false, Query_ | Names | Folders_, "", "Print an indented JSON array of objects."},
    {"jsonl", 0, false, Query_ | Names | Folders_, "", "Print one compact JSON object per line."},
    {"0", '0', false, Query_ | Write, "", "NUL-separated paths instead of one per line (query: the output, for xargs -0; tag, untag: the paths read from -)."},
    {"explain", 0, false, Query_, "", "Print how the query was read instead of matches (exit 0 when it parses)."},
    {"strict", 0, false, WithQuery | Write, "", "Refuse a reading that depends on your tag names or a broken smart album."},
    {"sort", 0, true, WithQuery, "name|date|tags", "Order, as the gallery sorts: name (default), date, tags."},
    {"reverse", 0, false, WithQuery, "", "Reverse the order."},
    {"all-copies", 0, false, WithQuery | Names, "", "Keep duplicate copies of the same content."},
    {"include-disabled", 0, false, WithQuery | Names | Write, "", "Include photos under disabled folders (no further effect with --folder)."},
    {"folder", 0, true, WithQuery | Names | Write, "path", "Only photos under this library folder (a root, or a directory under one); repeatable, searched even when disabled."},
    {"paths", 0, true, Write, "path", "The photos: this path and every bare word after it (- reads paths from stdin, one per line)."},
    {"query", 0, true, Write, "query", "The photos: those matching this OQL query, as `omapic query` would list them."},
    {"dry-run", 0, false, TagWords | Category_, "", "Report what would change (tag, untag: list the photos) and write nothing."},
    {"no-create", 0, false, Tag_ | Categorize_, "", "Refuse to create a tag (or category) that does not exist yet."},
    {"category", 0, true, Categorize_, "name", "The category to put the tags in (created if missing)."},
    {"color", 0, true, Category_, "slot", "category create: the colour slot (default: spread out)."},
    {"force", 0, false, Category_, "", "category delete: uncategorize the category's tags and delete it anyway."},
    {"fullscreen", 0, false, Gui, "", "Open full screen."},
    {"interval", 0, true, Slideshow_, "S", "Seconds per photo (default 4)."},
    {"shuffle", 0, false, Slideshow_, "", "Shuffle the photos."},
    {"shuffle-folders", 0, false, Slideshow_, "", "Visit folders in random order (photos stay grouped)."},
    {"crossfade", 0, false, Slideshow_, "", "Crossfade between photos instead of cutting."},
    {"start-random", 0, false, Slideshow_, "", "Start on a random photo."},
    {"loop-videos", 0, false, Slideshow_, "", "Repeat a video until you move on."},
};

const OptionSpec *findOption(const QString &name, Command c)
{
    for (const OptionSpec &o : kOptions) {
        const bool match = name == QLatin1String(o.name)
            || (o.shortName && name.size() == 1 && name.at(0) == QLatin1Char(o.shortName));
        if (match && (o.scope & (1u << int(c))))
            return &o;
    }
    return nullptr;
}

bool takesQuery(Command c)
{
    return c == Command::Query || c == Command::View || c == Command::Slideshow;
}

QString commandName(Command c)
{
    for (const CommandName &n : kCommands)
        if (n.command == c)
            return QLatin1String(n.name);
    return {};
}

// --- Library access -------------------------------------------------------------

const char kLibraryEnv[] = "OMAPIC_LIBRARY";

// Open the library libraryPath(opts) names, read-only (or read-write for the
// tag and untag commands), explaining on `err` (naming the path) when that
// isn't possible. Returns kExitMatches when open.
int openLibrary(Database &db, const Options &opts, QTextStream &err, bool write = false)
{
    const QString dbPath = libraryPath(opts);
    // "Launch omapic once to create it" only helps for the gallery's own
    // library; a path someone chose is simply missing.
    const bool chosen = !opts.library.isEmpty() || !qEnvironmentVariableIsEmpty(kLibraryEnv);
    static int seq = 0;
    const QString conn = QStringLiteral("cli_%1").arg(++seq);
    switch (write ? db.openReadWrite(dbPath, conn) : db.openReadOnly(dbPath, conn)) {
    case Database::OpenStatus::Ok:
        return kExitMatches;
    case Database::OpenStatus::CannotOpen:
        if (!QFileInfo::exists(dbPath)) {
            if (chosen)
                err << "omapic: no library exists at " << dbPath << '\n';
            else
                err << "omapic: cannot open the library at " << dbPath
                    << " (launch omapic once to create it)\n";
        } else {
            err << "omapic: cannot open the library at " << dbPath << '\n';
        }
        return kExitLibrary;
    case Database::OpenStatus::SchemaOlder:
        err << "omapic: the library at " << dbPath
            << " needs upgrading; launch omapic once to upgrade it\n";
        return kExitLibrary;
    case Database::OpenStatus::SchemaNewer:
        err << "omapic: the library at " << dbPath
            << " was written by a newer Omapic; update Omapic to use it\n";
        return kExitLibrary;
    }
    return kExitLibrary;
}

// --- Folder scope ---------------------------------------------------------------

// A --folder value as a comparable path: absolute (against the current
// directory), cleaned, without a trailing slash ("/" stays "/").
QString normalizeFolderArg(const QString &arg)
{
    QString p = QDir::cleanPath(QFileInfo(arg).absoluteFilePath());
    while (p.size() > 1 && p.endsWith(QLatin1Char('/')))
        p.chop(1);
    return p;
}

// The app's membership rule, string-wise: `path` is `folder` or under it.
bool isAtOrUnder(const QString &path, const QString &folder)
{
    return path == folder || (path.startsWith(folder) && path.size() > folder.size()
                              && path.at(folder.size()) == QLatin1Char('/'));
}

// Roots worth suggesting for a path that matched none: those sharing the most
// leading path components with it, best first, at most five.
QStringList folderSuggestions(const QString &value, const QVector<FolderInfo> &roots)
{
    const QStringList want = value.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QVector<QPair<int, QString>> scored;
    for (const FolderInfo &f : roots) {
        const QStringList have = f.path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        int common = 0;
        while (common < want.size() && common < have.size() && want.at(common) == have.at(common))
            ++common;
        if (common > 0)
            scored.append({common, f.path});
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const QPair<int, QString> &a, const QPair<int, QString> &b) { return a.first > b.first; });
    QStringList out;
    for (const auto &sc : scored) {
        out.append(sc.second);
        if (out.size() >= 5)
            break;
    }
    return out;
}

// Resolve every --folder against the library's root folders into the paths
// loadPhotos scopes by: the value as given when it is a root or under one
// (string-wise, after normalizing), else by canonical paths on both sides so a
// symlinked spelling on either side still meets — the result then keeps the
// stored root's spelling, which is what the photo paths carry. A value under
// no root is a usage error with suggestions. Duplicates are dropped, order kept.
int resolveFolders(const Options &opts, Database &db, QTextStream &err, QStringList &scope)
{
    if (opts.folders.isEmpty())
        return kExitMatches;
    const QVector<FolderInfo> roots = db.loadFolders();
    for (const QString &arg : opts.folders) {
        const QString value = normalizeFolderArg(arg);
        QString resolved;
        for (const FolderInfo &f : roots) {
            QString root = f.path;
            while (root.size() > 1 && root.endsWith(QLatin1Char('/')))
                root.chop(1);
            if (isAtOrUnder(value, root)) {
                resolved = value;
                break;
            }
        }
        if (resolved.isEmpty()) {
            const QString canonical = QFileInfo(value).canonicalFilePath();
            if (!canonical.isEmpty()) {
                for (const FolderInfo &f : roots) {
                    const QString canonicalRoot = QFileInfo(f.path).canonicalFilePath();
                    if (canonicalRoot.isEmpty() || !isAtOrUnder(canonical, canonicalRoot))
                        continue;
                    QString root = f.path;
                    while (root.size() > 1 && root.endsWith(QLatin1Char('/')))
                        root.chop(1);
                    resolved = root + canonical.mid(canonicalRoot.size());
                    break;
                }
            }
        }
        if (resolved.isEmpty()) {
            err << "omapic: --folder: '" << arg << "' is not a library folder or under one\n";
            const QStringList suggestions = folderSuggestions(value, roots);
            if (!suggestions.isEmpty())
                err << "  did you mean: " << suggestions.join(QStringLiteral(", ")) << '\n';
            return kExitUsage;
        }
        if (!scope.contains(resolved))
            scope.append(resolved);
    }
    return kExitMatches;
}

// Print a parse error the way compilers do: the message, the query with a
// caret line under the offending span, and any suggestions.
void printParseError(const oql::Error &e, const QString &query, QTextStream &err)
{
    err << "omapic: error: " << e.message << '\n';
    if (!query.isEmpty()) {
        err << "  " << query << '\n';
        err << "  " << QString(e.span.start, QLatin1Char(' '))
            << QString(std::max(1, e.span.length), QLatin1Char('^')) << '\n';
    }
    if (!e.suggestions.isEmpty())
        err << "  did you mean: " << e.suggestions.join(QStringLiteral(", ")) << '\n';
}

// Under --strict, a reading that depended on the vocabulary is an error in the
// same shape as a parse error, with a hint on how to pin the names down.
void printStrictNote(const oql::Note &n, const QString &query, QTextStream &err)
{
    oql::Error e;
    e.span = n.span;
    e.message = n.message;
    printParseError(e, query, err);
    err << "  hint: quote the names you mean, e.g. \"dark forest\" for one tag or\n"
           "  \"dark\" \"forest\" for two (--strict refuses to guess)\n";
}

// Every Missing term in a tree (a tag, album or category a smart album still
// mentions but that no longer exists), described for an error message.
void collectMissing(const oql::Node &n, QStringList &out)
{
    if (n.kind == oql::NodeKind::Missing) {
        const char *what = n.was == oql::NameKind::Category ? "category"
            : n.was == oql::NameKind::Tag ? "tag" : "album";
        out.append(QStringLiteral("A smart album refers to the %1 \"%2\", which no longer exists")
                       .arg(QLatin1String(what), n.name));
    }
    for (const oql::Node &c : n.children)
        collectMissing(c, out);
}

// The query pipeline shared by `query`, `view` and `slideshow`, in two steps.
// First the text is parsed against the library and smart-album references are
// expanded (all --explain needs); then every photo in the flat view's scope is
// evaluated, files missing from disk are dropped, and the rest are ordered as
// the grid would.
struct Parsed {
    QString canonical;
    oql::Node tree; // expanded: no SmartAlbum references left
};

// Where the name starts in a query word: after a leading NOT run and an
// album:/cat: key (an is: value never holds a name). The key's index in
// kPredicates is returned through `key`, -1 when there is none.
int nameStart(const QString &word, int *key = nullptr)
{
    int start = 0;
    while (start < word.size() && word.at(start) == QLatin1Char('-'))
        ++start;
    const int k = oql::syntax::predicateKeyAt(word, start);
    if (k >= 0 && oql::syntax::kPredicates[k].pred != oql::syntax::Predicate::Is)
        start += int(qstrlen(oql::syntax::kPredicates[k].key)) + 1;
    if (key)
        *key = k;
    return start;
}

// A lone query argument arrives as typed, minus the quotes the shell ate:
// `omapic query "dark forest"` reaches us as `dark forest`, a bare run of
// words the parser would read by longest match and note as a guess. When the
// whole argument — after a leading NOT and a predicate key — is exactly one
// known name, it was that quoted name, so it is quoted in OQL before parsing.
// Anything else (several words, syntax, text already quoted) is still the
// whole query as typed.
QString quoteLoneName(const QString &query, const oql::Vocabulary &vocab)
{
    const QString trimmed = query.trimmed();
    if (trimmed.contains(QLatin1Char('"')))
        return query;
    int key = -1;
    const int start = nameStart(trimmed, &key);
    const QString name = trimmed.mid(start).trimmed();
    bool space = false;
    for (const QChar c : name)
        if (c.isSpace()) { space = true; break; }
    if (!space)
        return query;
    QVector<oql::NameKind> kinds{oql::NameKind::Tag};
    if (key >= 0)
        kinds = oql::syntax::kPredicates[key].pred == oql::syntax::Predicate::Album
                    ? QVector<oql::NameKind>{oql::NameKind::Album, oql::NameKind::SmartAlbum}
                    : QVector<oql::NameKind>{oql::NameKind::Category};
    const QString folded = oql::foldName(name);
    for (const oql::NameKind kind : kinds)
        if (vocab.resolve(kind, folded) >= 0)
            return trimmed.left(start) + QLatin1Char('"') + name + QLatin1Char('"');
    return query;
}

int parseQuery(const Options &opts, Database &db, QTextStream &err, Parsed &out)
{
    oql::MapVocabulary vocab;
    db.fillVocabulary(vocab);
    const QString query = quoteLoneName(opts.query, vocab);
    const oql::ParseResult parsed = oql::parse(query, vocab);
    if (!parsed.ok()) {
        printParseError(parsed.error, query, err);
        return kExitUsage;
    }
    // Readings that depended on the vocabulary are worth a warning: `dark forest`
    // was split only because no tag has that name. Under --strict they are errors.
    if (opts.strict && !parsed.notes.isEmpty()) {
        for (const oql::Note &n : parsed.notes)
            printStrictNote(n, query, err);
        return kExitUsage;
    }
    for (const oql::Note &n : parsed.notes)
        err << "omapic: note: " << n.message << '\n';
    out.canonical = oql::format(parsed.root, vocab);

    // Smart-album references expand to the referenced album's current tree.
    const QHash<int, oql::Node> stored = db.smartAlbumQueries();
    QStringList problems;
    out.tree = oql::expand(parsed.root, [&stored](int id) -> const oql::Node * {
        const auto it = stored.constFind(id);
        return it == stored.constEnd() ? nullptr : &it.value();
    }, &problems);
    if (opts.strict) {
        collectMissing(out.tree, problems);
        if (!problems.isEmpty()) {
            for (const QString &p : problems) {
                oql::Error e;
                e.span = {0, int(query.size())};
                e.message = p;
                printParseError(e, query, err);
            }
            return kExitUsage;
        }
    }
    for (const QString &p : problems)
        err << "omapic: warning: " << p << '\n';
    return kExitMatches;
}

struct Resolved {
    QVector<Photo> photos;
    int missing = 0;
};

photosort::Mode sortMode(const QString &key)
{
    if (key == QStringLiteral("date"))
        return photosort::Mode::Date;
    if (key == QStringLiteral("tags"))
        return photosort::Mode::TagCount;
    return photosort::Mode::Name;
}

int resolveQuery(const Options &opts, Database &db, const oql::Node &tree, const QStringList &scope,
                 QTextStream &err, Resolved &out)
{
    const oql::EvalContext ctx = db.evalContext();
    for (const Photo &p : db.loadPhotos(/*activeOnly=*/!opts.includeDisabled, scope)) {
        if (p.isDuplicate && !opts.allCopies)
            continue; // the flat view collapses copies by content hash
        if (!oql::matches(tree, p.tagIds, ctx))
            continue;
        if (!QFileInfo::exists(p.path)) {
            ++out.missing;
            continue;
        }
        out.photos.append(p);
    }
    if (out.missing > 0)
        err << "omapic: " << out.missing << (out.missing == 1 ? " matching file is" : " matching files are")
            << " missing from disk and skipped\n";

    const photosort::Mode mode = sortMode(opts.sort);
    const bool ascending = photosort::defaultAscending(mode) != opts.reverse;
    const QCollator collator = photosort::collator();
    std::stable_sort(out.photos.begin(), out.photos.end(), [&](const Photo &a, const Photo &b) {
        photosort::Keys ka, kb;
        ka.path = a.path; ka.fileName = a.fileName; ka.takenAt = a.takenAt; ka.tagCount = int(a.tagNames.size());
        kb.path = b.path; kb.fileName = b.fileName; kb.takenAt = b.takenAt; kb.tagCount = int(b.tagNames.size());
        return photosort::lessThan(ka, kb, mode, ascending, /*folderFirst=*/false, collator);
    });
    return out.photos.isEmpty() ? kExitNoMatches : kExitMatches;
}

QJsonObject photoJson(const Photo &p)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), p.id);
    o.insert(QStringLiteral("path"), p.path);
    o.insert(QStringLiteral("name"), p.fileName);
    o.insert(QStringLiteral("video"), p.isVideo);
    o.insert(QStringLiteral("favorite"), p.favorite);
    // In UTC with a Z suffix, so the value means the same wherever it is read.
    o.insert(QStringLiteral("takenAt"),
             p.takenAt > 0 ? QJsonValue(QDateTime::fromSecsSinceEpoch(p.takenAt).toUTC().toString(Qt::ISODate))
                           : QJsonValue());
    o.insert(QStringLiteral("tags"), QJsonArray::fromStringList(p.tagNames));
    o.insert(QStringLiteral("auto"), QJsonArray::fromStringList(p.autoTagNames));
    return o;
}

// The indented array (--json) or one compact object per line (--jsonl).
void printJson(const QVector<QJsonObject> &objects, Output format, QTextStream &out)
{
    if (format == Output::Jsonl) {
        for (const QJsonObject &o : objects)
            out << QJsonDocument(o).toJson(QJsonDocument::Compact) << '\n';
        return;
    }
    QJsonArray arr;
    for (const QJsonObject &o : objects)
        arr.append(o);
    out << QJsonDocument(arr).toJson(QJsonDocument::Indented);
}

// --- The name lists ---------------------------------------------------------------

// One line of `tags`, `albums` or `categories`: the name, the number of photos
// in scope that carry it, and the object --json / --jsonl print.
struct NameRow {
    QString name;
    int count = 0;
    QString extra; // --tsv's third field: a tag's category, an album's kind, a category's colour slot
    QJsonObject json;
};

// The photos a name list counts: query's default scope (one copy per content,
// enabled folders, files on disk), widened by the same flags, or narrowed to
// the resolved --folder scope.
QVector<Photo> scopedPhotos(const Options &opts, Database &db, const QStringList &scope)
{
    QVector<Photo> out;
    for (const Photo &p : db.loadPhotos(/*activeOnly=*/!opts.includeDisabled, scope)) {
        if (p.isDuplicate && !opts.allCopies)
            continue;
        if (!QFileInfo::exists(p.path))
            continue;
        out.append(p);
    }
    return out;
}

QVector<NameRow> nameRows(const Options &opts, Database &db, const QStringList &scope)
{
    oql::MapVocabulary vocab;
    db.fillVocabulary(vocab);
    // Counting walks every photo; the plain list doesn't need to — unless a
    // folder scope is on, when names with no photo in scope are dropped.
    const bool counting = opts.output != Output::Plain || !scope.isEmpty();
    QVector<Photo> photos;
    oql::EvalContext ctx;
    QHash<int, int> byTag;      // tag id (album tags included) -> photos carrying it
    QHash<int, int> byCategory; // category id -> photos with any tag in it
    if (counting) {
        photos = scopedPhotos(opts, db, scope);
        ctx = db.evalContext();
        for (const Photo &p : photos) {
            QSet<int> categories;
            for (int t : p.tagIds) {
                ++byTag[t];
                const int c = ctx.tagCategory.value(t, -1);
                if (c >= 0)
                    categories.insert(c);
            }
            for (int c : categories)
                ++byCategory[c];
        }
    }
    auto nullable = [](const QString &s) { return s.isEmpty() ? QJsonValue() : QJsonValue(s); };

    QVector<NameRow> rows;
    switch (opts.command) {
    case Command::Tags: {
        QHash<int, QStringList> aliases; // by tag id, in alias-name order
        for (const AliasInfo &a : db.loadAliases())
            aliases[a.tagId].append(a.aliasName);
        // Canonical names only: an alias is listed by the tag it stands for.
        for (const QString &n : vocab.names(oql::NameKind::Tag)) {
            const int id = vocab.resolve(oql::NameKind::Tag, oql::foldName(n));
            if (id < 0 || vocab.name(oql::NameKind::Tag, id) != n)
                continue;
            NameRow r;
            r.name = n;
            r.count = byTag.value(id);
            const int category = ctx.tagCategory.value(id, -1);
            if (category >= 0)
                r.extra = vocab.name(oql::NameKind::Category, category);
            r.json = {
                {QStringLiteral("name"), n},
                {QStringLiteral("category"), nullable(category >= 0 ? vocab.name(oql::NameKind::Category, category) : QString())},
                {QStringLiteral("count"), r.count},
                {QStringLiteral("aliases"), QJsonArray::fromStringList(aliases.value(id))},
            };
            rows.append(r);
        }
        break;
    }
    case Command::Albums: {
        for (const QString &n : vocab.names(oql::NameKind::Album)) {
            NameRow r;
            r.name = n;
            r.count = byTag.value(vocab.resolve(oql::NameKind::Album, oql::foldName(n)));
            r.extra = QStringLiteral("album");
            r.json = {
                {QStringLiteral("name"), n},
                {QStringLiteral("smart"), false},
                {QStringLiteral("count"), r.count},
                {QStringLiteral("query"), QJsonValue()},
            };
            rows.append(r);
        }
        // A smart album's count is its query evaluated over the same photos.
        const QHash<int, oql::Node> stored = db.smartAlbumQueries();
        const auto lookup = [&stored](int id) -> const oql::Node * {
            const auto it = stored.constFind(id);
            return it == stored.constEnd() ? nullptr : &it.value();
        };
        for (const SmartAlbumInfo &sa : db.smartAlbums()) {
            NameRow r;
            r.name = sa.name;
            r.extra = QStringLiteral("smart album");
            if (counting) {
                const oql::Node tree = oql::expand(sa.query, lookup, nullptr, sa.id);
                for (const Photo &p : photos)
                    if (oql::matches(tree, p.tagIds, ctx))
                        ++r.count;
            }
            r.json = {
                {QStringLiteral("name"), sa.name},
                {QStringLiteral("smart"), true},
                {QStringLiteral("count"), r.count},
                {QStringLiteral("query"), oql::format(sa.query, vocab)},
            };
            rows.append(r);
        }
        break;
    }
    case Command::Categories: {
        // The colour slot indexes the active theme's palette; shown so a slot can
        // be chosen for `category color` knowingly.
        QHash<int, int> slotById;
        for (const CategoryInfo &c : db.loadCategories())
            slotById.insert(c.id, c.colorSlot);
        for (const QString &n : vocab.names(oql::NameKind::Category)) {
            NameRow r;
            r.name = n;
            const int id = vocab.resolve(oql::NameKind::Category, oql::foldName(n));
            r.count = byCategory.value(id);
            const int slot = slotById.value(id, 0);
            r.extra = QString::number(slot);
            r.json = {{QStringLiteral("name"), n}, {QStringLiteral("count"), r.count}, {QStringLiteral("color"), slot}};
            rows.append(r);
        }
        break;
    }
    default:
        break;
    }
    // Under a folder scope, only names that occur in it.
    if (!scope.isEmpty())
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const NameRow &r) { return r.count == 0; }),
                   rows.end());
    // Sorted for people (case-insensitive).
    std::stable_sort(rows.begin(), rows.end(), [](const NameRow &a, const NameRow &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return rows;
}

int runNameList(const Options &opts, Database &db, const QStringList &scope, QTextStream &out)
{
    const QVector<NameRow> rows = nameRows(opts, db, scope);
    switch (opts.output) {
    case Output::Json:
    case Output::Jsonl: {
        QVector<QJsonObject> objects;
        for (const NameRow &r : rows)
            objects.append(r.json);
        printJson(objects, opts.output, out);
        break;
    }
    case Output::Counts:
        for (const NameRow &r : rows)
            out << r.name << '\t' << r.count << '\n';
        break;
    case Output::Tsv:
        for (const NameRow &r : rows)
            out << r.name << '\t' << r.count << '\t' << r.extra << '\n';
        break;
    default: {
        QString last;
        for (const NameRow &r : rows) {
            if (r.name == last)
                continue;
            out << r.name << '\n';
            last = r.name;
        }
        break;
    }
    }
    return rows.isEmpty() ? kExitNoMatches : kExitMatches;
}

// --- The folders ---------------------------------------------------------------

// `omapic folders`: every registered root, enabled or not, in path order, with
// the number of photo rows under it (the figure Settings > Library shows).
int runFolders(const Options &opts, Database &db, QTextStream &out)
{
    const QVector<FolderInfo> folders = db.loadFolders();
    switch (opts.output) {
    case Output::Json:
    case Output::Jsonl: {
        QVector<QJsonObject> objects;
        for (const FolderInfo &f : folders)
            objects.append({{QStringLiteral("path"), f.path},
                            {QStringLiteral("count"), f.count},
                            {QStringLiteral("enabled"), f.enabled}});
        printJson(objects, opts.output, out);
        break;
    }
    case Output::Counts:
        for (const FolderInfo &f : folders)
            out << f.path << '\t' << f.count << '\n';
        break;
    case Output::Tsv:
        for (const FolderInfo &f : folders)
            out << f.path << '\t' << f.count << '\t' << (f.enabled ? "enabled" : "disabled") << '\n';
        break;
    default:
        for (const FolderInfo &f : folders)
            out << f.path << '\n';
        break;
    }
    return folders.isEmpty() ? kExitNoMatches : kExitMatches;
}

// --- The predicates -----------------------------------------------------------

// A predicate key or an is: value, with the one-line description the completion
// scripts show beside it. The is: values are the closed set the parser accepts:
// fav, untagged, then the automatic tags in their fixed order (see oqlparser).
struct PredicateRow {
    QString name;
    QString help;
};

QVector<PredicateRow> isValueRows()
{
    QVector<PredicateRow> rows{
        {oql::syntax::kIsKey + QLatin1Char(':') + oql::syntax::kFavValue, QStringLiteral("in Favorites")},
        {oql::syntax::kIsKey + QLatin1Char(':') + oql::syntax::kUntaggedValue, QStringLiteral("has no tags")},
    };
    for (autotags::Kind k : autotags::all()) {
        QString help;
        switch (k) {
        case autotags::Kind::Photo: help = QStringLiteral("is a photo"); break;
        case autotags::Kind::Video: help = QStringLiteral("is a video"); break;
        case autotags::Kind::Portrait: help = QStringLiteral("taller than wide"); break;
        case autotags::Kind::Landscape: help = QStringLiteral("wider than tall"); break;
        case autotags::Kind::Square: help = QStringLiteral("about as tall as wide"); break;
        }
        rows.append({oql::syntax::kIsKey + QLatin1Char(':') + autotags::displayName(k), help});
    }
    return rows;
}

QVector<PredicateRow> predicateKeyRows()
{
    QStringList isValues;
    for (const PredicateRow &r : isValueRows())
        isValues.append(r.name);
    return {
        {oql::syntax::kAlbumKey + QLatin1Char(':'), QStringLiteral("in an album")},
        {oql::syntax::kCatKey + QLatin1Char(':'), QStringLiteral("has a tag in a category")},
        {oql::syntax::kIsKey + QLatin1Char(':'), isValues.join(QStringLiteral(", "))},
    };
}

int runPredicates(const Options &opts, QTextStream &out)
{
    const QVector<PredicateRow> rows = opts.predicateKey.isEmpty() ? predicateKeyRows() : isValueRows();
    for (const PredicateRow &r : rows) {
        out << r.name;
        if (opts.output == Output::Tsv)
            out << '\t' << r.help;
        out << '\n';
    }
    return kExitMatches;
}

// --- tag / untag -------------------------------------------------------------------

// The paths a write command names: its --paths words plus, for `-`, every
// line (or NUL-separated entry) of `in`. Blank entries are dropped.
QStringList writePathArgs(const Options &opts, QIODevice *in)
{
    QStringList args = opts.paths;
    if (!opts.readStdin)
        return args;
    QFile file;
    if (!in) {
        if (!file.open(stdin, QIODevice::ReadOnly))
            return args;
        in = &file;
    }
    const QByteArray all = in->readAll();
    const QList<QByteArray> parts = all.split(opts.nulInput ? '\0' : '\n');
    for (const QByteArray &raw : parts) {
        QString p = QString::fromLocal8Bit(raw);
        while (p.endsWith(QLatin1Char('\r')))
            p.chop(1);
        if (!p.isEmpty())
            args.append(p);
    }
    return args;
}

// Resolve every path a write command names to a photo row: the stored path
// string-wise (after making the argument absolute and clean), else by canonical
// paths on both sides so a symlinked spelling still meets. A directory, or a
// path no photo has, is an error; every bad path is reported and the command
// writes nothing. Duplicates collapse, first position kept.
int resolveWritePaths(const QStringList &args, Database &db, QTextStream &err, QList<int> &ids)
{
    if (args.isEmpty()) {
        err << "omapic: no paths given\n";
        return kExitNoMatches;
    }
    bool bad = false;
    QHash<QString, int> canonicalIds; // canonical stored path -> id, built on first need
    bool canonicalBuilt = false;
    for (const QString &arg : args) {
        if (QFileInfo(arg).isDir()) {
            err << "omapic: " << arg << " is a directory; use --query with --folder to select photos under it\n";
            bad = true;
            continue;
        }
        int id = db.photoIdByPath(normalizeFolderArg(arg));
        if (id < 0) {
            const QString canonical = QFileInfo(arg).canonicalFilePath();
            if (!canonical.isEmpty()) {
                if (!canonicalBuilt) {
                    for (const PhotoRef &r : db.allPhotoRefs()) {
                        const QString c = QFileInfo(r.path).canonicalFilePath();
                        if (!c.isEmpty() && !canonicalIds.contains(c))
                            canonicalIds.insert(c, r.id);
                    }
                    canonicalBuilt = true;
                }
                id = canonicalIds.value(canonical, -1);
            }
        }
        if (id < 0) {
            err << "omapic: " << arg << " is not in the library\n";
            bad = true;
            continue;
        }
        if (!ids.contains(id))
            ids.append(id);
    }
    return bad ? kExitNoMatches : kExitMatches;
}

// A tag named on a write command: either an existing tag (by id, aliases
// resolved) or, for `tag`, a name to create inside the write transaction.
struct WriteTag {
    int id = -1;
    QString name; // the name to create when id < 0
};

// Check every tag name before anything is written (reserved namespaces, album
// collisions, and existence for untag or under --no-create), collapsing
// repeats. Every bad name is reported; one bad name fails the command.
int resolveWriteTags(const Options &opts, Database &db, QTextStream &err, QList<WriteTag> &tags)
{
    const bool mustExist = opts.command == Command::Untag || opts.command == Command::Uncategorize || opts.noCreate;
    bool bad = false;
    for (const QString &raw : opts.tags) {
        // As the gallery stores it, so `a|b` and `a/b` are one name to tag,
        // untag and the summary alike.
        const QString name = Database::sanitizeTagName(raw);
        if (Database::isReservedTagName(name)) {
            err << "omapic: '" << raw << "' is reserved\n";
            bad = true;
            continue;
        }
        if (db.albumIdByDisplayName(name) >= 0) {
            err << "omapic: '" << raw << "' is an album; albums have their own commands\n";
            bad = true;
            continue;
        }
        const int id = db.resolveTagName(name);
        if (id >= 0 && db.isAutoTag(id)) {
            err << "omapic: '" << raw << "' is an automatic tag and follows the file\n";
            bad = true;
            continue;
        }
        if (id < 0 && mustExist) {
            err << "omapic: no tag named '" << raw << "'\n";
            bad = true;
            continue;
        }
        bool seen = false;
        for (const WriteTag &t : tags) {
            if (id >= 0 ? t.id == id : (t.id < 0 && t.name.compare(name, Qt::CaseInsensitive) == 0)) {
                seen = true;
                break;
            }
        }
        if (!seen)
            tags.append({id, name});
    }
    return bad ? kExitNoMatches : kExitMatches;
}

// "1 photo" / "3 photos", for summaries.
QString countOf(int n, const char *noun)
{
    return QStringLiteral("%1 %2%3").arg(n).arg(QLatin1String(noun), n == 1 ? QString() : QStringLiteral("s"));
}

// The tags of a write, quoted and comma-separated in the order given: existing
// ones by their stored name, new ones by the name they would get.
QString quotedNames(const QList<WriteTag> &tags, Database &db)
{
    QStringList names;
    for (const WriteTag &t : tags)
        names.append(QLatin1Char('\'') + (t.id >= 0 ? db.tagName(t.id) : t.name) + QLatin1Char('\''));
    return names.join(QStringLiteral(", "));
}

// --dry-run's "would create tag" lines, one per tag that does not exist yet.
void printWouldCreateTags(const QList<WriteTag> &tags, QTextStream &err)
{
    for (const WriteTag &t : tags)
        if (t.id < 0)
            err << "omapic: would create tag '" << t.name << "'\n";
}

int runWrite(const Options &opts, Database &db, QIODevice *in, QTextStream &out, QTextStream &err)
{
    const bool removing = opts.command == Command::Untag;

    QList<WriteTag> tags;
    if (resolveWriteTags(opts, db, err, tags) != kExitMatches)
        return kExitNoMatches;

    QList<int> ids;
    QStringList paths; // stored paths, in selection order (for --dry-run)
    if (opts.pathsGiven) {
        const int code = resolveWritePaths(writePathArgs(opts, in), db, err, ids);
        if (code != kExitMatches)
            return code;
        for (int id : ids)
            paths.append(db.photoPath(id));
    } else {
        QStringList scope;
        const int scoped = resolveFolders(opts, db, err, scope);
        if (scoped != kExitMatches)
            return scoped;
        Parsed q;
        if (parseQuery(opts, db, err, q) != kExitMatches)
            return kExitUsage;
        Resolved r;
        if (resolveQuery(opts, db, q.tree, scope, err, r) != kExitMatches) {
            err << "omapic: no photos match\n";
            return kExitNoMatches;
        }
        for (const Photo &p : r.photos) {
            ids.append(p.id);
            paths.append(p.path);
        }
    }

    if (opts.dryRun) {
        for (const QString &p : paths)
            out << p << '\n';
        printWouldCreateTags(tags, err);
        if (removing)
            err << "omapic: would remove " << quotedNames(tags, db) << " from " << countOf(ids.size(), "photo") << '\n';
        else
            err << "omapic: would tag " << countOf(ids.size(), "photo") << " with " << quotedNames(tags, db) << '\n';
        return kExitMatches;
    }

    const auto writeFailed = [&]() {
        err << "omapic: could not write to the library at " << libraryPath(opts) << ": " << db.lastError() << '\n';
        return kExitLibrary;
    };
    if (!db.beginImmediateTransaction())
        return writeFailed();
    QList<int> tagIds;
    for (WriteTag &t : tags) {
        if (t.id < 0)
            t.id = db.ensureTag(t.name);
        if (t.id < 0) {
            db.rollbackTransaction();
            err << "omapic: '" << t.name << "' is reserved\n";
            return kExitNoMatches;
        }
        tagIds.append(t.id);
    }
    for (int pid : ids) {
        for (int tagId : tagIds) {
            if (removing)
                db.removeTagFromPhoto(pid, tagId);
            else
                db.applyTagToPhoto(pid, tagId);
        }
    }
    if (!db.commitTransaction()) {
        db.rollbackTransaction();
        return writeFailed();
    }

    const QString names = quotedNames(tags, db); // every id is set now
    const QString count = countOf(ids.size(), "photo");
    if (removing)
        out << "Removed " << names << " from " << count << '\n';
    else
        out << "Tagged " << count << " with " << names << '\n';
    return kExitMatches;
}

// --- categorize / uncategorize ----------------------------------------------------

int runCategorize(const Options &opts, Database &db, QTextStream &out, QTextStream &err)
{
    const bool clearing = opts.command == Command::Uncategorize;

    QList<WriteTag> tags;
    if (resolveWriteTags(opts, db, err, tags) != kExitMatches)
        return kExitNoMatches;

    // The category: looked up as the gallery stores it; created on the way
    // unless --no-create; never one of the reserved (system) ones.
    QString categoryName;
    int categoryId = -1;
    if (!clearing) {
        categoryName = Database::sanitizeTagName(opts.category);
        if (Database::isReservedTagName(categoryName)) {
            err << "omapic: '" << opts.category << "' is reserved\n";
            return kExitNoMatches;
        }
        categoryId = db.categoryIdByName(categoryName);
        if (categoryId < 0 && opts.noCreate) {
            err << "omapic: no category named '" << opts.category << "'\n";
            return kExitNoMatches;
        }
        if (categoryId >= 0)
            categoryName = db.categoryName(categoryId);
    }

    const QString count = countOf(tags.size(), "tag");
    if (opts.dryRun) {
        printWouldCreateTags(tags, err);
        if (!clearing && categoryId < 0)
            err << "omapic: would create category '" << categoryName << "'\n";
        if (clearing)
            err << "omapic: would uncategorize " << count << '\n';
        else
            err << "omapic: would categorize " << count << " under '" << categoryName << "'\n";
        return kExitMatches;
    }

    const auto writeFailed = [&]() {
        err << "omapic: could not write to the library at " << libraryPath(opts) << ": " << db.lastError() << '\n';
        return kExitLibrary;
    };
    if (!db.beginImmediateTransaction())
        return writeFailed();
    if (!clearing && categoryId < 0) {
        categoryId = db.ensureCategory(categoryName);
        if (categoryId < 0) {
            db.rollbackTransaction();
            err << "omapic: could not create category '" << categoryName << "'\n";
            return kExitNoMatches;
        }
    }
    for (WriteTag &t : tags) {
        if (t.id < 0)
            t.id = db.ensureTag(t.name);
        if (t.id < 0) {
            db.rollbackTransaction();
            err << "omapic: '" << t.name << "' is reserved\n";
            return kExitNoMatches;
        }
        db.setTagCategory(t.id, clearing ? -1 : categoryId);
    }
    if (!db.commitTransaction()) {
        db.rollbackTransaction();
        return writeFailed();
    }

    if (clearing)
        out << "Uncategorized " << count << '\n';
    else
        out << "Categorized " << count << " under '" << categoryName << "'\n";
    return kExitMatches;
}

// --- category create | rename | color | delete ----------------------------------

int runCategory(const Options &opts, Database &db, QTextStream &out, QTextStream &err)
{
    // Names as the gallery stores them; the reserved categories are never a match.
    QStringList names;
    for (const QString &w : opts.words) {
        const QString name = Database::sanitizeTagName(w);
        if (Database::isReservedTagName(name)) {
            err << "omapic: '" << w << "' is reserved\n";
            return kExitNoMatches;
        }
        names.append(name);
    }
    const bool creating = opts.verb == QStringLiteral("create");
    int id = creating ? -1 : db.categoryIdByName(names.first());
    if (!creating && id < 0) {
        err << "omapic: no category named '" << opts.words.first() << "'\n";
        return kExitNoMatches;
    }
    const QString stored = creating ? names.first() : db.categoryName(id);

    const auto writeFailed = [&]() {
        err << "omapic: could not write to the library at " << libraryPath(opts) << ": " << db.lastError() << '\n';
        return kExitLibrary;
    };
    const auto commitOr = [&](const QString &summary) {
        if (!db.commitTransaction()) {
            db.rollbackTransaction();
            return writeFailed();
        }
        out << summary << '\n';
        return kExitMatches;
    };

    if (creating) {
        if (db.categoryIdByName(stored) >= 0) {
            err << "omapic: a category named '" << opts.words.first() << "' already exists\n";
            return kExitNoMatches;
        }
        // Without --color, the database's spread-out default: the next slot after
        // the existing user categories (what ensureCategory would pick).
        const int slot = opts.colorSlot >= 0 ? opts.colorSlot : int(db.loadCategories().size());
        if (opts.dryRun) {
            err << "omapic: would create category '" << stored << "' (color slot " << slot << ")\n";
            return kExitMatches;
        }
        if (!db.beginImmediateTransaction())
            return writeFailed();
        if (db.insertCategory(stored, slot) < 0) {
            db.rollbackTransaction();
            err << "omapic: could not create category '" << stored << "'\n";
            return kExitNoMatches;
        }
        return commitOr(QStringLiteral("Created category '%1' (color slot %2)").arg(stored).arg(slot));
    }
    if (opts.verb == QStringLiteral("rename")) {
        const QString newName = names.at(1);
        const int other = db.categoryIdByName(newName);
        if (other >= 0 && other != id) {
            err << "omapic: a category named '" << opts.words.at(1) << "' already exists\n";
            return kExitNoMatches;
        }
        if (opts.dryRun) {
            err << "omapic: would rename category '" << stored << "' to '" << newName << "'\n";
            return kExitMatches;
        }
        if (!db.beginImmediateTransaction())
            return writeFailed();
        db.renameCategory(id, newName);
        return commitOr(QStringLiteral("Renamed category '%1' to '%2'").arg(stored, newName));
    }
    if (opts.verb == QStringLiteral("color")) {
        if (opts.dryRun) {
            err << "omapic: would set category '" << stored << "' to color slot " << opts.colorSlot << '\n';
            return kExitMatches;
        }
        if (!db.beginImmediateTransaction())
            return writeFailed();
        db.setCategoryColor(id, opts.colorSlot);
        return commitOr(QStringLiteral("Set category '%1' to color slot %2").arg(stored).arg(opts.colorSlot));
    }
    // delete
    int tagCount = 0;
    for (const CategoryInfo &c : db.loadCategories())
        if (c.id == id)
            tagCount = c.tagCount;
    if (tagCount > 0 && !opts.force) {
        err << "omapic: category '" << stored << "' holds " << countOf(tagCount, "tag")
            << "; pass --force to uncategorize them and delete it\n";
        return kExitNoMatches;
    }
    if (opts.dryRun) {
        err << "omapic: would delete category '" << stored << "'";
        if (tagCount > 0)
            err << "; " << countOf(tagCount, "tag") << " would be uncategorized";
        err << '\n';
        return kExitMatches;
    }
    if (!db.beginImmediateTransaction())
        return writeFailed();
    db.deleteCategory(id);
    QString summary = QStringLiteral("Deleted category '%1'").arg(stored);
    if (tagCount > 0)
        summary += QStringLiteral("; %1 %2 now uncategorized").arg(countOf(tagCount, "tag"), tagCount == 1 ? QStringLiteral("is") : QStringLiteral("are"));
    return commitOr(summary);
}

} // namespace

// --- Dispatch and parsing -------------------------------------------------------

// One shell argument of a multi-argument query, with OQL quotes added when it
// holds whitespace and none of its own: `-dark forest` → `-"dark forest"`,
// `album:Best of 2019` → `album:"Best of 2019"`. Anything else passes through.
QString quoteShellWord(const QString &part)
{
    const QString trimmed = part.trimmed();
    if (trimmed.isEmpty() || trimmed.contains(QLatin1Char('"')))
        return part;
    bool space = false;
    for (const QChar c : trimmed)
        if (c.isSpace()) { space = true; break; }
    if (!space)
        return part;
    // Keep a leading NOT and a predicate key outside the quotes.
    const int start = nameStart(trimmed);
    const QString name = trimmed.mid(start).trimmed();
    if (name.isEmpty())
        return part;
    return trimmed.left(start) + QLatin1Char('"') + name + QLatin1Char('"');
}

bool isSubcommand(const QString &arg)
{
    return commandFor(arg) != Command::None;
}

bool isHeadless(Command c)
{
    return c == Command::Query || c == Command::Tags || c == Command::Albums || c == Command::Categories
        || c == Command::Predicates || c == Command::Completion || c == Command::Folders
        || c == Command::Tag || c == Command::Untag || c == Command::Categorize || c == Command::Uncategorize
        || c == Command::Category;
}

Command commandFor(const QString &arg)
{
    for (const CommandName &c : kCommands)
        if (arg == QLatin1String(c.name))
            return c.command;
    return Command::None;
}

Options parse(const QStringList &args)
{
    Options o;
    if (args.isEmpty())
        return o;
    o.command = commandFor(args.first());
    if (o.command == Command::None)
        return o;

    // Long options are recognised anywhere before `--`, even after the query
    // has started, so `query beach --count` works; an unknown `--long` argument
    // is a usage error rather than silently part of the query. Short options
    // (-0, -h) count only before the query, because `-0` is valid OQL (NOT the
    // tag "0") and `-people` starts a query. After `--` everything is query text.
    // For tag and untag there is no query text: a bare word is a tag until
    // --paths, and a photo path from then on (`-` meaning stdin), so short
    // options count anywhere on the line.
    const bool write = o.command == Command::Tag || o.command == Command::Untag;
    // categorize / uncategorize: bare words are tag names too, with no --paths.
    const bool tagWords = write || o.command == Command::Categorize || o.command == Command::Uncategorize;
    // category: the bare words are the sub-verb and its names.
    const bool categoryCmd = o.command == Command::Category;
    QStringList queryParts;
    const auto word = [&](const QString &a) {
        if (categoryCmd)
            o.words.append(a);
        else if (!tagWords)
            queryParts.append(a);
        else if (!o.pathsGiven)
            o.tags.append(a);
        else if (a == QStringLiteral("-"))
            o.readStdin = true;
        else if (a.isEmpty())
            o.error = QStringLiteral("--paths needs a path"); // an empty word can name no photo
        else
            o.paths.append(a);
    };
    bool literal = false;
    bool colorGiven = false; // --color (category create only)
    int shapes = 0; // output shapes given (--count, --json, --jsonl, -0, --counts)
    for (int i = 1; i < args.size(); ++i) {
        const QString a = args.at(i);
        if (literal) {
            word(a);
            if (!o.error.isEmpty())
                return o;
            continue;
        }
        if (a == QStringLiteral("--")) {
            literal = true;
            continue;
        }
        const bool isLong = a.startsWith(QStringLiteral("--")) && a.size() > 2;
        const bool isShort = !isLong && (tagWords || categoryCmd || queryParts.isEmpty()) && a.startsWith(QLatin1Char('-')) && a.size() == 2;
        QString name, value;
        bool hasValue = false;
        if (isLong) {
            name = a.mid(2);
            const int eq = name.indexOf(QLatin1Char('='));
            if (eq >= 0) {
                value = name.mid(eq + 1);
                name = name.left(eq);
                hasValue = true;
            }
        } else if (isShort) {
            name = a.mid(1);
        }
        const OptionSpec *spec = name.isEmpty() ? nullptr : findOption(name, o.command);
        if (!spec) {
            if (isLong) {
                o.error = QStringLiteral("Unknown option %1 (put -- before the query if it is query text)").arg(a);
                return o;
            }
            word(a);
            if (!o.error.isEmpty())
                return o;
            continue;
        }
        if (spec->takesValue && !hasValue) {
            if (i + 1 >= args.size()) {
                o.error = QStringLiteral("Option --%1 needs a value").arg(QLatin1String(spec->name));
                return o;
            }
            value = args.at(++i);
        } else if (!spec->takesValue && hasValue) {
            o.error = QStringLiteral("Option --%1 takes no value").arg(QLatin1String(spec->name));
            return o;
        }

        const QLatin1String n(spec->name);
        if (n == QLatin1String("help")) {
            o.help = true;
        } else if (n == QLatin1String("library")) {
            if (value.isEmpty()) {
                o.error = QStringLiteral("--library needs a path");
                return o;
            }
            o.library = value;
        } else if (n == QLatin1String("count")) {
            o.output = Output::Count;
            ++shapes;
        } else if (n == QLatin1String("counts")) {
            o.output = Output::Counts;
            ++shapes;
        } else if (n == QLatin1String("tsv")) {
            o.output = Output::Tsv;
            ++shapes;
        } else if (n == QLatin1String("json")) {
            o.output = Output::Json;
            ++shapes;
        } else if (n == QLatin1String("jsonl")) {
            o.output = Output::Jsonl;
            ++shapes;
        } else if (n == QLatin1String("0")) {
            if (write) {
                o.nulInput = true;
            } else {
                o.output = Output::Nul;
                ++shapes;
            }
        } else if (n == QLatin1String("paths")) {
            o.pathsGiven = true;
            word(value);
            if (!o.error.isEmpty())
                return o;
        } else if (n == QLatin1String("query")) {
            if (value.trimmed().isEmpty()) {
                o.error = QStringLiteral("--query needs a query");
                return o;
            }
            o.query = value;
        } else if (n == QLatin1String("dry-run")) {
            o.dryRun = true;
        } else if (n == QLatin1String("no-create")) {
            o.noCreate = true;
        } else if (n == QLatin1String("category")) {
            if (value.simplified().isEmpty()) {
                o.error = QStringLiteral("--category needs a name");
                return o;
            }
            o.category = value;
        } else if (n == QLatin1String("color")) {
            bool ok = false;
            const int slot = value.toInt(&ok);
            if (!ok || slot < 0) {
                o.error = QStringLiteral("--color needs a slot number, 0 or more");
                return o;
            }
            o.colorSlot = slot;
            colorGiven = true;
        } else if (n == QLatin1String("force")) {
            o.force = true;
        } else if (n == QLatin1String("explain")) {
            o.explain = true;
        } else if (n == QLatin1String("strict")) {
            o.strict = true;
        } else if (n == QLatin1String("sort")) {
            if (value != QStringLiteral("name") && value != QStringLiteral("date") && value != QStringLiteral("tags")) {
                o.error = QStringLiteral("--sort takes name, date or tags, not \"%1\"").arg(value);
                return o;
            }
            o.sort = value;
        } else if (n == QLatin1String("reverse")) {
            o.reverse = true;
        } else if (n == QLatin1String("all-copies")) {
            o.allCopies = true;
        } else if (n == QLatin1String("include-disabled")) {
            o.includeDisabled = true;
        } else if (n == QLatin1String("folder")) {
            if (value.isEmpty()) {
                o.error = QStringLiteral("--folder needs a path");
                return o;
            }
            o.folders.append(value);
        } else if (n == QLatin1String("fullscreen")) {
            o.fullscreen = true;
        } else if (n == QLatin1String("interval")) {
            bool ok = false;
            const double secs = value.toDouble(&ok);
            if (!ok || secs <= 0) {
                o.error = QStringLiteral("--interval needs a number of seconds greater than 0, not \"%1\"").arg(value);
                return o;
            }
            o.intervalSecs = secs;
        } else if (n == QLatin1String("shuffle")) {
            o.shuffle = true;
        } else if (n == QLatin1String("shuffle-folders")) {
            o.shuffleFolders = true;
        } else if (n == QLatin1String("crossfade")) {
            o.crossfade = true;
        } else if (n == QLatin1String("start-random")) {
            o.startRandom = true;
        } else if (n == QLatin1String("loop-videos")) {
            o.loopVideos = true;
        }
    }
    if (o.help)
        return o;

    if (write) {
        const QString name = commandName(o.command);
        if (o.tags.isEmpty()) {
            o.error = QStringLiteral("%1 needs at least one tag name").arg(name);
            return o;
        }
        for (const QString &t : o.tags) {
            if (t.simplified().isEmpty()) {
                o.error = QStringLiteral("a tag name must not be blank");
                return o;
            }
        }
        if (o.pathsGiven && !o.query.isEmpty())
            o.error = QStringLiteral("%1 takes --paths or --query, not both").arg(name);
        else if (!o.pathsGiven && o.query.isEmpty())
            o.error = QStringLiteral("%1 needs --paths <path>... or --query <query>").arg(name);
        else if (o.nulInput && !o.readStdin)
            o.error = QStringLiteral("-0 needs --paths -");
        else if (o.query.isEmpty() && !o.folders.isEmpty())
            o.error = QStringLiteral("--folder needs --query");
        else if (o.query.isEmpty() && o.includeDisabled)
            o.error = QStringLiteral("--include-disabled needs --query");
        else if (o.query.isEmpty() && o.strict)
            o.error = QStringLiteral("--strict needs --query");
        return o;
    }
    if (categoryCmd) {
        if (o.words.isEmpty()) {
            o.error = QStringLiteral("category needs one of: create, rename, color, delete");
            return o;
        }
        o.verb = o.words.takeFirst();
        const int arity = o.verb == QStringLiteral("create") || o.verb == QStringLiteral("delete") ? 1
            : o.verb == QStringLiteral("rename") || o.verb == QStringLiteral("color") ? 2 : 0;
        if (arity == 0) {
            o.error = QStringLiteral("category needs one of: create, rename, color, delete");
            return o;
        }
        if (o.words.size() != arity) {
            o.error = o.verb == QStringLiteral("create") ? QStringLiteral("category create takes a name")
                : o.verb == QStringLiteral("delete") ? QStringLiteral("category delete takes a name")
                : o.verb == QStringLiteral("rename") ? QStringLiteral("category rename takes a name and a new name")
                : QStringLiteral("category color takes a name and a slot number");
            return o;
        }
        if (o.verb == QStringLiteral("color")) {
            bool ok = false;
            const int slot = o.words.last().toInt(&ok);
            if (!ok || slot < 0) {
                o.error = QStringLiteral("category color needs a slot number, 0 or more");
                return o;
            }
            o.colorSlot = slot;
            o.words.removeLast();
        }
        for (const QString &w : o.words) {
            if (w.simplified().isEmpty()) {
                o.error = QStringLiteral("a category name must not be blank");
                return o;
            }
        }
        if (colorGiven && o.verb != QStringLiteral("create"))
            o.error = QStringLiteral("--color needs category create");
        else if (o.force && o.verb != QStringLiteral("delete"))
            o.error = QStringLiteral("--force needs category delete");
        return o;
    }
    if (tagWords) { // categorize, uncategorize
        const QString name = commandName(o.command);
        if (o.tags.isEmpty()) {
            o.error = QStringLiteral("%1 needs at least one tag name").arg(name);
            return o;
        }
        for (const QString &t : o.tags) {
            if (t.simplified().isEmpty()) {
                o.error = QStringLiteral("a tag name must not be blank");
                return o;
            }
        }
        if (o.command == Command::Categorize && o.category.isEmpty())
            o.error = QStringLiteral("categorize needs --category <name>");
        return o;
    }

    // Only one output shape makes sense at a time.
    if (shapes > 1) {
        o.error = o.command == Command::Query
            ? QStringLiteral("--count, --json, --jsonl and -0 are mutually exclusive")
            : QStringLiteral("--counts, --tsv, --json and --jsonl are mutually exclusive");
        return o;
    }

    // `completion` takes the shell's name instead of a query.
    if (o.command == Command::Completion) {
        if (queryParts.size() != 1 || completionScript(queryParts.first()).isEmpty())
            o.error = QStringLiteral("completion takes one of zsh, bash or fish");
        else
            o.shell = queryParts.first();
        return o;
    }
    // `predicates` lists the keys, or with `is` that key's values.
    if (o.command == Command::Predicates) {
        if (queryParts.size() == 1 && queryParts.first() == oql::syntax::kIsKey)
            o.predicateKey = queryParts.first();
        else if (!queryParts.isEmpty())
            o.error = QStringLiteral("predicates takes no argument, or is");
        return o;
    }
    // An unquoted query the shell split arrives as several arguments. Among
    // several, an argument that still contains whitespace was quoted in the shell
    // ("dark forest"), and the shell has already eaten those quotes — so quote
    // it in OQL, or the parser would see a bare run of words and guess. A lone
    // argument is the whole query as typed.
    if (queryParts.size() > 1)
        for (QString &part : queryParts)
            part = quoteShellWord(part);
    o.query = queryParts.join(QLatin1Char(' ')).trimmed();
    if (takesQuery(o.command) && o.query.isEmpty())
        o.error = QStringLiteral("%1 needs a query").arg(commandName(o.command));
    else if (!takesQuery(o.command) && !o.query.isEmpty())
        o.error = QStringLiteral("%1 takes no arguments").arg(commandName(o.command));
    return o;
}

QString usage(Command command)
{
    QString s;
    QTextStream ts(&s);
    if (command == Command::None) {
        ts << "Usage: omapic [files...]                    the gallery, or a viewer when given files\n"
              "       omapic query [options] '<query>'     list the photos matching an OQL query\n"
              "       omapic tags | albums | categories    list names, one per line\n"
              "       omapic predicates [is]               list the query predicates (is: values)\n"
              "       omapic folders                       list the library's root folders\n"
              "       omapic tag | untag <tag>... --paths <path>...  apply or remove tags (or --query)\n"
              "       omapic categorize <tag>... --category <name>  put tags in a category\n"
              "       omapic uncategorize <tag>...                 take tags out of their category\n"
              "       omapic category create|rename|color|delete ... manage the categories\n"
              "       omapic view [options] '<query>'      open the matches in the viewer\n"
              "       omapic slideshow [options] '<query>' play the matches as a slideshow\n"
              "       omapic completion zsh|bash|fish      print a shell completion script\n"
              "\n"
              "Subcommands win over file arguments: open a file named \"query\" with\n"
              "`omapic ./query` or `omapic -- query`. Long options go anywhere before `--`\n"
              "(`omapic query beach --count`); short ones (-0, -h) only before the query, so\n"
              "`omapic query -people` is a query. Everything after `--` is query text. Run\n"
              "`omapic <subcommand> --help` for its options. Exit codes: 0 matches, 1 no\n"
              "matches, 2 usage or query error, 3 the library could not be opened.\n";
        return s;
    }
    const QString name = commandName(command);
    ts << "Usage: omapic " << name;
    bool any = false;
    for (const OptionSpec &o : kOptions)
        if ((o.scope & (1u << int(command))) && QLatin1String(o.name) != QLatin1String("help"))
            any = true;
    if (any)
        ts << " [options]";
    if (takesQuery(command))
        ts << " '<query>'";
    else if (command == Command::Tag || command == Command::Untag)
        ts << " <tag>... --paths <path>...|- | --query '<query>'";
    else if (command == Command::Categorize)
        ts << " <tag>... --category <name>";
    else if (command == Command::Uncategorize)
        ts << " <tag>...";
    else if (command == Command::Category)
        ts << " create <name> | rename <name> <new-name> | color <name> <slot> | delete <name>";
    else if (command == Command::Completion)
        ts << " zsh|bash|fish";
    else if (command == Command::Predicates)
        ts << " [is]";
    ts << "\n";
    switch (command) {
    case Command::Query:
        ts << "List the photos matching an OQL query, one path per line, in the gallery's\n"
              "flat-view order. Duplicate copies, disabled folders and files missing from\n"
              "disk are left out unless asked for.\n";
        break;
    case Command::Tags:
    case Command::Albums:
    case Command::Categories:
        ts << (command == Command::Tags ? "List every tag name, one per line, for discovery and completion.\n"
               : command == Command::Albums ? "List every album and smart album name, one per line.\n"
                                            : "List every tag category name, one per line.\n")
           << "Counts (--counts, --json, --jsonl) use query's default scope: one copy per\n"
              "content, enabled folders, files on disk.\n";
        break;
    case Command::Predicates:
        ts << "List the query predicate keys (album:, cat:, is:), or with `is` the values\n"
              "is: takes, one per line; --tsv adds a description. The completion scripts\n"
              "fetch these as you type, so they never go stale. No library is read.\n";
        break;
    case Command::Folders:
        ts << "List the library's root folders, one path per line, enabled or not. Counts\n"
              "(--counts, --tsv, --json, --jsonl) are every photo under the folder, as\n"
              "Settings > Library shows them.\n";
        break;
    case Command::Tag:
    case Command::Untag:
        ts << (command == Command::Tag ? "Apply every tag named to every selected photo, exactly as the gallery would:\n"
                                       : "Remove every tag named from every selected photo, exactly as the gallery would:\n")
           << "every copy of the same content, tag rules included. The bare words before\n"
              "--paths are the tags; the photos are the words after it (- reads paths from\n"
              "stdin), or the matches of --query. Nothing is written unless every path and\n"
              "tag name is valid. The gallery shows the change after its next rescan or restart.\n";
        break;
    case Command::Categorize:
        ts << "Put every tag named in the category, as the gallery's tag manager does: a tag\n"
              "has one category, so one already elsewhere moves. The category and any tag\n"
              "that does not exist yet are created unless --no-create. Nothing is written\n"
              "unless every name is valid.\n"
              "The gallery shows the change after its next rescan or restart.\n";
        break;
    case Command::Uncategorize:
        ts << "Take every tag named out of its category (the category itself stays). Nothing\n"
              "is written unless every name is valid.\n"
              "The gallery shows the change after its next rescan or restart.\n";
        break;
    case Command::Category:
        ts << "Manage the tag categories: create one (the colour slot indexes the theme's\n"
              "palette; `omapic categories --tsv` shows each category's slot), rename or\n"
              "recolour one, or delete one, which refuses a category that still holds tags\n"
              "unless --force uncategorizes them first. The two reserved categories are never\n"
              "touched.\n"
              "The gallery shows the change after its next rescan or restart.\n";
        break;
    case Command::View: ts << "Open the matching photos in the viewer.\n"; break;
    case Command::Slideshow:
        ts << "Play the matching photos as a slideshow: 4 seconds per photo, in order, with\n"
              "cuts between them, unless a flag says otherwise. The gallery's saved slideshow\n"
              "settings are not consulted.\n";
        break;
    case Command::Completion:
        ts << "Print a completion script for the shell to stdout; see the README for where\n"
              "to install it. The script completes subcommands, options and query words\n"
              "(tags, album: and cat: names, is: values), fetching the names from omapic\n"
              "itself as you type.\n";
        break;
    case Command::None: break;
    }
    if (any) {
        ts << "\nOptions:\n";
        for (const OptionSpec &o : kOptions) {
            if (!(o.scope & (1u << int(command))))
                continue;
            // `-0`, `-h, --help`, or `--name`.
            QString flag = QStringLiteral("  ");
            const QLatin1String longName(o.name);
            if (o.shortName && longName.size() == 1)
                flag += QStringLiteral("-%1").arg(QLatin1Char(o.shortName));
            else if (o.shortName)
                flag += QStringLiteral("-%1, --%2").arg(QLatin1Char(o.shortName)).arg(longName);
            else
                flag += QStringLiteral("--%1").arg(longName);
            if (o.takesValue)
                flag += QStringLiteral(" <%1>").arg(QLatin1String(o.valueName));
            ts << flag.leftJustified(28) << QLatin1String(o.help) << '\n';
        }
    }
    if (takesQuery(command))
        ts << "\nThe query language: `a b` AND, `a | b` OR, `-a` NOT, `( )` groups, \"...\" quotes a\n"
              "name, is:fav, is:untagged, is:photo, is:video, is:portrait, is:landscape,\n"
              "is:square, album:<name>, cat:<name>. NOT binds tightest, then OR, then AND.\n"
              "See the README for the full description.\n";
    return s;
}

QVector<OptionInfo> optionsFor(Command command)
{
    QVector<OptionInfo> out;
    for (const OptionSpec &o : kOptions) {
        if (!(o.scope & (1u << int(command))))
            continue;
        OptionInfo info;
        info.name = QLatin1String(o.name);
        info.shortName = o.shortName ? QLatin1Char(o.shortName) : QChar();
        info.takesValue = o.takesValue;
        info.valueName = QLatin1String(o.valueName);
        info.help = QLatin1String(o.help);
        out.append(info);
    }
    return out;
}

QString defaultDatabasePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/omapic/library.db");
}

QString libraryPath(const Options &opts)
{
    if (!opts.library.isEmpty())
        return opts.library;
    const QString env = qEnvironmentVariable(kLibraryEnv);
    if (!env.isEmpty())
        return env;
    return defaultDatabasePath();
}

// --- Commands -------------------------------------------------------------------

int runHeadless(const Options &opts, QTextStream &out, QTextStream &err, QIODevice *in)
{
    if (!opts.error.isEmpty()) {
        err << "omapic: " << opts.error << '\n' << usage(opts.command);
        return kExitUsage;
    }
    if (opts.help) {
        out << usage(opts.command);
        return kExitMatches;
    }
    if (opts.command == Command::Completion) {
        out << completionScript(opts.shell);
        return kExitMatches;
    }
    if (opts.command == Command::Predicates)
        return runPredicates(opts, out);
    const bool write = opts.command == Command::Tag || opts.command == Command::Untag;
    const bool categorizing = opts.command == Command::Categorize || opts.command == Command::Uncategorize;
    const bool managing = opts.command == Command::Category;
    Database db;
    const int opened = openLibrary(db, opts, err, write || categorizing || managing);
    if (opened != kExitMatches)
        return opened;
    if (write)
        return runWrite(opts, db, in, out, err);
    if (categorizing)
        return runCategorize(opts, db, out, err);
    if (managing)
        return runCategory(opts, db, out, err);
    if (opts.command == Command::Folders)
        return runFolders(opts, db, out);
    QStringList scope;
    const int scoped = resolveFolders(opts, db, err, scope);
    if (scoped != kExitMatches)
        return scoped;

    if (opts.command != Command::Query)
        return runNameList(opts, db, scope, out);

    Parsed q;
    if (parseQuery(opts, db, err, q) != kExitMatches)
        return kExitUsage;
    if (opts.explain) {
        // How the query was read; whether anything matches is beside the point.
        out << q.canonical << '\n';
        return kExitMatches;
    }
    Resolved r;
    const int code = resolveQuery(opts, db, q.tree, scope, err, r);
    switch (opts.output) {
    case Output::Count:
        out << r.photos.size() << '\n';
        break;
    case Output::Json:
    case Output::Jsonl: {
        QVector<QJsonObject> objects;
        for (const Photo &p : r.photos)
            objects.append(photoJson(p));
        printJson(objects, opts.output, out);
        break;
    }
    case Output::Nul:
        for (const Photo &p : r.photos)
            out << p.path << QChar(u'\0');
        break;
    default:
        for (const Photo &p : r.photos)
            out << p.path << '\n';
        break;
    }
    return code;
}

int resolveMedia(const Options &opts, QList<QUrl> &urls, QTextStream &err)
{
    if (!opts.error.isEmpty()) {
        err << "omapic: " << opts.error << '\n' << usage(opts.command);
        return kExitUsage;
    }
    Database db;
    const int opened = openLibrary(db, opts, err);
    if (opened != kExitMatches)
        return opened;
    QStringList scope;
    const int scoped = resolveFolders(opts, db, err, scope);
    if (scoped != kExitMatches)
        return scoped;
    Parsed q;
    if (parseQuery(opts, db, err, q) != kExitMatches)
        return kExitUsage;
    Resolved r;
    const int code = resolveQuery(opts, db, q.tree, scope, err, r);
    if (code != kExitMatches) {
        if (code == kExitNoMatches)
            err << "omapic: nothing matches " << q.canonical << '\n';
        return code;
    }
    for (const Photo &p : r.photos)
        urls.append(QUrl::fromLocalFile(p.path));
    return kExitMatches;
}

SlideshowSettings slideshowSettings(const Options &opts)
{
    SlideshowSettings s;
    s.intervalMs = std::max(1, int(opts.intervalSecs * 1000.0 + 0.5));
    s.shuffle = opts.shuffle;
    s.shuffleFolders = opts.shuffleFolders;
    s.fade = opts.crossfade;
    s.randomStart = opts.startRandom;
    s.loop = opts.loopVideos;
    return s;
}

int orderPlaylist(QList<QUrl> &urls, const SlideshowSettings &s, quint32 seed)
{
    if (urls.isEmpty())
        return 0;
    QRandomGenerator local(seed);
    QRandomGenerator *rng = seed ? &local : QRandomGenerator::global();
    auto shuffleRange = [&](QList<QUrl> &list) {
        for (int i = list.size() - 1; i > 0; --i)
            list.swapItemsAt(i, int(rng->bounded(i + 1)));
    };
    if (s.shuffleFolders) {
        // Group by containing folder (keeping each folder's order, or shuffling
        // within it when shuffle is on too) and visit the folders in random order.
        QStringList folders;
        QHash<QString, QList<QUrl>> byFolder;
        for (const QUrl &u : urls) {
            const QString p = u.toLocalFile();
            const QString dir = p.left(p.lastIndexOf(QLatin1Char('/')));
            if (!byFolder.contains(dir))
                folders.append(dir);
            byFolder[dir].append(u);
        }
        for (int i = folders.size() - 1; i > 0; --i)
            folders.swapItemsAt(i, int(rng->bounded(i + 1)));
        urls.clear();
        for (const QString &dir : folders) {
            QList<QUrl> &group = byFolder[dir];
            if (s.shuffle)
                shuffleRange(group);
            urls += group;
        }
        return 0;
    }
    if (s.shuffle) {
        shuffleRange(urls);
        return 0;
    }
    if (s.randomStart)
        return int(rng->bounded(urls.size()));
    return 0;
}

} // namespace cli
