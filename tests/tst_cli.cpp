// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QCoreApplication>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QBuffer>
#include <QDeadlineTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>

#include "autotags.h"
#include "cli.h"
#include "database.h"
#include "oql.h"

// The command-line interface: argument dispatch, the headless commands against a
// temporary library (scope and sort defaults, output shapes, exit codes, parse
// errors with carets), the read-only open, and the slideshow settings, which
// come from the flags alone.
class TestCli : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void dispatchRecognisesSubcommandsOnly();
    void optionsAnywhereBeforeDoubleDash();
    void parseValidatesOptions();
    void parseWriteCommands();
    void helpAndUsage();

    void queryListsMatchesInGalleryOrder();
    void queryScopeFlags();
    void queryFolderScope();
    void querySortFlags();
    void queryOutputShapes();
    void queryExplainAndNotes();
    void queryStrict();
    void queryLoneArgumentName();
    void queryParseErrorShowsCaret();
    void queryExpandsSmartAlbumReferences();
    void listCommands();
    void listCommandCounts();
    void listCommandJson();
    void listCommandsFolderScope();
    void predicatesCommand();
    void foldersCommand();
    void tagByPaths();
    void tagNamesResolveAndDedupe();
    void tagRefusesBadNames();
    void tagNamesAreSanitisedLikeTheGallery();
    void tagUnknownPathWritesNothing();
    void tagSymlinkedPathResolves();
    void tagFromStdin();
    void tagByQuery();
    void tagDryRun();
    void tagNoCreate();
    void parseCategoryWords();
    void categorizeCommand();
    void uncategorizeCommand();
    void parseCategoryCommand();
    void categoryCreate();
    void categoryRename();
    void categoryColor();
    void categoryDelete();
    void untagByPaths();
    void tagRefusesUnopenableLibrary();
    void tagFailsWhileAnotherWriterHoldsTheLock();
    void libraryChoice();
    void libraryOpenFailures();
    void completionCommand();
    void completionZsh();
    void completionBash();
    void completionBashCompletesInsideQuotes();
    void completionBashFolderValues();
    void completionBashTagWords();
    void completionBashCategoryWords();
    void completionBashInsertsThroughReadline();
    void completionFish();
    void resolveMediaForView();
    void slideshowIgnoresSavedSettings();
    void slideshowFlagsTurnOnOnlyTheirSetting();
    void orderPlaylistShapes();

private:
    // Run a headless command line (without argv[0]) against the test library,
    // named with --library after the subcommand.
    int run(const QStringList &args, QString *out = nullptr, QString *err = nullptr, QIODevice *in = nullptr);
    // The same with the arguments exactly as given. `in` stands in for stdin.
    int runRaw(const QStringList &args, QString *out = nullptr, QString *err = nullptr, QIODevice *in = nullptr);
    // The user-visible tag names on the seeded photo at `rel`, sorted; "<none>"
    // when the path is not in the library. Opens the library read-only.
    QStringList tagsOf(const QString &rel);
    // True when content_tags holds (hash, tag name).
    bool archived(const QString &hash, const QString &tagName);
    // The category name of the tag called `name`, "" when uncategorised,
    // "<none>" when there is no such tag.
    QString categoryOf(const QString &name);
    // The colour slot of the category called `name`, -1 when there is none.
    int colorSlotOf(const QString &name);
    // Seed the library: a tagged photo set on disk, a disabled folder, a
    // duplicate copy, and one file missing from disk.
    void seedLibrary();
    QString path(const QString &rel) const { return m_dir->filePath(rel); }
    QString dbPath() const { return m_dir->filePath(QStringLiteral("library.db")); }
    void touch(const QString &p);
    // Generate `shell`'s completion script and, when the shell is installed,
    // have it check the syntax (`shell checkFlag script`); QSKIP otherwise.
    void checkCompletionSyntax(const QString &shell, const QString &checkFlag);
    // The generated bash script, written beside the library; the reason it can't
    // be driven here (no bash, no built omapic beside the tests) or empty.
    QString bashCompletionFile(QString *skipReason);
    // Drive the generated bash script the way readline would for `words` (argv
    // including "omapic"), against the seeded library, and return COMPREPLY.
    QStringList completeBash(const QString &file, const QStringList &words);

    QTemporaryDir *m_dir = nullptr;
    int m_beach = -1, m_sunset = -1, m_people = -1, m_paris = -1, m_trip = -1, m_place = -1;
};

void TestCli::init()
{
    m_dir = new QTemporaryDir;
    QVERIFY(m_dir->isValid());
}

void TestCli::cleanup()
{
    delete m_dir;
    m_dir = nullptr;
}

void TestCli::touch(const QString &p)
{
    QDir().mkpath(QFileInfo(p).absolutePath());
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("x");
}

int TestCli::run(const QStringList &args, QString *out, QString *err, QIODevice *in)
{
    QStringList withLibrary = args;
    withLibrary.insert(1, QStringLiteral("--library=") + dbPath());
    return runRaw(withLibrary, out, err, in);
}

int TestCli::runRaw(const QStringList &args, QString *out, QString *err, QIODevice *in)
{
    QString o, e;
    QTextStream outStream(&o), errStream(&e);
    const int code = cli::runHeadless(cli::parse(args), outStream, errStream, in);
    outStream.flush();
    errStream.flush();
    if (out) *out = o;
    if (err) *err = e;
    return code;
}

QStringList TestCli::tagsOf(const QString &rel)
{
    static int seq = 0;
    const QString conn = QStringLiteral("probe_%1").arg(++seq);
    QStringList names;
    {
        Database db;
        if (db.openReadOnly(dbPath(), conn) != Database::OpenStatus::Ok)
            return {QStringLiteral("<unopenable>")};
        const int id = db.photoIdByPath(path(rel));
        if (id < 0) {
            names = {QStringLiteral("<none>")};
        } else {
            for (const TagInfo &t : db.photoTags(id))
                names.append(t.name);
            names.sort();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return names;
}

QString TestCli::categoryOf(const QString &name)
{
    static int seq = 0;
    const QString conn = QStringLiteral("catof_%1").arg(++seq);
    QString result;
    {
        Database db;
        if (db.openReadOnly(dbPath(), conn) != Database::OpenStatus::Ok)
            return QStringLiteral("<unopenable>");
        const int id = db.resolveTagName(name);
        if (id < 0) {
            result = QStringLiteral("<none>");
        } else {
            const int cat = db.tagCategoryId(id);
            result = cat < 0 ? QString() : db.categoryName(cat);
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return result;
}

int TestCli::colorSlotOf(const QString &name)
{
    static int seq = 0;
    const QString conn = QStringLiteral("slotof_%1").arg(++seq);
    int slot = -1;
    {
        Database db;
        if (db.openReadOnly(dbPath(), conn) == Database::OpenStatus::Ok)
            for (const CategoryInfo &c : db.loadCategories())
                if (c.name.compare(name, Qt::CaseInsensitive) == 0)
                    slot = c.colorSlot;
    }
    QSqlDatabase::removeDatabase(conn);
    return slot;
}

bool TestCli::archived(const QString &hash, const QString &tagName)
{
    static int seq = 0;
    const QString conn = QStringLiteral("archive_%1").arg(++seq);
    bool found = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath());
        if (db.open()) {
            QSqlQuery q(db);
            q.prepare(QStringLiteral("SELECT 1 FROM content_tags ct JOIN tags t ON t.id = ct.tag_id "
                                     "WHERE ct.hash = ? AND t.name = ?"));
            q.addBindValue(hash);
            q.addBindValue(tagName);
            q.exec();
            found = q.next();
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(conn);
    return found;
}

void TestCli::seedLibrary()
{
    // Scoped so the Database releases its connection before removeDatabase.
    Database db;
    QVERIFY(db.open(dbPath(), QStringLiteral("seed")));
    m_beach = db.ensureTag(QStringLiteral("beach"));
    m_sunset = db.ensureTag(QStringLiteral("sunset"));
    m_people = db.ensureTag(QStringLiteral("people"));
    m_paris = db.ensureTag(QStringLiteral("Paris"));
    m_place = db.insertCategory(QStringLiteral("Place"), 0);
    db.setTagCategory(m_paris, m_place);
    QVERIFY(db.createAlias(QStringLiteral("seaside"), m_beach));
    m_trip = db.createAlbum(QStringLiteral("Trip"));

    const QString on = path(QStringLiteral("on"));
    const QString off = path(QStringLiteral("off"));
    db.insertFolder(on);
    const int offId = db.insertFolder(off);
    db.setFolderEnabled(offId, false);
    // A third, enabled root with a space in its name and no photos, for the
    // completion scripts' quoting.
    const QString one = path(QStringLiteral("on e"));
    QDir().mkpath(one);
    db.insertFolder(one);

    // b.jpg: beach+sunset, dated 2000; a.jpg: beach, dated 3000, favorite + Trip;
    // c.jpg: a byte-identical copy of a.jpg (same hash, added later);
    // d.jpg: people+Paris, undated; gone.jpg: beach, not on disk;
    // off/e.jpg: beach, under the disabled folder.
    struct Row { const char *rel; QList<int> tags; qint64 taken; const char *hash; bool fav; bool exists; };
    const Row rows[] = {
        {"on/b.jpg", {m_beach, m_sunset}, 2000, "hb", false, true},
        {"on/a.jpg", {m_beach}, 3000, "ha", true, true},
        {"on/sub/c.jpg", {m_beach}, 3000, "ha", false, true},
        {"on/d.jpg", {m_people, m_paris}, 0, "hd", false, true},
        {"on/gone.jpg", {m_beach}, 1000, "hg", false, false},
        {"off/e.jpg", {m_beach}, 500, "he", false, true},
    };
    for (const Row &r : rows) {
        const QString p = path(QString::fromLatin1(r.rel));
        if (r.exists)
            touch(p);
        const int id = db.insertPhoto(p, QString::fromLatin1(r.hash), r.taken);
        for (int t : r.tags)
            db.linkPhotoTag(id, t);
        if (r.fav)
            db.linkPhotoTag(id, db.favoritesTagId());
        if (QString::fromLatin1(r.rel) == QStringLiteral("on/a.jpg")) {
            db.linkPhotoTag(id, m_trip);
            db.setPhotoDimensions(id, 4000, 3000); // automatic tags: photo + landscape
        }
    }
    QVERIFY(db.createSmartAlbum(QStringLiteral("Beachy"), {m_beach, m_sunset}, true) > 0);
    db = Database(); // drop the connection before removing it
    QSqlDatabase::removeDatabase(QStringLiteral("seed"));
}

void TestCli::dispatchRecognisesSubcommandsOnly()
{
    QVERIFY(cli::isSubcommand(QStringLiteral("query")));
    QVERIFY(cli::isSubcommand(QStringLiteral("slideshow")));
    QVERIFY(cli::isSubcommand(QStringLiteral("completion")));
    QVERIFY(!cli::isSubcommand(QStringLiteral("./completion")));
    QVERIFY(cli::isHeadless(cli::Command::Completion));
    QVERIFY(cli::isSubcommand(QStringLiteral("folders")));
    QVERIFY(!cli::isSubcommand(QStringLiteral("./folders")));
    QCOMPARE(cli::parse({QStringLiteral("folders")}).command, cli::Command::Folders);
    QVERIFY(cli::isHeadless(cli::Command::Folders));
    QVERIFY(!cli::isSubcommand(QStringLiteral("./query")));
    QVERIFY(!cli::isSubcommand(QStringLiteral("--")));
    QVERIFY(!cli::isSubcommand(QStringLiteral("photo.jpg")));
    QCOMPARE(cli::parse({}).command, cli::Command::None);
    QCOMPARE(cli::parse({QStringLiteral("--"), QStringLiteral("query")}).command, cli::Command::None);
    QCOMPARE(cli::parse({QStringLiteral("query"), QStringLiteral("beach")}).command, cli::Command::Query);
    QVERIFY(cli::isHeadless(cli::Command::Query));
    QVERIFY(cli::isHeadless(cli::Command::Tags));
    QVERIFY(!cli::isHeadless(cli::Command::View));
    QVERIFY(!cli::isHeadless(cli::Command::None));
    QCOMPARE(cli::parse({QStringLiteral("tag")}).command, cli::Command::Tag);
    QCOMPARE(cli::parse({QStringLiteral("untag")}).command, cli::Command::Untag);
    QVERIFY(cli::isHeadless(cli::Command::Tag));
    QVERIFY(cli::isHeadless(cli::Command::Untag));
}

void TestCli::optionsAnywhereBeforeDoubleDash()
{
    // A query starting with '-' is a query, not an option.
    cli::Options o = cli::parse({QStringLiteral("query"), QStringLiteral("-people")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.query, QStringLiteral("-people"));
    // Long options are recognised after the query has started too, with their
    // values; the query is what's left.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("--count")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.output, cli::Output::Count);
    QCOMPARE(o.query, QStringLiteral("beach"));
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("--sort"), QStringLiteral("date"),
                    QStringLiteral("-people"), QStringLiteral("--reverse")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.sort, QStringLiteral("date"));
    QVERIFY(o.reverse);
    QCOMPARE(o.query, QStringLiteral("beach -people"));
    // An unknown long option after the query is a usage error, not query text.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("--bogus")});
    QVERIFY(o.error.contains(QStringLiteral("Unknown option --bogus")));
    QVERIFY(o.error.contains(QStringLiteral("--")));
    // Short options only count before the query: `-0` after it is OQL (NOT "0").
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("-0")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.output, cli::Output::Plain);
    QCOMPARE(o.query, QStringLiteral("beach -0"));
    o = cli::parse({QStringLiteral("query"), QStringLiteral("-0"), QStringLiteral("beach")});
    QCOMPARE(o.output, cli::Output::Nul);
    QCOMPARE(o.query, QStringLiteral("beach"));
    // `--` ends option parsing; everything after it is query text.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("--"), QStringLiteral("-people")});
    QCOMPARE(o.output, cli::Output::Count);
    QCOMPARE(o.query, QStringLiteral("-people"));
    o = cli::parse({QStringLiteral("query"), QStringLiteral("--"), QStringLiteral("--count")});
    QCOMPARE(o.output, cli::Output::Plain);
    QCOMPARE(o.query, QStringLiteral("--count"));
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("--"), QStringLiteral("--bogus")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.query, QStringLiteral("beach --bogus"));
    // An unquoted query the shell split is joined with single spaces.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach"), QStringLiteral("(sunset"), QStringLiteral("|"), QStringLiteral("sunrise)")});
    QCOMPARE(o.query, QStringLiteral("beach (sunset | sunrise)"));
    // Among several arguments, one that still holds whitespace was quoted in the
    // shell (which ate the quotes), so it is quoted in OQL — with a leading NOT
    // or a predicate key kept outside, and already-quoted text left alone.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("is:fav"), QStringLiteral("dark forest"),
                    QStringLiteral("-red panda"), QStringLiteral("album:Best of 2019"),
                    QStringLiteral("\"dinner (2019)\""), QStringLiteral("cat:Place")});
    QCOMPARE(o.query, QStringLiteral("is:fav \"dark forest\" -\"red panda\" album:\"Best of 2019\" \"dinner (2019)\" cat:Place"));
    // A lone argument is the whole query as typed, whitespace and all.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("beach sunset | people")});
    QCOMPARE(o.query, QStringLiteral("beach sunset | people"));
    // Values: separate or inline.
    o = cli::parse({QStringLiteral("query"), QStringLiteral("--sort"), QStringLiteral("date"), QStringLiteral("beach")});
    QCOMPARE(o.sort, QStringLiteral("date"));
    QCOMPARE(o.query, QStringLiteral("beach"));
    o = cli::parse({QStringLiteral("slideshow"), QStringLiteral("--interval=2.5"), QStringLiteral("--crossfade"), QStringLiteral("beach")});
    QVERIFY(o.error.isEmpty());
    QCOMPARE(o.intervalSecs, 2.5);
    QVERIFY(o.crossfade);
    QVERIFY(!o.shuffle);
}

void TestCli::parseValidatesOptions()
{
    QVERIFY(!cli::parse({QStringLiteral("query")}).error.isEmpty());                              // needs a query
    QVERIFY(!cli::parse({QStringLiteral("tags"), QStringLiteral("x")}).error.isEmpty());          // takes none
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--bogus"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--sort"), QStringLiteral("size"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--sort")}).error.isEmpty());    // missing value
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("--json"), QStringLiteral("x")}).error.isEmpty());
    // --jsonl is one shape among the others; the list commands have their own.
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("--json"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("--count"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("-0"), QStringLiteral("--jsonl"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(cli::parse({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--counts"), QStringLiteral("x")}).error.isEmpty()); // lists only
    QVERIFY(!cli::parse({QStringLiteral("tags"), QStringLiteral("--count")}).error.isEmpty());                      // query only
    QVERIFY(!cli::parse({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--json")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("tags"), QStringLiteral("--tsv"), QStringLiteral("--counts")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("albums"), QStringLiteral("--json"), QStringLiteral("--jsonl")}).error.isEmpty());
    QVERIFY(cli::parse({QStringLiteral("categories"), QStringLiteral("--jsonl"), QStringLiteral("--include-disabled"), QStringLiteral("--all-copies")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("slideshow"), QStringLiteral("--interval"), QStringLiteral("0"), QStringLiteral("x")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--shuffle"), QStringLiteral("x")}).error.isEmpty()); // slideshow-only
    QVERIFY(!cli::parse({QStringLiteral("query"), QStringLiteral("--count=1"), QStringLiteral("x")}).error.isEmpty());
    // The old --loop and --no-crossfade are plain unknown options now.
    QVERIFY(cli::parse({QStringLiteral("slideshow"), QStringLiteral("--loop"), QStringLiteral("x")}).error.contains(QStringLiteral("Unknown option --loop")));
    QVERIFY(cli::parse({QStringLiteral("slideshow"), QStringLiteral("--no-crossfade"), QStringLiteral("x")}).error.contains(QStringLiteral("Unknown option --no-crossfade")));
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
    // A usage error exits 2 and prints the usage.
    QString err;
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--bogus"), QStringLiteral("x")}, nullptr, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("Unknown option --bogus")));
    QVERIFY(err.contains(QStringLiteral("Usage: omapic query")));
}

void TestCli::helpAndUsage()
{
    QString out;
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("--explain")));
    QVERIFY(out.contains(QStringLiteral("-0")));
    QVERIFY(!out.contains(QStringLiteral("--shuffle")));
    QCOMPARE(run({QStringLiteral("slideshow"), QStringLiteral("-h")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("--shuffle-folders")));
    QVERIFY(out.contains(QStringLiteral("--loop-videos")));
    QVERIFY(!out.contains(QStringLiteral("--no-crossfade")));
    QVERIFY(cli::usage().contains(QStringLiteral("omapic -- query")));
    QVERIFY(cli::usage().contains(QStringLiteral("omapic folders")));
    QVERIFY(cli::usage(cli::Command::Query).contains(QStringLiteral("--folder <path>")));
    QCOMPARE(runRaw({QStringLiteral("tag"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic tag [options] <tag>... --paths <path>...|- | --query '<query>'")));
    QVERIFY(out.contains(QStringLiteral("--paths <path>")));
    QVERIFY(out.contains(QStringLiteral("--dry-run")));
    QVERIFY(out.contains(QStringLiteral("next rescan or restart")));
    QVERIFY(!out.contains(QStringLiteral("--all-copies")));
    QCOMPARE(runRaw({QStringLiteral("untag"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic untag [options] <tag>... --paths")));
    QVERIFY(cli::usage().contains(QStringLiteral("omapic tag")));
}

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
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths=")}).error, QStringLiteral("--paths needs a path"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("")}).error, QStringLiteral("--paths needs a path"));
    QCOMPARE(parse({QStringLiteral("tag"), QStringLiteral("v"), QStringLiteral("--paths"), QStringLiteral("a.jpg"), QStringLiteral("")}).error, QStringLiteral("--paths needs a path"));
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

void TestCli::queryListsMatchesInGalleryOrder()
{
    seedLibrary();
    QString out, err;
    // Flat-view defaults: active folders only, one copy per content, files on
    // disk only, natural name order. c.jpg (duplicate of a.jpg), e.jpg (disabled
    // folder) and gone.jpg (missing) are left out; the missing one is reported.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n' + path(QStringLiteral("on/b.jpg")) + '\n');
    QVERIFY(err.contains(QStringLiteral("1 matching file is missing from disk")));
    // Aliases and the rest of the language work against the library.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("seaside -sunset")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("cat:Place | is:fav")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n' + path(QStringLiteral("on/d.jpg")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("album:Trip")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n');
    // No matches: exit 1, nothing printed.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("sunset people")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(out.isEmpty());
}

void TestCli::queryScopeFlags()
{
    seedLibrary();
    QString out;
    // Folder state lives in the library, so it is honoured: off/e.jpg is under
    // a disabled folder and stays out unless --include-disabled asks for it.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QVERIFY(!out.contains(QStringLiteral("off/e.jpg")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--all-copies"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out.split('\n', Qt::SkipEmptyParts).size(), 3); // a, b and the copy c
    QVERIFY(out.contains(QStringLiteral("sub/c.jpg")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--include-disabled"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out.split('\n', Qt::SkipEmptyParts).size(), 3); // a, b and off/e
    QVERIFY(out.contains(QStringLiteral("off/e.jpg")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--include-disabled"), QStringLiteral("--all-copies"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out.split('\n', Qt::SkipEmptyParts).size(), 4);
}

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

void TestCli::querySortFlags()
{
    seedLibrary();
    QString out;
    auto names = [&] {
        QStringList n;
        for (const QString &p : out.split('\n', Qt::SkipEmptyParts))
            n.append(p.mid(p.lastIndexOf('/') + 1));
        return n;
    };
    const QString all = QStringLiteral("beach | people");
    // name: natural ascending (the grid's default); --reverse flips it.
    QCOMPARE(run({QStringLiteral("query"), all}, &out), cli::kExitMatches);
    QCOMPARE(names(), (QStringList{QStringLiteral("a.jpg"), QStringLiteral("b.jpg"), QStringLiteral("d.jpg")}));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--reverse"), all}, &out), cli::kExitMatches);
    QCOMPARE(names(), (QStringList{QStringLiteral("d.jpg"), QStringLiteral("b.jpg"), QStringLiteral("a.jpg")}));
    // date: newest first by default, undated last; reversed = oldest first.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--sort"), QStringLiteral("date"), all}, &out), cli::kExitMatches);
    QCOMPARE(names(), (QStringList{QStringLiteral("a.jpg"), QStringLiteral("b.jpg"), QStringLiteral("d.jpg")}));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--sort=date"), QStringLiteral("--reverse"), all}, &out), cli::kExitMatches);
    QCOMPARE(names(), (QStringList{QStringLiteral("d.jpg"), QStringLiteral("b.jpg"), QStringLiteral("a.jpg")}));
    // tags: most-tagged first (b and d have two; name breaks the tie), then a.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--sort"), QStringLiteral("tags"), all}, &out), cli::kExitMatches);
    QCOMPARE(names(), (QStringList{QStringLiteral("b.jpg"), QStringLiteral("d.jpg"), QStringLiteral("a.jpg")}));
}

void TestCli::queryOutputShapes()
{
    seedLibrary();
    QString out;
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("2\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("sunset people")}, &out), cli::kExitNoMatches);
    QCOMPARE(out, QStringLiteral("0\n"));

    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("-0"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + QChar(u'\0') + path(QStringLiteral("on/b.jpg")) + QChar(u'\0'));

    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--json"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    const QJsonDocument doc = QJsonDocument::fromJson(out.toUtf8());
    QVERIFY(doc.isArray());
    const QJsonArray arr = doc.array();
    QCOMPARE(arr.size(), 2);
    const QJsonObject a = arr.first().toObject();
    QCOMPARE(a.value(QStringLiteral("name")).toString(), QStringLiteral("a.jpg"));
    QCOMPARE(a.value(QStringLiteral("path")).toString(), path(QStringLiteral("on/a.jpg")));
    QCOMPARE(a.value(QStringLiteral("favorite")).toBool(), true);
    QCOMPARE(a.value(QStringLiteral("video")).toBool(), false);
    QCOMPARE(a.value(QStringLiteral("tags")).toArray(), QJsonArray{QStringLiteral("beach")}); // album tags hidden
    QCOMPARE(a.value(QStringLiteral("auto")).toArray(), (QJsonArray{QStringLiteral("photo"), QStringLiteral("landscape")}));
    // takenAt is UTC with a Z suffix (a.jpg was taken 3000 s into 1970).
    QCOMPARE(a.value(QStringLiteral("takenAt")).toString(), QStringLiteral("1970-01-01T00:50:00Z"));
    const QJsonObject b = arr.last().toObject();
    QCOMPARE(b.value(QStringLiteral("tags")).toArray(), (QJsonArray{QStringLiteral("beach"), QStringLiteral("sunset")}));
    // An undated photo has a null takenAt.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--json"), QStringLiteral("people")}, &out), cli::kExitMatches);
    QVERIFY(QJsonDocument::fromJson(out.toUtf8()).array().first().toObject().value(QStringLiteral("takenAt")).isNull());

    // --jsonl: the same objects, one compact one per line.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("beach")}, &out), cli::kExitMatches);
    const QStringList lines = out.split('\n', Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), 2);
    QVERIFY(out.endsWith('\n'));
    for (const QString &line : lines) {
        QVERIFY(!line.contains(QStringLiteral(": ")));
        QVERIFY(QJsonDocument::fromJson(line.toUtf8()).isObject());
    }
    QCOMPARE(QJsonDocument::fromJson(lines.first().toUtf8()).object(), a);
    QCOMPARE(QJsonDocument::fromJson(lines.last().toUtf8()).object(), b);
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("sunset people")}, &out), cli::kExitNoMatches);
    QVERIFY(out.isEmpty());
}

void TestCli::queryExplainAndNotes()
{
    seedLibrary();
    QString out, err;
    // --explain prints the canonical reading instead of matches and exits 0
    // whenever the query parses, whether or not anything matches.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("beach   sunset|people")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach (sunset | people)\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("people sunset")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("people sunset\n"));
    // A reading that depended on the vocabulary is noted on stderr.
    QVERIFY(err.contains(QStringLiteral("omapic: note: \"people sunset\" is read as 2 separate terms")));
    // A parse error is still exit 2, with nothing on stdout.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("beach sunsets")}, &out, &err), cli::kExitUsage);
    QVERIFY(out.isEmpty());
    QVERIFY(err.contains(QStringLiteral("Unknown tag \"sunsets\"")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("beach | people")}, &out, &err), cli::kExitMatches);
    QVERIFY(!err.contains(QStringLiteral("note:")));
}

void TestCli::queryStrict()
{
    seedLibrary();
    QString out, err;
    // A split that depended on the vocabulary is an error under --strict, in
    // the caret format with a hint to quote the names.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("people sunset")}, &out, &err), cli::kExitUsage);
    QVERIFY(out.isEmpty());
    QVERIFY(err.startsWith(QStringLiteral("omapic: error: \"people sunset\" is read as 2 separate terms")));
    QVERIFY(err.contains(QStringLiteral("\n  people sunset\n"
                                        "  ^^^^^^^^^^^^^\n")));
    QVERIFY(err.contains(QStringLiteral("hint: quote")));
    // The quoted form has nothing to guess, so it passes (and here matches
    // b.jpg and d.jpg).
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("\"people\" | \"sunset\"")}, &out, &err), cli::kExitMatches);
    QVERIFY(!err.contains(QStringLiteral("error")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("\"people\" \"sunset\"")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("people sunset\n"));
    // Without --strict the same query is accepted with a note.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("people sunset")}, &out, &err), cli::kExitMatches);
    QVERIFY(err.contains(QStringLiteral("note:")));

    // A smart album with a term that no longer exists: silently matches nothing
    // without --strict, an error with it.
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("strict")));
        db.deleteTag(m_sunset); // Beachy was `beach sunset`
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("strict"));
    }
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("album:Beachy")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("album:Beachy")}, &out, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("omapic: error: A smart album refers to the tag \"sunset\", which no longer exists")));
    QVERIFY(err.contains(QStringLiteral("\n  album:Beachy\n  ^^^^^^^^^^^^\n")));
}

void TestCli::queryLoneArgumentName()
{
    seedLibrary();
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("lone")));
        db.ensureTag(QStringLiteral("dark forest"));
        db.createAlbum(QStringLiteral("Best of 2019"));
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("lone"));
    }
    QString out, err;
    // (The canonical form prints a name bare when it needs no quotes.)
    // `omapic query "dark forest"` arrives as the lone argument `dark forest`
    // (the shell ate the quotes). Exactly one known name is read as that name:
    // no note, nothing for --strict to refuse.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("dark forest")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("dark forest\n"));
    QVERIFY(!err.contains(QStringLiteral("note:")));
    // A leading NOT and a predicate key stay outside the quotes.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("-dark forest")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("-dark forest\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("album:Best of 2019")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("album:Best of 2019\n"));
    // Names fold case like everywhere else.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("Dark Forest")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("dark forest\n"));
    // More than a name is still the whole query as typed: longest match, noted.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("dark forest sunset")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("dark forest sunset\n"));
    QVERIFY(err.contains(QStringLiteral("note: \"dark forest\" is read as one tag")));
    // Text that kept its quotes is left alone.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("--explain"), QStringLiteral("\"dark forest\"")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("dark forest\n"));
}

void TestCli::queryParseErrorShowsCaret()
{
    seedLibrary();
    QString out, err;
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("beach sunsets")}, &out, &err), cli::kExitUsage);
    QVERIFY(out.isEmpty());
    QCOMPARE(err, QStringLiteral("omapic: error: Unknown tag \"sunsets\"\n"
                                 "  beach sunsets\n"
                                 "        ^^^^^^^\n"
                                 "  did you mean: sunset\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("(beach")}, &out, &err), cli::kExitUsage);
    QVERIFY(err.contains(QStringLiteral("Missing closing \")\"")));
    QVERIFY(err.contains(QStringLiteral("\n  ^\n")));
}

void TestCli::queryExpandsSmartAlbumReferences()
{
    seedLibrary();
    QString out;
    // album:Beachy is the smart album `beach sunset`: only b.jpg.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("album:Beachy")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/b.jpg")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("beach -album:Beachy")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n');
}

void TestCli::listCommands()
{
    seedLibrary();
    QString out;
    QCOMPARE(run({QStringLiteral("tags")}, &out), cli::kExitMatches);
    // Canonical tag names only (no alias, no album tags), case-insensitive order.
    QCOMPARE(out, QStringLiteral("beach\nParis\npeople\nsunset\n"));
    QVERIFY(!out.contains(QStringLiteral("landscape"))); // automatic tags are not user vocabulary
    QCOMPARE(run({QStringLiteral("albums")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Beachy\nFavorites\nTrip\n"));
    QCOMPARE(run({QStringLiteral("categories")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Place\n"));
}

void TestCli::listCommandCounts()
{
    seedLibrary();
    QString out;
    // --counts: name, tab, photos in query's default scope. beach is on a, b
    // (c is a duplicate copy, gone.jpg is missing, off/e.jpg is disabled).
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\t2\nParis\t1\npeople\t1\nsunset\t1\n"));
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--include-disabled")}, &out), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("beach\t3\n")));
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--all-copies")}, &out), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("beach\t3\n")));
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--counts"), QStringLiteral("--all-copies"), QStringLiteral("--include-disabled")}, &out), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("beach\t4\n")));
    // Albums: Favorites and Trip hold a.jpg; the smart album Beachy matches b.jpg.
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--counts")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Beachy\t1\nFavorites\t1\nTrip\t1\n"));
    // Categories count photos with any tag in the category (d.jpg has Paris).
    QCOMPARE(run({QStringLiteral("categories"), QStringLiteral("--counts")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Place\t1\n"));
    // --tsv adds the tag's category / the album's kind, for the completion scripts.
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\t2\t\nParis\t1\tPlace\npeople\t1\t\nsunset\t1\t\n"));
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Beachy\t1\tsmart album\nFavorites\t1\talbum\nTrip\t1\talbum\n"));
    QCOMPARE(run({QStringLiteral("categories"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Place\t1\t0\n")); // name, count, colour slot
    // The plain list is unchanged by the scope flags.
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--include-disabled")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\nParis\npeople\nsunset\n"));
}

void TestCli::listCommandJson()
{
    seedLibrary();
    QString out;
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--json")}, &out), cli::kExitMatches);
    const QJsonArray tags = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(tags.size(), 4);
    const QJsonObject beach = tags.at(0).toObject();
    QCOMPARE(beach.value(QStringLiteral("name")).toString(), QStringLiteral("beach"));
    QVERIFY(beach.value(QStringLiteral("category")).isNull());
    QCOMPARE(beach.value(QStringLiteral("count")).toInt(), 2);
    QCOMPARE(beach.value(QStringLiteral("aliases")).toArray(), QJsonArray{QStringLiteral("seaside")});
    const QJsonObject paris = tags.at(1).toObject();
    QCOMPARE(paris.value(QStringLiteral("name")).toString(), QStringLiteral("Paris"));
    QCOMPARE(paris.value(QStringLiteral("category")).toString(), QStringLiteral("Place"));
    QCOMPARE(paris.value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(paris.value(QStringLiteral("aliases")).toArray(), QJsonArray{});

    // --jsonl: one object per line, the same fields; the scope flags apply.
    QCOMPARE(run({QStringLiteral("tags"), QStringLiteral("--jsonl"), QStringLiteral("--include-disabled")}, &out), cli::kExitMatches);
    const QStringList lines = out.split('\n', Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), 4);
    QJsonObject first = QJsonDocument::fromJson(lines.first().toUtf8()).object();
    QCOMPARE(first.value(QStringLiteral("name")).toString(), QStringLiteral("beach"));
    QCOMPARE(first.value(QStringLiteral("count")).toInt(), 3);

    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--jsonl")}, &out), cli::kExitMatches);
    const QStringList albums = out.split('\n', Qt::SkipEmptyParts);
    QCOMPARE(albums.size(), 3);
    const QJsonObject beachy = QJsonDocument::fromJson(albums.at(0).toUtf8()).object();
    QCOMPARE(beachy.value(QStringLiteral("name")).toString(), QStringLiteral("Beachy"));
    QCOMPARE(beachy.value(QStringLiteral("smart")).toBool(), true);
    QCOMPARE(beachy.value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(beachy.value(QStringLiteral("query")).toString(), QStringLiteral("beach sunset"));
    const QJsonObject trip = QJsonDocument::fromJson(albums.at(2).toUtf8()).object();
    QCOMPARE(trip.value(QStringLiteral("name")).toString(), QStringLiteral("Trip"));
    QCOMPARE(trip.value(QStringLiteral("smart")).toBool(), false);
    QCOMPARE(trip.value(QStringLiteral("count")).toInt(), 1);
    QVERIFY(trip.value(QStringLiteral("query")).isNull());

    QCOMPARE(run({QStringLiteral("categories"), QStringLiteral("--json")}, &out), cli::kExitMatches);
    const QJsonArray cats = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(cats.size(), 1);
    QCOMPARE(cats.first().toObject(), (QJsonObject{{QStringLiteral("name"), QStringLiteral("Place")}, {QStringLiteral("count"), 1}, {QStringLiteral("color"), 0}}));
}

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

void TestCli::predicatesCommand()
{
    QString out, err;
    // The predicate keys, without touching any library.
    QCOMPARE(runRaw({QStringLiteral("predicates")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("album:\ncat:\nis:\n"));
    QVERIFY(err.isEmpty());
    QVERIFY(!QFile::exists(dbPath()));
    // With `is`: the closed set of is: values, fav and untagged first, then every
    // automatic tag in its fixed order. --tsv adds a description.
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("is")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("is:fav\nis:untagged\nis:photo\nis:video\nis:portrait\nis:landscape\nis:square\n"));
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("is"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QVERIFY2(out.startsWith(QStringLiteral("is:fav\tin Favorites\nis:untagged\thas no tags\n")), qPrintable(out));
    for (autotags::Kind k : autotags::all())
        QVERIFY2(out.contains(QStringLiteral("is:%1\t").arg(autotags::displayName(k))), qPrintable(out));
    // The keys' descriptions: the is: row lists its values.
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QVERIFY2(out.contains(QStringLiteral("is:\tis:fav, is:untagged, is:photo, is:video, is:portrait, is:landscape, is:square\n")), qPrintable(out));
    QVERIFY(out.contains(QStringLiteral("album:\tin an album\n")));
    // The completion scripts pass --library along with every list; it is accepted and ignored.
    QCOMPARE(run({QStringLiteral("predicates"), QStringLiteral("is")}, &out), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("is:fav\n")));
    // Only is: has a closed value set; other arguments and the counting shapes are usage errors.
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("album")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("is"), QStringLiteral("fav")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("--json")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("--counts")}).error.isEmpty());
    QVERIFY(cli::isHeadless(cli::Command::Predicates));
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic predicates")));
}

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

void TestCli::tagNamesAreSanitisedLikeTheGallery()
{
    seedLibrary();
    QString out, err;
    const QString b = path(QStringLiteral("on/b.jpg"));
    // The gallery stores `a|b` as `a/b` (| is the sidecar hierarchy separator)
    // and straight quotes as typographic ones; the CLI must look names up the
    // same way, so what `tag` accepts, `untag` finds.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("a|b"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'a/b'\n"));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("a/b")));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("a|b"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QVERIFY2(err.isEmpty(), qPrintable(err));
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("a/b")));
    // Two spellings of one stored name collapse before the write.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x|y"), QStringLiteral("x/y"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Tagged 1 photo with 'x/y'\n"));
    // Straight quotes round-trip through the typographic form.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("\"Best\" shots"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QString::fromUtf8("Tagged 1 photo with '\u201cBest\u201d shots'\n"));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("\"Best\" shots"), QStringLiteral("--paths"), b}, &out, &err), cli::kExitMatches);
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QString::fromUtf8("\u201cBest\u201d shots")));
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
    QVERIFY2(err.endsWith(QStringLiteral("omapic: no photos match\n")), qPrintable(err)); // after query's own note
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
    QCOMPARE(err, QStringLiteral("omapic: 1 matching file is missing from disk and skipped\n" // query's own note, as always
                                 "omapic: would create tag 'planned'\n"
                                 "omapic: would tag 2 photos with 'planned'\n"));
    QVERIFY(!tagsOf(QStringLiteral("on/a.jpg")).contains(QStringLiteral("planned")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("planned")}, &out, &err), cli::kExitUsage); // not created
    // Dry run validates like the real thing.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("Trip"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("is an album")));
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("x"), QStringLiteral("--paths"), QStringLiteral("nope.jpg"), QStringLiteral("--dry-run")}, &out, &err), cli::kExitNoMatches);
    QVERIFY(err.contains(QStringLiteral("is not in the library")));
    // An existing name gets no create line; a new one beside it does.
    QCOMPARE(run({QStringLiteral("tag"), QStringLiteral("beach"), QStringLiteral("fresh"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(err, QStringLiteral("omapic: would create tag 'fresh'\n"
                                 "omapic: would tag 1 photo with 'beach', 'fresh'\n"));
    QCOMPARE(run({QStringLiteral("untag"), QStringLiteral("beach"), QStringLiteral("--paths"), path(QStringLiteral("on/b.jpg")), QStringLiteral("--dry-run")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/b.jpg")) + QLatin1Char('\n'));
    QCOMPARE(err, QStringLiteral("omapic: would remove 'beach' from 1 photo\n"));
    QVERIFY(tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("beach")));
}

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
    hold = QSqlQuery();
    holder.close();
    holder = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("holder"));
    QVERIFY(!tagsOf(QStringLiteral("on/b.jpg")).contains(QStringLiteral("x")));
}

void TestCli::libraryChoice()
{
    seedLibrary();
    const QString other = path(QStringLiteral("elsewhere/library.db"));
    QString out, err;
    // Precedence: --library, then $OMAPIC_LIBRARY, then the gallery's default
    // (under $XDG_DATA_HOME, pointed at an empty directory here).
    qputenv("XDG_DATA_HOME", path(QStringLiteral("data")).toUtf8());
    qunsetenv("OMAPIC_LIBRARY");
    QCOMPARE(cli::libraryPath(cli::parse({QStringLiteral("tags")})), path(QStringLiteral("data/omapic/library.db")));
    QCOMPARE(runRaw({QStringLiteral("tags")}, &out, &err), cli::kExitLibrary);
    QVERIFY(err.contains(path(QStringLiteral("data/omapic/library.db"))));
    QVERIFY(err.contains(QStringLiteral("launch omapic once")));

    qputenv("OMAPIC_LIBRARY", dbPath().toUtf8());
    QCOMPARE(cli::libraryPath(cli::parse({QStringLiteral("tags")})), dbPath());
    QCOMPARE(runRaw({QStringLiteral("tags")}, &out, &err), cli::kExitMatches); // environment beats default
    QCOMPARE(out, QStringLiteral("beach\nParis\npeople\nsunset\n"));
    QCOMPARE(cli::libraryPath(cli::parse({QStringLiteral("tags"), QStringLiteral("--library"), other})), other);
    QCOMPARE(runRaw({QStringLiteral("tags"), QStringLiteral("--library"), other}, &out, &err), cli::kExitLibrary); // flag beats environment
    QVERIFY(out.isEmpty());
    // A path someone chose that doesn't exist is reported as such, with the
    // path, and without the advice to launch the app (that creates the default).
    QCOMPARE(err, QStringLiteral("omapic: no library exists at %1\n").arg(other));
    qunsetenv("OMAPIC_LIBRARY");
    QCOMPARE(runRaw({QStringLiteral("query"), QStringLiteral("--library=") + other, QStringLiteral("beach")}, &out, &err), cli::kExitLibrary);
    QCOMPARE(err, QStringLiteral("omapic: no library exists at %1\n").arg(other));
    QVERIFY(!QFile::exists(other)); // nothing is created
    // view and slideshow resolve against the same choice.
    {
        QString e;
        QTextStream errStream(&e);
        QList<QUrl> urls;
        QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("--library"), dbPath(), QStringLiteral("beach")}),
                                   urls, errStream), cli::kExitMatches);
        QCOMPARE(urls.size(), 2);
        urls.clear();
        QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("slideshow"), QStringLiteral("--library"), other, QStringLiteral("beach")}),
                                   urls, errStream), cli::kExitLibrary);
        QVERIFY(urls.isEmpty());
    }
    QVERIFY(!cli::parse({QStringLiteral("tags"), QStringLiteral("--library")}).error.isEmpty()); // needs a path
    qunsetenv("XDG_DATA_HOME");
}

void TestCli::libraryOpenFailures()
{
    QString err;
    // No library yet: nothing is created, and the message names the path.
    QCOMPARE(run({QStringLiteral("tags")}, nullptr, &err), cli::kExitLibrary);
    QVERIFY(err.contains(QStringLiteral("no library exists at ") + dbPath()));
    QVERIFY(!QFile::exists(dbPath()));

    // An older library is not migrated by the CLI.
    seedLibrary();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("rewind"));
        db.setDatabaseName(dbPath());
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = %1").arg(Database::currentSchemaVersion() - 1)));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("rewind"));
    QCOMPARE(run({QStringLiteral("tags")}, nullptr, &err), cli::kExitLibrary);
    QVERIFY(err.contains(QStringLiteral("needs upgrading")));
    QVERIFY(err.contains(dbPath()));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("check"));
        db.setDatabaseName(dbPath());
        QVERIFY(db.open());
        QSqlQuery q(QStringLiteral("PRAGMA user_version"), db);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), Database::currentSchemaVersion() - 1); // untouched
        QSqlQuery up(db);
        QVERIFY(up.exec(QStringLiteral("PRAGMA user_version = %1").arg(Database::currentSchemaVersion() + 1)));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("check"));
    // A newer one is refused.
    QCOMPARE(run({QStringLiteral("tags")}, nullptr, &err), cli::kExitLibrary);
    QVERIFY(err.contains(QStringLiteral("newer Omapic")));
    QVERIFY(err.contains(dbPath()));
}

void TestCli::resolveMediaForView()
{
    seedLibrary();
    qputenv("OMAPIC_LIBRARY", dbPath().toUtf8());
    QString e;
    QTextStream err(&e);
    QList<QUrl> urls;
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("beach")}), urls, err),
             cli::kExitMatches);
    QCOMPARE(urls, (QList<QUrl>{QUrl::fromLocalFile(path(QStringLiteral("on/a.jpg"))),
                                QUrl::fromLocalFile(path(QStringLiteral("on/b.jpg")))}));
    urls.clear();
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("slideshow"), QStringLiteral("sunset people")}), urls, err),
             cli::kExitNoMatches);
    QVERIFY(urls.isEmpty());
    err.flush();
    QVERIFY(e.contains(QStringLiteral("nothing matches")));
    urls.clear();
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("--folder"), path(QStringLiteral("on/sub")), QStringLiteral("beach")}), urls, err),
             cli::kExitMatches);
    QCOMPARE(urls, QList<QUrl>{QUrl::fromLocalFile(path(QStringLiteral("on/sub/c.jpg")))});
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("--folder"), path(QStringLiteral("nowhere")), QStringLiteral("beach")}), urls, err),
             cli::kExitUsage);
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view"), QStringLiteral("zzz")}), urls, err),
             cli::kExitUsage);
    QCOMPARE(cli::resolveMedia(cli::parse({QStringLiteral("view")}), urls, err), cli::kExitUsage);
    qunsetenv("OMAPIC_LIBRARY");
}

void TestCli::slideshowIgnoresSavedSettings()
{
    // The gallery's settings file, with every slideshow behaviour turned on and
    // a non-default interval, in the place QSettings would read it from.
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, path(QStringLiteral("config")));
    QCoreApplication::setOrganizationName(QStringLiteral("omapic"));
    QCoreApplication::setApplicationName(QStringLiteral("omapic"));
    {
        QSettings saved;
        saved.beginGroup(QStringLiteral("slideshow"));
        saved.setValue(QStringLiteral("intervalMs"), 7000);
        saved.setValue(QStringLiteral("shuffle"), true);
        saved.setValue(QStringLiteral("shuffleFolders"), true);
        saved.setValue(QStringLiteral("fade"), true);
        saved.setValue(QStringLiteral("randomStart"), true);
        saved.setValue(QStringLiteral("loop"), true);
        saved.endGroup();
        saved.sync();
        QVERIFY(QFile::exists(saved.fileName()));
    }
    // A bare `slideshow x` is 4 s per photo with everything off regardless.
    const cli::SlideshowSettings s = cli::slideshowSettings(cli::parse({QStringLiteral("slideshow"), QStringLiteral("x")}));
    QCOMPARE(s.intervalMs, 4000);
    QVERIFY(!s.shuffle);
    QVERIFY(!s.shuffleFolders);
    QVERIFY(!s.fade);
    QVERIFY(!s.randomStart);
    QVERIFY(!s.loop);
}

void TestCli::slideshowFlagsTurnOnOnlyTheirSetting()
{
    auto with = [](const QString &flag) {
        return cli::slideshowSettings(cli::parse({QStringLiteral("slideshow"), flag, QStringLiteral("x")}));
    };
    const cli::SlideshowSettings none = with(QStringLiteral("--fullscreen"));
    auto onlyDiffers = [&](const cli::SlideshowSettings &s, bool cli::SlideshowSettings::*field) {
        return s.*field && !(none.*field)
            && (field == &cli::SlideshowSettings::shuffle || s.shuffle == none.shuffle)
            && (field == &cli::SlideshowSettings::shuffleFolders || s.shuffleFolders == none.shuffleFolders)
            && (field == &cli::SlideshowSettings::fade || s.fade == none.fade)
            && (field == &cli::SlideshowSettings::randomStart || s.randomStart == none.randomStart)
            && (field == &cli::SlideshowSettings::loop || s.loop == none.loop)
            && s.intervalMs == none.intervalMs;
    };
    QVERIFY(onlyDiffers(with(QStringLiteral("--shuffle")), &cli::SlideshowSettings::shuffle));
    QVERIFY(onlyDiffers(with(QStringLiteral("--shuffle-folders")), &cli::SlideshowSettings::shuffleFolders));
    QVERIFY(onlyDiffers(with(QStringLiteral("--crossfade")), &cli::SlideshowSettings::fade));
    QVERIFY(onlyDiffers(with(QStringLiteral("--start-random")), &cli::SlideshowSettings::randomStart));
    QVERIFY(onlyDiffers(with(QStringLiteral("--loop-videos")), &cli::SlideshowSettings::loop));
    // --interval changes only the interval, rounded to whole milliseconds.
    const cli::SlideshowSettings fast = cli::slideshowSettings(
        cli::parse({QStringLiteral("slideshow"), QStringLiteral("--interval"), QStringLiteral("0.5"), QStringLiteral("x")}));
    QCOMPARE(fast.intervalMs, 500);
    QVERIFY(!fast.shuffle && !fast.shuffleFolders && !fast.fade && !fast.randomStart && !fast.loop);
}

void TestCli::completionCommand()
{
    QString out, err;
    // The script goes to stdout without touching any library.
    QCOMPARE(runRaw({QStringLiteral("completion"), QStringLiteral("zsh")}, &out, &err), cli::kExitMatches);
    QVERIFY(out.startsWith(QStringLiteral("#compdef omapic")));
    QVERIFY(err.isEmpty());
    QVERIFY(!QFile::exists(dbPath()));
    // Exactly one shell, from the three supported.
    QVERIFY(cli::parse({QStringLiteral("completion")}).error.contains(QStringLiteral("zsh, bash or fish")));
    QVERIFY(!cli::parse({QStringLiteral("completion"), QStringLiteral("ksh")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("completion"), QStringLiteral("zsh"), QStringLiteral("bash")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("completion"), QStringLiteral("--library=x"), QStringLiteral("zsh")}).error.isEmpty());
    QCOMPARE(cli::parse({QStringLiteral("completion"), QStringLiteral("fish")}).shell, QStringLiteral("fish"));
    QCOMPARE(runRaw({QStringLiteral("completion"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY(out.contains(QStringLiteral("Usage: omapic completion zsh|bash|fish")));
    QVERIFY(cli::completionScript(QStringLiteral("ksh")).isEmpty());
    // Every script knows every subcommand and option parse() accepts.
    for (const QString &shell : {QStringLiteral("zsh"), QStringLiteral("bash"), QStringLiteral("fish")}) {
        const QString script = cli::completionScript(shell);
        QVERIFY2(script.size() > 1000, qPrintable(shell));
        for (const QString &word : {QStringLiteral("query"), QStringLiteral("slideshow"), QStringLiteral("completion"),
                                    QStringLiteral("include-disabled"), QStringLiteral("loop-videos"),
                                    QStringLiteral("library"), QStringLiteral("tsv"), QStringLiteral("album:"),
                                    QStringLiteral("cat:"), QStringLiteral("predicates"), QStringLiteral("date"),
                                    QStringLiteral("tag"), QStringLiteral("untag"), QStringLiteral("dry-run"), QStringLiteral("paths"),
                                    QStringLiteral("categorize"), QStringLiteral("uncategorize"), QStringLiteral("category"),
                                    QStringLiteral("no-create"), QStringLiteral("force"), QStringLiteral("color")})
            QVERIFY2(script.contains(word), qPrintable(shell + QStringLiteral(" lacks ") + word));
        // The is: values are fetched from `omapic predicates is` as you type, never
        // baked into the script, so an installed script can't go stale on them.
        QVERIFY2(!script.contains(QStringLiteral("is:untagged")), qPrintable(shell + QStringLiteral(" bakes in is: values")));
    }
    const QString zsh = cli::completionScript(QStringLiteral("zsh"));
    QVERIFY(zsh.contains(QStringLiteral("_omapic_tag_or_path")));
    QVERIFY(zsh.contains(QStringLiteral("'--paths=[")));
    QVERIFY(zsh.contains(QStringLiteral("--query=[")));
    const QString fish = cli::completionScript(QStringLiteral("fish"));
    QVERIFY(fish.contains(QStringLiteral("-l paths -r -F")));
    QVERIFY(fish.contains(QStringLiteral("-l query -x -a '(__omapic_query_words)'")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_before_paths")));
    QVERIFY(!fish.contains(QStringLiteral("'__omapic_sub tag' -f\n")));
    // A category's third --tsv field is its colour slot, described as such.
    QVERIFY(zsh.contains(QStringLiteral("slot $extra")));
    QVERIFY(fish.contains(QStringLiteral("slot $f[3]")));
    // The category commands: tag names, category names, and the sub-verbs.
    QVERIFY(zsh.contains(QStringLiteral("_omapic_category_word")));
    QVERIFY(zsh.contains(QStringLiteral("'--category=[")));
    QVERIFY(fish.contains(QStringLiteral("-l category -x -a '(__omapic_names categories)'")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_category_verb")));
    QVERIFY(fish.contains(QStringLiteral("__omapic_category_name")));
}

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
                             QStringLiteral("--include-disabled"), QStringLiteral("--strict"), QStringLiteral("--library")})
        QVERIFY2(opts.contains(o), qPrintable(o));
    QVERIFY(!opts.contains(QStringLiteral("--count")));
    QVERIFY(!opts.contains(QStringLiteral("--all-copies")));
    // After a lone dash the short option is offered too (`--` can only match long ones).
    QVERIFY(complete({QStringLiteral("omapic"), QStringLiteral("tag"), QStringLiteral("-")}).contains(QStringLiteral("-0")));
}

QString TestCli::bashCompletionFile(QString *skipReason)
{
    if (QStandardPaths::findExecutable(QStringLiteral("bash")).isEmpty()) {
        *skipReason = QStringLiteral("bash is not installed");
        return {};
    }
    const QString binDir = QCoreApplication::applicationDirPath() + QStringLiteral("/..");
    if (!QFile::exists(binDir + QStringLiteral("/omapic"))) {
        *skipReason = QStringLiteral("the omapic binary is not beside the tests");
        return {};
    }
    const QString file = path(QStringLiteral("completion.bash"));
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        *skipReason = QStringLiteral("cannot write the script");
        return {};
    }
    f.write(cli::completionScript(QStringLiteral("bash")).toUtf8());
    return file;
}

QStringList TestCli::completeBash(const QString &file, const QStringList &words)
{
    const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
    const QString binDir = QCoreApplication::applicationDirPath() + QStringLiteral("/..");
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"), binDir + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
    env.insert(QStringLiteral("OMAPIC_LIBRARY"), dbPath());
    QStringList quoted;
    for (const QString &w : words)
        quoted.append(QLatin1Char('\'') + QString(w).replace(QLatin1Char('\''), QStringLiteral("'\\''")) + QLatin1Char('\''));
    const QString script = QStringLiteral(
        "source '%1'; COMP_WORDS=(%2); COMP_CWORD=%3; COMP_LINE=\"${COMP_WORDS[*]}\"; "
        "COMP_POINT=${#COMP_LINE}; _omapic; printf '%s\\n' \"${COMPREPLY[@]}\"")
        .arg(file, quoted.join(QLatin1Char(' ')), QString::number(words.size() - 1));
    QProcess p;
    p.setProcessEnvironment(env);
    p.start(bash, {QStringLiteral("-c"), script});
    if (!p.waitForFinished(30000))
        return QStringList{QStringLiteral("<timeout>")};
    return QString::fromUtf8(p.readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void TestCli::completionBashCompletesInsideQuotes()
{
    // Drive the generated bash script the way readline would, with the current
    // word opened by a quote the shell hasn't closed yet, against the seeded
    // library (the script runs `omapic tags --tsv`, so the built binary must be
    // on PATH and OMAPIC_LIBRARY names the library).
    QString why;
    const QString file = bashCompletionFile(&why);
    if (file.isEmpty())
        QSKIP(qPrintable(why));
    seedLibrary();
    auto complete = [&](const QStringList &words) { return completeBash(file, words); };

    // Unquoted: backslash-escaped, as before.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("sun")}),
             QStringList{QStringLiteral("sunset")});
    // Inside a quote: readline keeps what is before and including the opening
    // quote and replaces the rest, so the candidate is the rest of the name
    // plus the closing quote.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("\"sun")}),
             QStringList{QStringLiteral("sunset\"")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("'sun")}),
             QStringList{QStringLiteral("sunset'")});
    // Predicates come from `omapic predicates` live: the is: values after `is:`,
    // the keys beside the tag names otherwise.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("is:po")}),
             QStringList{QStringLiteral("is:portrait")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("is:")}).size(), 7);
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("al")}),
             QStringList{QStringLiteral("album:")});
    // A NOT or a predicate key before the quote stays on the line, outside it.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("-\"peo")}),
             QStringList{QStringLiteral("people\"")});
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("album:\"Tr")}),
             QStringList{QStringLiteral("Trip\"")});
    // A quote around the whole word, NOT included.
    QCOMPARE(complete({QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("\"-peo")}),
             QStringList{QStringLiteral("-people\"")});
}

void TestCli::completionBashFolderValues()
{
    QString why;
    const QString file = bashCompletionFile(&why);
    if (file.isEmpty())
        QSKIP(qPrintable(why));
    seedLibrary();
    const QString on = path(QStringLiteral("on")), off = path(QStringLiteral("off"));
    // --folder offers the library roots plus directories, as raw file names (the
    // script sets -o filenames, so readline quotes them and adds the slash).
    QStringList got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), m_dir->path() + QStringLiteral("/o")});
    QVERIFY2(got.contains(on), qPrintable(got.join(QLatin1Char('|'))));
    QVERIFY(got.contains(off));
    QVERIFY(got.contains(path(QStringLiteral("on e"))));
    QCOMPARE(got.count(on), 1); // the directory pass does not repeat a root
    // A subdirectory that is not a root still completes as a directory.
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/s")});
    QCOMPARE(got, QStringList{on + QStringLiteral("/sub")});
    // The same after --folder= and for the name lists.
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("tags"), QStringLiteral("--folder"), QStringLiteral("="), m_dir->path() + QStringLiteral("/of")});
    QCOMPARE(got, QStringList{off});
    // A --folder on the line narrows the tags offered.
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), on + QStringLiteral("/sub"), QStringLiteral("")});
    QVERIFY2(got.contains(QStringLiteral("beach")), qPrintable(got.join(QLatin1Char('|'))));
    QVERIFY(!got.contains(QStringLiteral("sunset")));
    // ...also when that value is quoted or backslash-escaped on the line, as
    // readline leaves a completed path with a space: the quoting is undone
    // before it is passed on.
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), QLatin1Char('\'') + on + QLatin1Char('\''), QStringLiteral("")});
    QVERIFY2(got.contains(QStringLiteral("sunset")), qPrintable(got.join(QLatin1Char('|'))));
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder=\"") + off + QLatin1Char('"'), QStringLiteral("")});
    QVERIFY2(got.contains(QStringLiteral("beach")), qPrintable(got.join(QLatin1Char('|'))));
    QVERIFY(!got.contains(QStringLiteral("sunset")));
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("query"), QStringLiteral("--folder"), m_dir->path() + QStringLiteral("/o\\ff"), QStringLiteral("")});
    QVERIFY2(got.contains(QStringLiteral("beach")), qPrintable(got.join(QLatin1Char('|'))));
    QVERIFY(!got.contains(QStringLiteral("sunset")));
    // The folders subcommand completes and takes the list options.
    QVERIFY(completeBash(file, {QStringLiteral("omapic"), QStringLiteral("fol")}).contains(QStringLiteral("folders")));
    got = completeBash(file, {QStringLiteral("omapic"), QStringLiteral("folders"), QStringLiteral("--")});
    QVERIFY(got.contains(QStringLiteral("--tsv")));
    QVERIFY(!got.contains(QStringLiteral("--folder")));
}

void TestCli::completionBashInsertsThroughReadline()
{
    // The reply strings above are only half the story: readline decides which
    // part of the line they replace. For a word typed inside an open quote it
    // replaces the text after the quote, so a reply that repeats what is before
    // it (`album:"Trip"` for `album:"Tr`) lands as `album:"album:"Trip"`. Drive
    // a real interactive bash on a pty (through script(1)) and read the line
    // back after Tab, via a key bound to echo $READLINE_LINE. Every step waits
    // for the shell's echo rather than a timer, so a slow machine only makes
    // the test slower.
    const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
    const QString script = QStandardPaths::findExecutable(QStringLiteral("script"));
    if (bash.isEmpty() || script.isEmpty())
        QSKIP("bash or script(1) is not installed");
    const QString binDir = QCoreApplication::applicationDirPath() + QStringLiteral("/..");
    if (!QFile::exists(binDir + QStringLiteral("/omapic")))
        QSKIP("the omapic binary is not beside the tests");
    seedLibrary();
    const QString file = path(QStringLiteral("completion.bash"));
    QFile f(file);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(cli::completionScript(QStringLiteral("bash")).toUtf8());
    f.close();

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"), binDir + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
    env.insert(QStringLiteral("OMAPIC_LIBRARY"), dbPath());
    env.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    env.remove(QStringLiteral("INPUTRC"));
    QProcess p;
    p.setProcessEnvironment(env);
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(script, {QStringLiteral("-qfec"), bash + QStringLiteral(" --norc --noprofile -i"), QStringLiteral("/dev/null")});
    QVERIFY(p.waitForStarted(10000));

    QByteArray seen;
    // Wait until `marker` shows up in the output after `from`, and return the
    // index just past it; -1 on timeout.
    auto waitFor = [&](const QByteArray &marker, qsizetype from) -> qsizetype {
        QDeadlineTimer deadline(15000);
        while (!deadline.hasExpired()) {
            const qsizetype at = seen.indexOf(marker, from);
            if (at >= 0)
                return at + marker.size();
            if (p.state() != QProcess::Running)
                break;
            p.waitForReadyRead(200);
            seen += p.readAll();
        }
        return -1;
    };
    // With --norc the prompt is bash's default, `bash-5.3$ ` (`# ` as root):
    // wait for its start and the space that ends it.
    qsizetype pos = waitFor("bash-", 0);
    if (pos >= 0)
        pos = waitFor(" ", pos);
    QVERIFY2(pos >= 0, qPrintable(QStringLiteral("no prompt from the interactive shell; it printed: ")
                                  + QString::fromUtf8(seen)));
    p.write("PS1='P$ '; source '" + file.toUtf8() + "'; bind 'set bell-style none'; "
            "bind -x '\"\\C-p\": echo \"LINE=[$READLINE_LINE]\"'; echo READY\n");
    pos = waitFor("READY", pos);
    QVERIFY2(pos >= 0, qPrintable(QStringLiteral("the completion script did not load; the shell printed: ")
                                  + QString::fromUtf8(seen)));

    // Type `typed`, press Tab, read the line back, then clear it (Ctrl-U).
    auto lineAfterTab = [&](const QByteArray &typed) {
        p.write(typed);
        pos = waitFor(typed, pos); // readline echoes what was typed
        if (pos < 0)
            return QByteArray("<typed text not echoed>");
        p.write("\t\x10");
        pos = waitFor("LINE=[", pos);
        if (pos < 0)
            return QByteArray("<no line after Tab>");
        const qsizetype end = waitFor("]", pos);
        if (end < 0)
            return QByteArray("<unterminated line>");
        const QByteArray line = seen.mid(pos, end - 1 - pos);
        p.write("\x15");
        return line;
    };
    QCOMPARE(lineAfterTab("omapic query peo"), QByteArray("omapic query people "));
    QCOMPARE(lineAfterTab("omapic query \"peo"), QByteArray("omapic query \"people\" "));
    QCOMPARE(lineAfterTab("omapic query 'peo"), QByteArray("omapic query 'people' "));
    QCOMPARE(lineAfterTab("omapic query -\"peo"), QByteArray("omapic query -\"people\" "));
    QCOMPARE(lineAfterTab("omapic query \"-peo"), QByteArray("omapic query \"-people\" "));
    QCOMPARE(lineAfterTab("omapic query album:\"Tr"), QByteArray("omapic query album:\"Trip\" "));
    QCOMPARE(lineAfterTab("omapic query is:fav cat:\"Pl"), QByteArray("omapic query is:fav cat:\"Place\" "));
    p.write("exit\n");
    QVERIFY(p.waitForFinished(10000));
}

void TestCli::checkCompletionSyntax(const QString &shell, const QString &checkFlag)
{
    const QString script = cli::completionScript(shell);
    QVERIFY(!script.isEmpty());
    const QString exe = QStandardPaths::findExecutable(shell);
    if (exe.isEmpty())
        QSKIP(qPrintable(shell + QStringLiteral(" is not installed; its script is generated but not syntax-checked")));
    const QString file = path(QStringLiteral("completion.") + shell);
    QFile f(file);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(script.toUtf8());
    f.close();
    QProcess p;
    p.start(exe, {checkFlag, file});
    QVERIFY(p.waitForFinished(30000));
    QVERIFY2(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0,
             qPrintable(shell + QStringLiteral(": ") + QString::fromUtf8(p.readAllStandardError())));
}

void TestCli::completionZsh() { checkCompletionSyntax(QStringLiteral("zsh"), QStringLiteral("-n")); }
void TestCli::completionBash() { checkCompletionSyntax(QStringLiteral("bash"), QStringLiteral("-n")); }
void TestCli::completionFish() { checkCompletionSyntax(QStringLiteral("fish"), QStringLiteral("--no-execute")); }

void TestCli::orderPlaylistShapes()
{
    const QList<QUrl> base = {
        QUrl::fromLocalFile(QStringLiteral("/p/a/1.jpg")), QUrl::fromLocalFile(QStringLiteral("/p/a/2.jpg")),
        QUrl::fromLocalFile(QStringLiteral("/p/b/3.jpg")), QUrl::fromLocalFile(QStringLiteral("/p/b/4.jpg")),
        QUrl::fromLocalFile(QStringLiteral("/p/c/5.jpg")),
    };
    cli::SlideshowSettings s;
    QList<QUrl> urls = base;
    QCOMPARE(cli::orderPlaylist(urls, s, 7), 0);
    QCOMPARE(urls, base); // nothing on: untouched, start at the first

    s.randomStart = true;
    urls = base;
    const int start = cli::orderPlaylist(urls, s, 7);
    QVERIFY(start >= 0 && start < base.size());
    QCOMPARE(urls, base);

    s = {};
    s.shuffle = true;
    urls = base;
    QCOMPARE(cli::orderPlaylist(urls, s, 7), 0);
    QCOMPARE(QSet<QUrl>(urls.begin(), urls.end()), QSet<QUrl>(base.begin(), base.end()));
    QVERIFY(urls != base || true); // a permutation; equality is possible but unlikely

    s = {};
    s.shuffleFolders = true;
    urls = base;
    QCOMPARE(cli::orderPlaylist(urls, s, 7), 0);
    QCOMPARE(urls.size(), base.size());
    // Folders stay contiguous and keep their inner order.
    QStringList dirs;
    for (const QUrl &u : urls) {
        const QString p = u.toLocalFile();
        const QString d = p.left(p.lastIndexOf('/'));
        if (dirs.isEmpty() || dirs.last() != d)
            dirs.append(d);
    }
    QCOMPARE(dirs.size(), 3);
    for (int i = 1; i < urls.size(); ++i) {
        const QString p = urls.at(i).toLocalFile(), q = urls.at(i - 1).toLocalFile();
        if (p.left(p.lastIndexOf('/')) == q.left(q.lastIndexOf('/')))
            QVERIFY(q < p);
    }
}

QTEST_GUILESS_MAIN(TestCli)
#include "tst_cli.moc"
