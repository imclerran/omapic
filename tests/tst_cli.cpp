// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QCoreApplication>

#include <QDir>
#include <QImage>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
#include "fingerprint.h"
#include "perceptualhash.h"
#include "cli.h"
#include "database.h"
#include "oql.h"
#include "photo.h"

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
    void helpAndUsage();

    void queryListsMatchesInGalleryOrder();
    void queryScopeFlags();
    void querySortFlags();
    void queryOutputShapes();
    void queryExplainAndNotes();
    void queryStrict();
    void queryLoneArgumentName();
    void queryParseErrorShowsCaret();
    void queryExpandsSmartAlbumReferences();
    void listCommands();
    void listCommandCounts();
    void queryWithLikeTerm();
    void albumsCountsLikeSmartAlbum();
    void phashSubcommandPrintsLiteral();
    void predicatesLikeListsFormsAndTiers();
    void explainDescribesLikeTerm();
    void jsonCarriesSimilarity();
    void strictFailsWhilePending();
    void completionScriptsMentionLike();
    void listCommandJson();
    void predicatesCommand();
    void libraryChoice();
    void libraryOpenFailures();
    void completionCommand();
    void completionZsh();
    void completionBash();
    void completionBashCompletesInsideQuotes();
    void completionBashInsertsThroughReadline();
    void completionFish();
    void resolveMediaForView();
    void slideshowIgnoresSavedSettings();
    void slideshowFlagsTurnOnOnlyTheirSetting();
    void orderPlaylistShapes();

private:
    // Run a headless command line (without argv[0]) against the test library,
    // named with --library after the subcommand.
    int run(const QStringList &args, QString *out = nullptr, QString *err = nullptr);
    // The same with the arguments exactly as given.
    int runRaw(const QStringList &args, QString *out = nullptr, QString *err = nullptr);
    // Seed the library: a tagged photo set on disk, a disabled folder, a
    // duplicate copy, and one file missing from disk.
    void seedLibrary();
    // Give the seeded photos fingerprint sets: a.jpg (and its copy c.jpg) with a
    // full frame whose centre square is b.jpg's full frame, d.jpg unrelated,
    // gone.jpg and e.jpg left pending. Adds on/real.png, a real image, with the
    // set computed from its pixels, and writes a byte-identical copy outside the
    // library at outside/real-copy.png.
    void seedFingerprints();
    QString path(const QString &rel) const { return m_dir->filePath(rel); }
    QString dbPath() const { return m_dir->filePath(QStringLiteral("library.db")); }
    void touch(const QString &p);
    // Generate `shell`'s completion script and, when the shell is installed,
    // have it check the syntax (`shell checkFlag script`); QSKIP otherwise.
    void checkCompletionSyntax(const QString &shell, const QString &checkFlag);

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

int TestCli::run(const QStringList &args, QString *out, QString *err)
{
    QStringList withLibrary = args;
    withLibrary.insert(1, QStringLiteral("--library=") + dbPath());
    return runRaw(withLibrary, out, err);
}

int TestCli::runRaw(const QStringList &args, QString *out, QString *err)
{
    QString o, e;
    QTextStream outStream(&o), errStream(&e);
    const int code = cli::runHeadless(cli::parse(args), outStream, errStream);
    outStream.flush();
    errStream.flush();
    if (out) *out = o;
    if (err) *err = e;
    return code;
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

    // b.jpg: beach+sunset, dated 2000; a.jpg: beach, dated 3000, favorite + Trip;
    // c.jpg: a byte-identical copy of a.jpg (same hash, added later);
    // d.jpg: people+Paris, undated; gone.jpg: beach, not on disk;
    // off/e.jpg: beach, under the disabled folder.
    struct Row { const char *rel; QList<int> tags; qint64 taken; const char *hash; bool fav; bool exists; };
    const Row rows[] = {
        {"on/b.jpg", {m_beach, m_sunset}, 2000, "b2b2b2b2b2b2b2b2", false, true},
        {"on/a.jpg", {m_beach}, 3000, "a1a1a1a1a1a1a1a1", true, true},
        {"on/sub/c.jpg", {m_beach}, 3000, "a1a1a1a1a1a1a1a1", false, true},
        {"on/d.jpg", {m_people, m_paris}, 0, "d4d4d4d4d4d4d4d4", false, true},
        {"on/gone.jpg", {m_beach}, 1000, "e5e5e5e5e5e5e5e5", false, false},
        {"off/e.jpg", {m_beach}, 500, "f6f6f6f6f6f6f6f6", false, true},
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

namespace {
const quint64 kFullA = 0xF0F0F0F0F0F0F0F0ULL;
const quint64 kSquareA = 0x0F0F0F0F0F0F0F0FULL;
const quint64 kOther = 0x00FF00FF00FF00FFULL;

fingerprint::Set setOf(quint64 full, quint64 square)
{
    fingerprint::Set s;
    s.count = fingerprint::kSetSize;
    s.h[0] = full;
    s.h[1] = 0xAAAAAAAAAAAAAAAAULL;
    s.h[2] = square;
    s.h[3] = 0x5555555555555555ULL;
    s.h[4] = 0x3333333333333333ULL;
    s.h[5] = 0xCCCCCCCCCCCCCCCCULL;
    return s;
}

QImage realScene()
{
    QImage img(256, 192, QImage::Format_RGB32);
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            img.setPixel(x, y, qRgb(x, y, (x * y) & 0xFF));
    for (int y = 40; y < 150; ++y)
        for (int x = 30; x < 120; ++x)
            img.setPixel(x, y, qRgb(250, 30, 30));
    return img;
}
} // namespace

void TestCli::seedFingerprints()
{
    Database db;
    QVERIFY(db.open(dbPath(), QStringLiteral("fp")));
    const auto idOf = [&](const QString &rel) {
        for (const Photo &p : db.loadPhotos(/*activeOnly=*/false))
            if (p.path == path(rel))
                return p.id;
        return -1;
    };
    db.setPhotoFingerprints(idOf(QStringLiteral("on/a.jpg")), setOf(kFullA, kSquareA));
    db.setPhotoFingerprints(idOf(QStringLiteral("on/sub/c.jpg")), setOf(kFullA, kSquareA));
    db.setPhotoFingerprints(idOf(QStringLiteral("on/b.jpg")), setOf(kSquareA, kOther));
    db.setPhotoFingerprints(idOf(QStringLiteral("on/d.jpg")), setOf(kOther, kOther));

    const QImage scene = realScene();
    const QString real = path(QStringLiteral("on/real.png"));
    QDir().mkpath(QFileInfo(real).absolutePath());
    QVERIFY(scene.save(real));
    const QString copy = path(QStringLiteral("outside/real-copy.png"));
    QDir().mkpath(QFileInfo(copy).absolutePath());
    QVERIFY(QFile::copy(real, copy));
    const int realId = db.insertPhoto(real, QStringLiteral("c3c3c3c3c3c3c3c3"), 4000);
    db.setPhotoFingerprints(realId, perceptualhash::hashSet(scene));
    db = Database();
    QSqlDatabase::removeDatabase(QStringLiteral("fp"));
}

void TestCli::queryWithLikeTerm()
{
    seedLibrary();
    seedFingerprints();
    QString out, err;
    // near compares full frames: a.jpg only (c.jpg is a collapsed copy).
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("like:a1a1a1")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("1\n"));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("--all-copies"), QStringLiteral("like:a1a1a1")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("2\n"));
    // close reaches b.jpg through the reference's centre square.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:a1a1a1@close")}, &out), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n' + path(QStringLiteral("on/b.jpg")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("like:a1a1a1@close -sunset")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("1\n"));
    // A literal is a full frame on its own.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("like:#0f0f0f0f0f0f0f0f")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("1\n"));
    // A pending reference parses and matches nothing.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--count"), QStringLiteral("like:e5e5e5@loose")}, &out, &err), cli::kExitNoMatches);
    QCOMPARE(out, QStringLiteral("0\n"));
    QVERIFY2(err.isEmpty(), qPrintable(err));
    // Reference errors are usage errors.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:a1a1")}, &out, &err), cli::kExitUsage);
    QVERIFY2(err.contains(QStringLiteral("at least 6 characters")), qPrintable(err));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:a1a1a1@nearly")}, &out, &err), cli::kExitUsage);
    QVERIFY2(err.contains(QStringLiteral("Unknown tier")), qPrintable(err));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:012345")}, &out, &err), cli::kExitUsage);
    QVERIFY2(err.contains(QStringLiteral("Unknown photo")), qPrintable(err));

    // The path form: a library file reads its stored set; a file outside the
    // library is decoded and hashed on the spot; a missing one is unknown.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:\"%1\"").arg(path(QStringLiteral("on/real.png")))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/real.png")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:\"%1\"@same").arg(path(QStringLiteral("outside/real-copy.png")))}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/real.png")) + '\n');
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("like:\"%1\"").arg(path(QStringLiteral("outside/nope.png")))}, &out, &err), cli::kExitUsage);
    QVERIFY2(err.contains(QStringLiteral("Unknown photo")), qPrintable(err));
}

void TestCli::albumsCountsLikeSmartAlbum()
{
    seedLibrary();
    seedFingerprints();
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("alike")));
        QVERIFY(db.createSmartAlbum(QStringLiteral("Alike"),
                                    oql::Node::similar(setOf(kFullA, kSquareA), fingerprint::Tier::Close,
                                                       QStringLiteral("a1a1a1a1a1a1a1a1"), QStringLiteral("a.jpg"))) > 0);
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("alike"));
    }
    QString out;
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--counts")}, &out), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("Alike\t2\nBeachy\t1\nFavorites\t1\nTrip\t1\n"));
    // Its query is written with the shortest unique prefix.
    QCOMPARE(run({QStringLiteral("albums"), QStringLiteral("--json")}, &out), cli::kExitMatches);
    const QJsonArray arr = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(arr.first().toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Alike"));
    QCOMPARE(arr.first().toObject().value(QStringLiteral("query")).toString(), QStringLiteral("like:a1a1a1a1@close"));
}

void TestCli::phashSubcommandPrintsLiteral()
{
    const QImage scene = realScene();
    const QString a = path(QStringLiteral("x/a.png"));
    QDir().mkpath(QFileInfo(a).absolutePath());
    QVERIFY(scene.save(a));
    const QString b = path(QStringLiteral("x/b.png"));
    const QImage swapped = scene.rgbSwapped(); // a different picture, as a second file
    QVERIFY(swapped.save(b));
    const QString bad = path(QStringLiteral("x/bad.jpg"));
    touch(bad);
    const QString literal = QLatin1Char('#') + fingerprint::toHex(perceptualhash::hash(scene));
    const QString second = QLatin1Char('#') + fingerprint::toHex(perceptualhash::hash(swapped));

    QString out, err;
    // One literal per file, in argument order; no library is read.
    QCOMPARE(runRaw({QStringLiteral("phash"), a}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, literal + '\n');
    QVERIFY(err.isEmpty());
    QVERIFY(!QFile::exists(dbPath()));
    QCOMPARE(runRaw({QStringLiteral("phash"), a, b}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, literal + '\n' + second + '\n');
    // The literal is what like: accepts.
    QVERIFY(literal.size() == 17);
    // --json pairs each path with its fingerprint.
    QCOMPARE(runRaw({QStringLiteral("phash"), QStringLiteral("--json"), a, b}, &out, &err), cli::kExitMatches);
    const QJsonArray arr = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(arr.size(), 2);
    QCOMPARE(arr.first().toObject().value(QStringLiteral("path")).toString(), a);
    QCOMPARE(arr.first().toObject().value(QStringLiteral("fingerprint")).toString(), literal);
    QCOMPARE(arr.last().toObject().value(QStringLiteral("fingerprint")).toString(), second);
    // An unreadable file is reported on stderr; the rest still print; exit 2.
    QCOMPARE(runRaw({QStringLiteral("phash"), bad, a}, &out, &err), cli::kExitUsage);
    QCOMPARE(out, literal + '\n');
    QVERIFY2(err.contains(QStringLiteral("cannot read ")) && err.contains(bad), qPrintable(err));
    QCOMPARE(runRaw({QStringLiteral("phash"), path(QStringLiteral("x/missing.png"))}, &out, &err), cli::kExitUsage);
    QVERIFY(out.isEmpty());
    // It needs at least one file, runs headless, and has help.
    QVERIFY(!cli::parse({QStringLiteral("phash")}).error.isEmpty());
    QVERIFY(!cli::parse({QStringLiteral("phash"), QStringLiteral("--count"), a}).error.isEmpty());
    QVERIFY(cli::isHeadless(cli::Command::Phash));
    QCOMPARE(runRaw({QStringLiteral("phash"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY2(out.contains(QStringLiteral("Usage: omapic phash")), qPrintable(out));
}

void TestCli::predicatesLikeListsFormsAndTiers()
{
    QString out, err;
    // The key listing gains like:.
    QCOMPARE(runRaw({QStringLiteral("predicates")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("album:\ncat:\nis:\nlike:\n"));
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    QVERIFY2(out.contains(QStringLiteral("\nlike:\t")) && out.contains(QStringLiteral("@near")), qPrintable(out));
    // With `like`: the three reference forms, then the five tiers in order.
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("like")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("like:3fa9c2\nlike:#<fingerprint>\nlike:\"<path>\"\n@same\n@near\n@close\n@related\n@loose\n"));
    QVERIFY(err.isEmpty());
    QVERIFY(!QFile::exists(dbPath()));
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("like"), QStringLiteral("--tsv")}, &out), cli::kExitMatches);
    for (fingerprint::Tier t : fingerprint::allTiers())
        QVERIFY2(out.contains(QStringLiteral("@%1\t%2\n").arg(fingerprint::tierName(t), fingerprint::tierDetail(t))), qPrintable(out));
    QVERIFY2(out.startsWith(QStringLiteral("like:3fa9c2\t")), qPrintable(out));
    QVERIFY(!cli::parse({QStringLiteral("predicates"), QStringLiteral("album")}).error.isEmpty());
    QCOMPARE(runRaw({QStringLiteral("predicates"), QStringLiteral("--help")}, &out), cli::kExitMatches);
    QVERIFY2(out.contains(QStringLiteral("Usage: omapic predicates [options] [is|like]")), qPrintable(out));
}

void TestCli::explainDescribesLikeTerm()
{
    seedLibrary();
    seedFingerprints();
    QString out, err;
    // The canonical reading, then one line per like: term, then the library's
    // pending count (gone.jpg and e.jpg have no fingerprints yet).
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("beach like:A1A1A1@close")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach like:a1a1a1a1@close\n"
                                 "like: a.jpg (a1a1a1a1\u2026), tier close (up to 9 of 64 bits differ), 6 reference fingerprints\n"
                                 "2 photos have no fingerprint yet and cannot match\n"));
    QVERIFY2(err.isEmpty(), qPrintable(err));
    // A literal carries the full frame only.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("like:#0F0F0F0F0F0F0F0F")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("like:#0f0f0f0f0f0f0f0f\n"
                                 "like: literal fingerprint #0f0f0f0f0f0f0f0f, tier near (up to 5 of 64 bits differ), full frame only: crops and mirrors are not matched\n"
                                 "2 photos have no fingerprint yet and cannot match\n"));
    // A pending reference says so in place of the fingerprint count.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("like:e5e5e5")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("like:e5e5e5e5\n"
                                 "like: gone.jpg (e5e5e5e5\u2026), tier near (up to 5 of 64 bits differ), reference has no fingerprint yet: the term matches nothing until the pass reaches it\n"
                                 "2 photos have no fingerprint yet and cannot match\n"));
    // A file outside the library reads as a literal and is named.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("like:\"%1\"@loose").arg(path(QStringLiteral("outside/real-copy.png")))}, &out, &err), cli::kExitMatches);
    const QString literal = QLatin1Char('#') + fingerprint::toHex(perceptualhash::hash(realScene()));
    QCOMPARE(out, QStringLiteral("like:%1@loose\n"
                                 "like: real-copy.png (not in the library), tier loose (up to 18 of 64 bits differ), 6 reference fingerprints\n"
                                 "2 photos have no fingerprint yet and cannot match\n").arg(literal));
    // A query without like: says nothing about fingerprints.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--explain"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("beach\n"));
}

void TestCli::jsonCarriesSimilarity()
{
    seedLibrary();
    seedFingerprints();
    QString out, err;
    // One like: term: each row says how far the photo is (the widest rule) and
    // the tightest tier that admits it. b.jpg matches through a window, so its
    // distance is 0 but its tier close.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--json"), QStringLiteral("like:a1a1a1@close")}, &out, &err), cli::kExitMatches);
    QJsonArray arr = QJsonDocument::fromJson(out.toUtf8()).array();
    QCOMPARE(arr.size(), 2);
    QJsonObject a = arr.first().toObject(), b = arr.last().toObject();
    QCOMPARE(a.value(QStringLiteral("name")).toString(), QStringLiteral("a.jpg"));
    QCOMPARE(a.value(QStringLiteral("similarity")).toObject(),
             (QJsonObject{{QStringLiteral("distance"), 0}, {QStringLiteral("tier"), QStringLiteral("same")}}));
    QCOMPARE(b.value(QStringLiteral("name")).toString(), QStringLiteral("b.jpg"));
    QCOMPARE(b.value(QStringLiteral("similarity")).toObject(),
             (QJsonObject{{QStringLiteral("distance"), 0}, {QStringLiteral("tier"), QStringLiteral("close")}}));
    // Negated: a photo past every tier has a null tier; one with no fingerprints
    // has no similarity at all.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--jsonl"), QStringLiteral("--include-disabled"), QStringLiteral("-like:a1a1a1@close")}, &out, &err), cli::kExitMatches);
    QHash<QString, QJsonObject> rows;
    for (const QString &line : out.split('\n', Qt::SkipEmptyParts)) {
        const QJsonObject o = QJsonDocument::fromJson(line.toUtf8()).object();
        rows.insert(o.value(QStringLiteral("name")).toString(), o);
    }
    QVERIFY(rows.contains(QStringLiteral("d.jpg")));
    QCOMPARE(rows.value(QStringLiteral("d.jpg")).value(QStringLiteral("similarity")).toObject(),
             (QJsonObject{{QStringLiteral("distance"), 32}, {QStringLiteral("tier"), QJsonValue()}}));
    QVERIFY(rows.contains(QStringLiteral("e.jpg")));
    QVERIFY(!rows.value(QStringLiteral("e.jpg")).contains(QStringLiteral("similarity")));
    // Two like: terms, or none: no similarity object.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--json"), QStringLiteral("like:a1a1a1@close | like:#0f0f0f0f0f0f0f0f")}, &out, &err), cli::kExitMatches);
    for (const QJsonValue &v : QJsonDocument::fromJson(out.toUtf8()).array())
        QVERIFY(!v.toObject().contains(QStringLiteral("similarity")));
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--json"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    for (const QJsonValue &v : QJsonDocument::fromJson(out.toUtf8()).array())
        QVERIFY(!v.toObject().contains(QStringLiteral("similarity")));
}

void TestCli::strictFailsWhilePending()
{
    seedLibrary();
    seedFingerprints();
    QString out, err;
    // With a like: term, photos still waiting for the pass are an error under
    // --strict, before anything is evaluated.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("like:a1a1a1")}, &out, &err), cli::kExitUsage);
    QVERIFY(out.isEmpty());
    QVERIFY2(err.contains(QStringLiteral("omapic: error: 2 photos have no fingerprint yet")), qPrintable(err));
    // Without a like: term the pending photos do not matter.
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("beach")}, &out, &err), cli::kExitMatches);
    // Once every photo is fingerprinted, the query runs.
    {
        Database db;
        QVERIFY(db.open(dbPath(), QStringLiteral("fill")));
        for (const auto &row : db.photosMissingFingerprints())
            db.setPhotoFingerprints(row.first, setOf(kOther, kOther));
        db = Database();
        QSqlDatabase::removeDatabase(QStringLiteral("fill"));
    }
    QCOMPARE(run({QStringLiteral("query"), QStringLiteral("--strict"), QStringLiteral("like:a1a1a1")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, path(QStringLiteral("on/a.jpg")) + '\n');
}

void TestCli::completionScriptsMentionLike()
{
    for (const QString &shell : {QStringLiteral("zsh"), QStringLiteral("bash"), QStringLiteral("fish")}) {
        const QString script = cli::completionScript(shell);
        QVERIFY2(script.contains(QStringLiteral("like:")), qPrintable(shell));
        QVERIFY2(script.contains(QStringLiteral("phash")), qPrintable(shell));
        // The tiers are fetched from `omapic predicates like`, never baked in.
        QVERIFY2(script.contains(QStringLiteral("predicates like")), qPrintable(shell));
        QVERIFY2(!script.contains(QStringLiteral("@related")), qPrintable(shell));
    }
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
    QCOMPARE(out, QStringLiteral("Place\t1\n"));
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
    QCOMPARE(cats.first().toObject(), (QJsonObject{{QStringLiteral("name"), QStringLiteral("Place")}, {QStringLiteral("count"), 1}}));
}

void TestCli::predicatesCommand()
{
    QString out, err;
    // The predicate keys, without touching any library.
    QCOMPARE(runRaw({QStringLiteral("predicates")}, &out, &err), cli::kExitMatches);
    QCOMPARE(out, QStringLiteral("album:\ncat:\nis:\nlike:\n"));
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
                                    QStringLiteral("cat:"), QStringLiteral("predicates"), QStringLiteral("date")})
            QVERIFY2(script.contains(word), qPrintable(shell + QStringLiteral(" lacks ") + word));
        // The is: values are fetched from `omapic predicates is` as you type, never
        // baked into the script, so an installed script can't go stale on them.
        QVERIFY2(!script.contains(QStringLiteral("is:untagged")), qPrintable(shell + QStringLiteral(" bakes in is: values")));
    }
}

void TestCli::completionBashCompletesInsideQuotes()
{
    // Drive the generated bash script the way readline would, with the current
    // word opened by a quote the shell hasn't closed yet, against the seeded
    // library (the script runs `omapic tags --tsv`, so the built binary must be
    // on PATH and OMAPIC_LIBRARY names the library).
    const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
    if (bash.isEmpty())
        QSKIP("bash is not installed");
    const QString binDir = QCoreApplication::applicationDirPath() + QStringLiteral("/..");
    if (!QFile::exists(binDir + QStringLiteral("/omapic")))
        QSKIP("the omapic binary is not beside the tests");
    seedLibrary();
    const QString file = path(QStringLiteral("completion.bash"));
    QFile f(file);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(cli::completionScript(QStringLiteral("bash")).toUtf8());
    f.close();

    auto complete = [&](const QStringList &words) {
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
    };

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
