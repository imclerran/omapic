// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QDate>
#include <QDateTime>
#include <QList>
#include <QLocale>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "fingerprint.h"
#include "photo.h"
#include "oql.h"
#include "photofiltermodel.h"
#include "photomodel.h"

// PhotoFilterModel is the live gallery filter + sort: tag match-all/any, folded
// text search over names and tags, tagged/untagged restriction, duplicate
// hiding, and natural-order sorting. It runs headless over a plain PhotoModel.
class TestPhotoFilterModel : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void matchAllRequiresEveryTag();
    void matchAllCombinesAutoAndUserTags();
    void matchAnyAcceptsOneTag();
    void searchMatchesNameAndTagFolded();
    void searchMatchesTagAliases();
    void dedupeHidesDuplicates();
    void naturalSortOrder();
    void containsIdTracksVisibility();

    // How a filter change is announced: a few rows flipping keeps the per-range
    // row signals (the grid stays in place); a sweeping change (hundreds of
    // ranges) is announced once, as a layout change, so views rebuild once.
    void narrowFilterChangeKeepsRowSignals();
    void broadFilterChangeCoalescesIntoOneLayoutChange();
    // The album gate's refreshes (its query re-resolved, a new eval context)
    // run under the user after a tag edit, with no scroll-to-top: they stay on
    // the row path however many rows flip, so the grid holds its place.
    void albumQueryRefreshKeepsRowSignals();

    // Folder-view directory gate
    void folderModeRootShowsOrphansOnly();
    void folderModeInsideShowsImmediateChildren();
    void folderModeSearchFlattensSubtree();

    // Timeline (date sort + month sections)
    void sortByDateNewestFirstUndatedLast();
    void sortByTagCountMostFirstThenName();
    void monthGroupsSectionsOverDateOrder();

    // Album view
    void albumModeInsideFiltersByAlbumQuery();
    void albumModeEvaluatesFullQueries();
    void albumModeRefreshesWhenQueryChanges();
    void albumModeListLevelFlattenedSearch();
    void advancedQueryGateCombinesWithSelection();
    void likeTermReachesEverySurface();

    // Misc ordering / combinations / bounds
    void folderFirstGroupsByFolder();
    void combinedTagAndSearchFilters();
    void accessorsHandleOutOfRange();

    // setPhotos: a reload splices the model in place (keeps the view's scroll and
    // delegates) and skips no-op reloads; only a reorder or a sweeping change resets.
    void setPhotosSkipsResetWhenUnchanged();
    void setPhotosSplicesRemovalsInsertionsAndEdits();
    void setPhotosResetsOnReorderOrEmptySet();

private:
    static Photo makePhoto(int id, const QString &path, const QString &name,
                           const QSet<int> &tagIds = {}, const QStringList &tagNames = {});
    // A photo with a capture time, named after its path's last component.
    static Photo datedPhoto(int id, const QString &path, qint64 takenAt);
    // Current proxy order as a list of photo ids.
    QList<int> proxyIds() const;

    PhotoModel *m_source = nullptr;
    PhotoFilterModel *m_proxy = nullptr;
};

Photo TestPhotoFilterModel::makePhoto(int id, const QString &path, const QString &name,
                                      const QSet<int> &tagIds, const QStringList &tagNames)
{
    Photo p;
    p.id = id;
    p.path = path;
    p.fileName = name;
    p.tagIds = tagIds;
    p.tagNames = tagNames;
    return p;
}

Photo TestPhotoFilterModel::datedPhoto(int id, const QString &path, qint64 takenAt)
{
    Photo p = makePhoto(id, path, path.mid(path.lastIndexOf(QLatin1Char('/')) + 1));
    p.takenAt = takenAt;
    return p;
}

QList<int> TestPhotoFilterModel::proxyIds() const
{
    QList<int> ids;
    for (int row = 0; row < m_proxy->rowCount(); ++row)
        ids.append(m_proxy->idAt(row));
    return ids;
}

void TestPhotoFilterModel::init()
{
    m_source = new PhotoModel;
    m_proxy = new PhotoFilterModel;
    m_proxy->setSourceModel(m_source);
    m_proxy->sort(0); // activate lessThan ordering
}

void TestPhotoFilterModel::cleanup()
{
    delete m_proxy;
    m_proxy = nullptr;
    delete m_source;
    m_source = nullptr;
}

void TestPhotoFilterModel::matchAllRequiresEveryTag()
{
    const int dog = 1, park = 2;
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {dog}),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {dog, park}),
        makePhoto(12, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {park}),
    };
    m_source->setPhotos(photos);

    m_proxy->setMatchAll(true);
    m_proxy->setSelectedTagIds({dog, park});
    QCOMPARE(m_proxy->count(), 1);
    QCOMPARE(proxyIds(), QList<int>{11}); // only the photo carrying both
}

void TestPhotoFilterModel::matchAllCombinesAutoAndUserTags()
{
    // An automatic tag is a real tag id on the photo, so it combines with a user
    // tag under match-all like any other: only the portrait dog passes.
    const int dog = 1, portrait = 90, landscape = 91;
    auto withAuto = [](Photo p, const QString &autoName) {
        p.autoTagNames = {QStringLiteral("photo"), autoName};
        return p;
    };
    QVector<Photo> photos{
        withAuto(makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {dog, landscape},
                           {QStringLiteral("dog")}), QStringLiteral("landscape")),
        withAuto(makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {dog, portrait},
                           {QStringLiteral("dog")}), QStringLiteral("portrait")),
        withAuto(makePhoto(12, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {portrait}),
                 QStringLiteral("portrait")),
    };
    m_source->setPhotos(photos);
    oql::EvalContext ctx;
    ctx.autoTagIds = {portrait, landscape};
    m_proxy->setEvalContext(ctx);

    m_proxy->setMatchAll(true);
    m_proxy->setSelectedTagIds({portrait, dog});
    QCOMPARE(m_proxy->count(), 1);
    QCOMPARE(proxyIds(), QList<int>{11}); // only the photo carrying both
}

void TestPhotoFilterModel::matchAnyAcceptsOneTag()
{
    const int dog = 1, park = 2;
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {dog}),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {dog, park}),
        makePhoto(12, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {park}),
        makePhoto(13, QStringLiteral("/p/d.jpg"), QStringLiteral("d.jpg"), {}),
    };
    m_source->setPhotos(photos);

    m_proxy->setMatchAll(false);
    m_proxy->setSelectedTagIds({dog, park});
    QCOMPARE(m_proxy->count(), 3); // a, b, c but not the untagged d
    QCOMPARE(proxyIds(), (QList<int>{10, 11, 12}));
}

void TestPhotoFilterModel::searchMatchesNameAndTagFolded()
{
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/sunset.jpg"), QStringLiteral("sunset.jpg")),
        makePhoto(11, QStringLiteral("/p/IMG_1.jpg"), QStringLiteral("IMG_1.jpg"),
                  {1}, {QStringLiteral("Café")}),
        makePhoto(12, QStringLiteral("/p/IMG_2.jpg"), QStringLiteral("IMG_2.jpg"),
                  {2}, {QStringLiteral("mountain")}),
    };
    m_source->setPhotos(photos);

    // Matches a file name.
    m_proxy->setSearchText(QStringLiteral("sunset"));
    QCOMPARE(proxyIds(), QList<int>{10});

    // Matches a tag name, accent- and case-insensitively ("cafe" finds "Café").
    m_proxy->setSearchText(QStringLiteral("cafe"));
    QCOMPARE(proxyIds(), QList<int>{11});

    // No match.
    m_proxy->setSearchText(QStringLiteral("zzz"));
    QCOMPARE(m_proxy->count(), 0);

    // Clearing the search shows everything again.
    m_proxy->setSearchText(QString());
    QCOMPARE(m_proxy->count(), 3);
}

void TestPhotoFilterModel::searchMatchesTagAliases()
{
    const int forest = 1;
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"),
                  {forest}, {QStringLiteral("forest")}),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg")),
    };
    m_source->setPhotos(photos);
    m_source->setTagAliases({{forest, {QStringLiteral("woods"), QStringLiteral("forêts")}}});

    // Searching an alias finds the photo carrying its canonical tag.
    m_proxy->setSearchText(QStringLiteral("woods"));
    QCOMPARE(proxyIds(), QList<int>{10});

    // Accent-/case-folded like tag names ("forets" finds the "forêts" alias).
    m_proxy->setSearchText(QStringLiteral("FORETS"));
    QCOMPARE(proxyIds(), QList<int>{10});

    // Dropping the aliases stops the match.
    m_source->setTagAliases({});
    m_proxy->setSearchText(QStringLiteral("woods"));
    QCOMPARE(m_proxy->count(), 0);
}

void TestPhotoFilterModel::dedupeHidesDuplicates()
{
    Photo original = makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"));
    Photo dup = makePhoto(11, QStringLiteral("/p/copy.jpg"), QStringLiteral("copy.jpg"));
    dup.isDuplicate = true;
    m_source->setPhotos({original, dup});

    // Dedupe is on by default (ungrouped view): the duplicate is hidden.
    QVERIFY(m_proxy->dedupe());
    QCOMPARE(proxyIds(), QList<int>{10});

    // Folder/timeline views turn it off and show every copy.
    m_proxy->setDedupe(false);
    QCOMPARE(m_proxy->count(), 2);
}

void TestPhotoFilterModel::naturalSortOrder()
{
    // Inserted out of order and with numbers that sort wrong lexically.
    QVector<Photo> photos{
        makePhoto(1, QStringLiteral("/p/IMG_10.jpg"), QStringLiteral("IMG_10.jpg")),
        makePhoto(2, QStringLiteral("/p/IMG_2.jpg"), QStringLiteral("IMG_2.jpg")),
        makePhoto(3, QStringLiteral("/p/IMG_1.jpg"), QStringLiteral("IMG_1.jpg")),
        makePhoto(4, QStringLiteral("/p/IMG_100.jpg"), QStringLiteral("IMG_100.jpg")),
    };
    m_source->setPhotos(photos);

    // Numeric-aware: 1 < 2 < 10 < 100, not the lexical 1,10,100,2.
    QCOMPARE(proxyIds(), (QList<int>{3, 2, 1, 4}));
}

void TestPhotoFilterModel::narrowFilterChangeKeepsRowSignals()
{
    QVector<Photo> photos;
    for (int i = 0; i < 400; ++i)
        photos.append(makePhoto(i, QStringLiteral("/p/%1.jpg").arg(i, 4, 10, QLatin1Char('0')),
                                QStringLiteral("%1.jpg").arg(i, 4, 10, QLatin1Char('0'))));
    photos.append(makePhoto(400, QStringLiteral("/p/zebra.jpg"), QStringLiteral("zebra.jpg")));
    m_source->setPhotos(photos);
    QCOMPARE(m_proxy->rowCount(), 401);

    QSignalSpy removed(m_proxy, &QAbstractItemModel::rowsRemoved);
    QSignalSpy inserted(m_proxy, &QAbstractItemModel::rowsInserted);
    QSignalSpy layout(m_proxy, &QAbstractItemModel::layoutChanged);

    m_proxy->setSearchText(QStringLiteral("0")); // hides only zebra.jpg
    QCOMPARE(m_proxy->rowCount(), 400);
    QCOMPARE(removed.size(), 1);
    QCOMPARE(layout.size(), 0);

    m_proxy->setSearchText(QString()); // brings the one row back
    QCOMPARE(m_proxy->rowCount(), 401);
    QCOMPARE(inserted.size(), 1);
    QCOMPARE(layout.size(), 0);
}

void TestPhotoFilterModel::broadFilterChangeCoalescesIntoOneLayoutChange()
{
    // Names alternate sea/sky down the (name-sorted) grid, so hiding one of the
    // two flips every other row: 200 separate ranges if announced row by row.
    QVector<Photo> photos;
    for (int i = 0; i < 400; ++i) {
        const QString name = QStringLiteral("%1-%2.jpg")
            .arg(i, 4, 10, QLatin1Char('0')).arg(i % 2 ? QStringLiteral("sky") : QStringLiteral("sea"));
        photos.append(makePhoto(i, QStringLiteral("/p/") + name, name));
    }
    m_source->setPhotos(photos);
    QCOMPARE(m_proxy->rowCount(), 400);

    QSignalSpy removed(m_proxy, &QAbstractItemModel::rowsRemoved);
    QSignalSpy inserted(m_proxy, &QAbstractItemModel::rowsInserted);
    QSignalSpy layout(m_proxy, &QAbstractItemModel::layoutChanged);
    QSignalSpy count(m_proxy, &PhotoFilterModel::countChanged);

    m_proxy->setSearchText(QStringLiteral("sea"));
    QCOMPARE(m_proxy->rowCount(), 200);
    QCOMPARE(removed.size(), 0);
    QCOMPARE(layout.size(), 1);
    QVERIFY(count.size() >= 1);

    // The order and the id mapping survive the coalesced change.
    QCOMPARE(m_proxy->idAt(0), 0);
    QCOMPARE(m_proxy->idAt(1), 2);
    QCOMPARE(m_proxy->rowOfId(1), -1);

    m_proxy->setSearchText(QString()); // every other row comes back: broad again
    QCOMPARE(m_proxy->rowCount(), 400);
    QCOMPARE(inserted.size(), 0);
    QCOMPARE(layout.size(), 2);
    QCOMPARE(m_proxy->idAt(1), 1);
}

void TestPhotoFilterModel::albumQueryRefreshKeepsRowSignals()
{
    const int sea = 1, sky = 2;
    QVector<Photo> photos;
    for (int i = 0; i < 400; ++i) {
        const QString name = QStringLiteral("%1.jpg").arg(i, 4, 10, QLatin1Char('0'));
        photos.append(makePhoto(i, QStringLiteral("/p/") + name, name, {i % 2 ? sky : sea}));
    }
    m_source->setPhotos(photos);
    oql::Node current = oql::Node::tag(sea);
    m_proxy->setAlbumQueryResolver([&](int) { return current; });
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1001);
    QCOMPARE(m_proxy->rowCount(), 200);

    QSignalSpy removed(m_proxy, &QAbstractItemModel::rowsRemoved);
    QSignalSpy inserted(m_proxy, &QAbstractItemModel::rowsInserted);
    QSignalSpy layout(m_proxy, &QAbstractItemModel::layoutChanged);

    // The album now means the other half: every row flips (the shown block
    // leaves, 200 rows arrive one sorted insert each — well past the broad
    // threshold), yet it is announced as row changes, not a layout change.
    current = oql::Node::tag(sky);
    m_proxy->refreshAlbumQuery();
    QCOMPARE(m_proxy->rowCount(), 200);
    QCOMPARE(m_proxy->idAt(0), 1);
    QCOMPARE(layout.size(), 0);
    QVERIFY(removed.size() >= 1);
    QVERIFY(inserted.size() >= 1);

    // Likewise for a new eval context under a category query.
    current = oql::Node::category(9);
    m_proxy->refreshAlbumQuery();
    QCOMPARE(m_proxy->rowCount(), 0);
    oql::EvalContext ctx;
    ctx.tagCategory = {{sea, 9}};
    m_proxy->setEvalContext(ctx);
    QCOMPARE(m_proxy->rowCount(), 200);
    QCOMPARE(layout.size(), 0);
}

void TestPhotoFilterModel::containsIdTracksVisibility()
{
    const int dog = 1;
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {dog}),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg")),
    };
    m_source->setPhotos(photos);

    m_proxy->setSelectedTagIds({dog});
    QVERIFY(m_proxy->containsId(10));   // passes the filter
    QVERIFY(!m_proxy->containsId(11));  // filtered out
    QVERIFY(!m_proxy->containsId(999)); // not in the source at all

    // rowOfId is the proxy row behind containsId: the shown photo's row, -1 for
    // a hidden or unknown one, and it follows the sort order, not the source.
    QCOMPARE(m_proxy->rowOfId(10), 0);
    QCOMPARE(m_proxy->rowOfId(11), -1);
    QCOMPARE(m_proxy->rowOfId(999), -1);
    m_proxy->setSelectedTagIds({});
    QCOMPARE(m_proxy->rowOfId(11), 1);
    m_proxy->setSortAscending(false); // by name, descending: b before a
    QCOMPARE(m_proxy->rowOfId(11), 0);
    QCOMPARE(m_proxy->rowOfId(10), 1);
}

// --- Folder-view directory gate ---------------------------------------------

void TestPhotoFilterModel::folderModeRootShowsOrphansOnly()
{
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/lib/a.jpg"), QStringLiteral("a.jpg")),
        makePhoto(2, QStringLiteral("/lib/sub/b.jpg"), QStringLiteral("b.jpg")),
        makePhoto(3, QStringLiteral("/orphan/c.jpg"), QStringLiteral("c.jpg")),
    });
    m_proxy->setFolderRoots({QStringLiteral("/lib")});

    // Folder-view root with no search: only orphans (photos under no root) show.
    m_proxy->applyView(/*dedupe=*/false, PhotoFilterModel::SortByName, /*ascending=*/true,
                       /*folderMode=*/true, /*folderPath=*/QString());
    QCOMPARE(proxyIds(), QList<int>{3});
}

void TestPhotoFilterModel::folderModeInsideShowsImmediateChildren()
{
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/lib/a.jpg"), QStringLiteral("a.jpg")),     // immediate child
        makePhoto(2, QStringLiteral("/lib/sub/b.jpg"), QStringLiteral("b.jpg")), // nested, excluded
        makePhoto(3, QStringLiteral("/other/c.jpg"), QStringLiteral("c.jpg")),   // elsewhere
    });

    // Inside "/lib": only photos directly in that directory, not nested deeper
    // (those are reached by descending into the subfolder).
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, /*folderMode=*/true,
                       /*folderPath=*/QStringLiteral("/lib"));
    QCOMPARE(proxyIds(), QList<int>{1});
}

void TestPhotoFilterModel::folderModeSearchFlattensSubtree()
{
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/lib/IMG1.jpg"), QStringLiteral("IMG1.jpg")),
        makePhoto(2, QStringLiteral("/lib/sub/IMG2.jpg"), QStringLiteral("IMG2.jpg")),
        makePhoto(3, QStringLiteral("/outside/IMG3.jpg"), QStringLiteral("IMG3.jpg")),
    });

    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, /*folderMode=*/true,
                       /*folderPath=*/QStringLiteral("/lib"));
    // Searching flattens the folder to its whole subtree: the nested IMG2 now shows
    // alongside the immediate IMG1, but IMG3 outside "/lib" stays out.
    m_proxy->setSearchText(QStringLiteral("img"));
    QCOMPARE(proxyIds(), (QList<int>{1, 2}));
}

// --- Timeline (date sort + month sections) ----------------------------------

void TestPhotoFilterModel::sortByDateNewestFirstUndatedLast()
{
    const qint64 mar20 = QDateTime(QDate(2024, 3, 20), QTime(12, 0)).toSecsSinceEpoch();
    const qint64 mar15 = QDateTime(QDate(2024, 3, 15), QTime(12, 0)).toSecsSinceEpoch();
    const qint64 dec15 = QDateTime(QDate(2023, 12, 15), QTime(12, 0)).toSecsSinceEpoch();

    m_source->setPhotos({
        datedPhoto(1, QStringLiteral("/p/a.jpg"), mar15),
        datedPhoto(2, QStringLiteral("/p/b.jpg"), mar20),
        datedPhoto(3, QStringLiteral("/p/c.jpg"), dec15),
        datedPhoto(4, QStringLiteral("/p/d.jpg"), 0), // undated
    });

    m_proxy->applyView(false, PhotoFilterModel::SortByDate, /*ascending=*/false, false, QString());
    // Newest first; the undated photo (takenAt 0) sorts last.
    QCOMPARE(proxyIds(), (QList<int>{2, 1, 3, 4}));
}

void TestPhotoFilterModel::sortByTagCountMostFirstThenName()
{
    m_source->setPhotos({
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"),
                  {1}, {QStringLiteral("x")}),                       // 1 tag
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"),
                  {1, 2, 3}, {QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")}), // 3
        makePhoto(12, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {}, {}),  // 0 tags
        makePhoto(13, QStringLiteral("/p/d.jpg"), QStringLiteral("d.jpg"),
                  {1, 2}, {QStringLiteral("x"), QStringLiteral("y")}),               // 2 tags
        makePhoto(14, QStringLiteral("/p/aa.jpg"), QStringLiteral("aa.jpg"),
                  {4}, {QStringLiteral("w")}),                       // 1 tag (ties with a.jpg)
    });

    m_proxy->applyView(false, PhotoFilterModel::SortByTagCount, /*ascending=*/false, false, QString());
    // Most-tagged first; a tie (10 and 14, one tag each) breaks on the file name
    // ("a.jpg" before "aa.jpg"); the untagged photo sorts last.
    QCOMPARE(proxyIds(), (QList<int>{11, 13, 10, 14, 12}));
}

void TestPhotoFilterModel::monthGroupsSectionsOverDateOrder()
{
    const qint64 mar20 = QDateTime(QDate(2024, 3, 20), QTime(12, 0)).toSecsSinceEpoch();
    const qint64 mar15 = QDateTime(QDate(2024, 3, 15), QTime(12, 0)).toSecsSinceEpoch();
    const qint64 dec15 = QDateTime(QDate(2023, 12, 15), QTime(12, 0)).toSecsSinceEpoch();

    m_source->setPhotos({
        datedPhoto(1, QStringLiteral("/p/a.jpg"), mar15),
        datedPhoto(2, QStringLiteral("/p/b.jpg"), mar20),
        datedPhoto(3, QStringLiteral("/p/c.jpg"), dec15),
        datedPhoto(4, QStringLiteral("/p/d.jpg"), 0),
    });
    m_proxy->applyView(false, PhotoFilterModel::SortByDate, /*ascending=*/false, false, QString());

    const QVariantList groups = m_proxy->monthGroups();
    QCOMPARE(groups.size(), 3); // 2024-03, 2023-12, then undated

    // Month keys are computed the same way the model does (local time), so derive
    // the expected keys rather than hard-coding them.
    const QString marKey = QDateTime::fromSecsSinceEpoch(mar20).toString(QStringLiteral("yyyy-MM"));
    const QString decKey = QDateTime::fromSecsSinceEpoch(dec15).toString(QStringLiteral("yyyy-MM"));

    const QVariantMap g0 = groups.at(0).toMap();
    QCOMPARE(g0.value(QStringLiteral("key")).toString(), marKey);
    QCOMPARE(g0.value(QStringLiteral("firstRow")).toInt(), 0);
    QCOMPARE(g0.value(QStringLiteral("count")).toInt(), 2); // the two March photos

    const QVariantMap g1 = groups.at(1).toMap();
    QCOMPARE(g1.value(QStringLiteral("key")).toString(), decKey);
    QCOMPARE(g1.value(QStringLiteral("firstRow")).toInt(), 2);
    QCOMPARE(g1.value(QStringLiteral("count")).toInt(), 1);

    const QVariantMap g2 = groups.at(2).toMap();
    QCOMPARE(g2.value(QStringLiteral("key")).toString(), QStringLiteral("0000-00"));
    QCOMPARE(g2.value(QStringLiteral("label")).toString(), QStringLiteral("Undated"));
    QCOMPARE(g2.value(QStringLiteral("firstRow")).toInt(), 3);
    QCOMPARE(g2.value(QStringLiteral("count")).toInt(), 1);
}

// --- Album view -------------------------------------------------------------

void TestPhotoFilterModel::albumModeInsideFiltersByAlbumQuery()
{
    const int albumA = 100, albumB = 200;
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {albumA}),
        makePhoto(2, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {albumB}),
        makePhoto(3, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {albumA, albumB}),
        makePhoto(4, QStringLiteral("/p/d.jpg"), QStringLiteral("d.jpg"), {}),
    });
    // The library resolves an album id to its membership tree: a regular album
    // is one Album leaf; a smart album (ids 1000+ here) its saved query, which for
    // the legacy all/any forms is a flat AND/OR of tags.
    m_proxy->setAlbumQueryResolver([&](int id) -> oql::Node {
        if (id == 1001) return oql::fromTagSet({albumA, albumB}, /*matchAll=*/false);
        if (id == 1002) return oql::fromTagSet({albumA, albumB}, /*matchAll=*/true);
        return oql::Node::album(id);
    });

    // A regular album: show only its members.
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), /*albumMode=*/true,
                       /*albumId=*/albumA);
    QCOMPARE(proxyIds(), (QList<int>{1, 3}));

    // A smart album in OR mode: carry any of its tags.
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1001);
    QCOMPARE(proxyIds(), (QList<int>{1, 2, 3}));

    // A smart album in AND mode: carry every tag.
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1002);
    QCOMPARE(proxyIds(), QList<int>{3});

    // Leaving album mode drops the gate even if an album id is passed.
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), false, 1002);
    QCOMPARE(proxyIds(), (QList<int>{1, 2, 3, 4}));
}

void TestPhotoFilterModel::albumModeEvaluatesFullQueries()
{
    // The gate is the OQL evaluator, so a smart album can use the whole language:
    // negation, categories (via the eval context), favorites and untagged.
    const int beach = 1, people = 2, paris = 3, fav = 50, trip = 60, autoPhoto = 90;
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {beach}),
        makePhoto(2, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {beach, people}),
        makePhoto(3, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {paris, fav}),
        makePhoto(4, QStringLiteral("/p/d.jpg"), QStringLiteral("d.jpg"), {trip, autoPhoto}),
        makePhoto(5, QStringLiteral("/p/e.jpg"), QStringLiteral("e.jpg"), {}),
    });
    oql::EvalContext ctx;
    ctx.favoritesTagId = fav;
    ctx.albumTagIds = {fav, trip};
    ctx.tagCategory = {{paris, 7}};
    ctx.autoTagIds = {autoPhoto}; // automatic tags don't make a photo tagged either
    m_proxy->setEvalContext(ctx);
    m_proxy->setAlbumQueryResolver([&](int id) -> oql::Node {
        switch (id) {
        case 1001: return oql::Node::andOf({oql::Node::tag(beach), oql::Node::notOf(oql::Node::tag(people))});
        case 1002: return oql::Node::orOf({oql::Node::category(7), oql::Node::favorite()});
        case 1003: return oql::Node::untagged();
        case 1004: return oql::Node::missing(QStringLiteral("gone"));
        default: return oql::Node::andOf({});
        }
    });
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1001);
    QCOMPARE(proxyIds(), QList<int>{1});              // beach -people
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1002);
    QCOMPARE(proxyIds(), QList<int>{3});              // cat:Place | is:fav
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1003);
    QCOMPARE(proxyIds(), (QList<int>{4, 5}));         // is:untagged ignores album membership
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1004);
    QCOMPARE(m_proxy->count(), 0);                    // a missing term matches nothing
}

void TestPhotoFilterModel::albumModeRefreshesWhenQueryChanges()
{
    const int beach = 1, sunset = 2;
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {beach}),
        makePhoto(2, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {sunset}),
    });
    // The resolver reads live state, as Library's does from its expanded trees.
    oql::Node current = oql::Node::tag(beach);
    m_proxy->setAlbumQueryResolver([&](int) { return current; });
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1001);
    QCOMPARE(proxyIds(), QList<int>{1});

    // The album's definition changed (or a nested album it refers to did):
    // refreshAlbumQuery re-resolves without a full applyView.
    current = oql::Node::tag(sunset);
    m_proxy->refreshAlbumQuery();
    QCOMPARE(proxyIds(), QList<int>{2});

    // A category-dependent query reacts to a new eval context too.
    current = oql::Node::category(9);
    m_proxy->refreshAlbumQuery();
    QCOMPARE(m_proxy->count(), 0);
    oql::EvalContext ctx;
    ctx.tagCategory = {{beach, 9}};
    m_proxy->setEvalContext(ctx);
    QCOMPARE(proxyIds(), QList<int>{1});
}

void TestPhotoFilterModel::albumModeListLevelFlattenedSearch()
{
    const int albumA = 100, albumB = 200;
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/p/a.jpg"), QStringLiteral("beach.jpg"), {albumA}),
        makePhoto(2, QStringLiteral("/p/b.jpg"), QStringLiteral("beach2.jpg"), {}),      // in no album
        makePhoto(3, QStringLiteral("/p/c.jpg"), QStringLiteral("mountain.jpg"), {albumB}),
    });
    m_proxy->setAlbumTagIds({albumA, albumB});

    // Album-list level (no album selected): a grid of tiles, so no photos show...
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), /*albumMode=*/true,
                       /*albumId=*/0);
    QCOMPARE(m_proxy->count(), 0);

    // ...until a search flattens to "photos in any album matching the text". The
    // photo in no album (beach2) is excluded despite matching the search term.
    m_proxy->setSearchText(QStringLiteral("beach"));
    QCOMPARE(proxyIds(), QList<int>{1});
}

void TestPhotoFilterModel::advancedQueryGateCombinesWithSelection()
{
    const int beach = 1, sunset = 2, people = 3;
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {beach}),
        makePhoto(2, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg"), {beach, sunset}),
        makePhoto(3, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg"), {beach, sunset, people}),
        makePhoto(4, QStringLiteral("/p/d.jpg"), QStringLiteral("d.jpg"), {sunset}),
    });
    QVERIFY(!m_proxy->hasAdvancedQuery());
    // beach -people, on its own.
    m_proxy->setAdvancedQuery(oql::Node::andOf({oql::Node::tag(beach), oql::Node::notOf(oql::Node::tag(people))}));
    QVERIFY(m_proxy->hasAdvancedQuery());
    QCOMPARE(proxyIds(), (QList<int>{1, 2}));
    // Combined with the sidebar selection: both must hold.
    m_proxy->setSelectedTagIds({sunset});
    QCOMPARE(proxyIds(), QList<int>{2});
    // And with the search.
    m_proxy->setSearchText(QStringLiteral("zzz"));
    QCOMPARE(m_proxy->count(), 0);
    m_proxy->setSearchText(QString());
    // Replacing the query re-filters; clearing it lifts the gate.
    m_proxy->setAdvancedQuery(oql::Node::tag(people));
    QCOMPARE(proxyIds(), QList<int>{3});
    m_proxy->clearAdvancedQuery();
    QVERIFY(!m_proxy->hasAdvancedQuery());
    QCOMPARE(proxyIds(), (QList<int>{2, 3, 4}));
    m_proxy->setSelectedTagIds({});
    QCOMPARE(proxyIds(), (QList<int>{1, 2, 3, 4}));
}

namespace {
// A complete fingerprint set with the given full frame and center-square
// window; the other windows are fillers at least 32 bits from everything else
// used here, so only the intended pairs are ever close.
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
} // namespace

void TestPhotoFilterModel::likeTermReachesEverySurface()
{
    const quint64 kFull = 0xF0F0F0F0F0F0F0F0ULL;   // the reference's full frame
    const quint64 kSquare = 0x0F0F0F0F0F0F0F0FULL; // its center square: 64 bits away
    const quint64 kOther = 0x00FF00FF00FF00FFULL;  // 32 bits from both
    const int tagged = 7;
    Photo ref = makePhoto(1, QStringLiteral("/p/ref.jpg"), QStringLiteral("ref.jpg"), {tagged});
    ref.fingerprints = setOf(kFull, kSquare);
    Photo crop = makePhoto(2, QStringLiteral("/p/crop.jpg"), QStringLiteral("crop.jpg"), {tagged});
    crop.fingerprints = setOf(kSquare, kOther); // the reference's square, as a full frame
    Photo copy = makePhoto(3, QStringLiteral("/p/copy.jpg"), QStringLiteral("copy.jpg"));
    copy.fingerprints = setOf(kFull, kSquare);
    Photo other = makePhoto(4, QStringLiteral("/p/other.jpg"), QStringLiteral("other.jpg"), {tagged});
    other.fingerprints = setOf(kOther, kOther);
    Photo pending = makePhoto(5, QStringLiteral("/p/pending.jpg"), QStringLiteral("pending.jpg"), {tagged});
    m_source->setPhotos({ref, crop, copy, other, pending});

    const QString hash = QStringLiteral("3fa9c2d1e0aa1111");
    const oql::Node close = oql::Node::similar(ref.fingerprints, fingerprint::Tier::Close, hash, ref.fileName);
    const oql::Node near = oql::Node::similar(ref.fingerprints, fingerprint::Tier::Near, hash, ref.fileName);

    // Name order throughout: copy (3), crop (2), other (4), pending (5), ref (1).
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), false, 0);

    // The Advanced gate: close reaches the crop through the window rule, near
    // compares full frames only. The pending photo never matches.
    m_proxy->setAdvancedQuery(close);
    QCOMPARE(proxyIds(), (QList<int>{3, 2, 1}));
    m_proxy->setAdvancedQuery(near);
    QCOMPARE(proxyIds(), (QList<int>{3, 1}));
    m_proxy->setAdvancedQuery(oql::Node::notOf(near));
    QCOMPARE(proxyIds(), (QList<int>{2, 4, 5}));
    // Combined with the sidebar selection.
    m_proxy->setAdvancedQuery(close);
    m_proxy->setSelectedTagIds({tagged});
    QCOMPARE(proxyIds(), (QList<int>{2, 1}));
    m_proxy->setSelectedTagIds({});
    m_proxy->clearAdvancedQuery();
    QCOMPARE(m_proxy->count(), 5);

    // The album gate: a smart album whose query is the like term.
    m_proxy->setAlbumQueryResolver([&](int id) -> oql::Node {
        if (id == 1001) return close;
        if (id == 1002) return oql::Node::andOf({oql::Node::tag(tagged), near});
        return oql::Node::album(id);
    });
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), /*albumMode=*/true, 1001);
    QCOMPARE(proxyIds(), (QList<int>{3, 2, 1}));
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1002);
    QCOMPARE(proxyIds(), QList<int>{1});
    // With the sidebar selection on top of the album gate.
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), true, 1001);
    m_proxy->setSelectedTagIds({tagged});
    QCOMPARE(proxyIds(), (QList<int>{2, 1}));
    m_proxy->setSelectedTagIds({});

    // A reference the pass has not reached matches nothing, negated everything.
    const oql::Node blank = oql::Node::similar(fingerprint::Set(), fingerprint::Tier::Loose, hash, ref.fileName);
    m_proxy->applyView(false, PhotoFilterModel::SortByName, true, false, QString(), false, 0);
    m_proxy->setAdvancedQuery(blank);
    QCOMPARE(m_proxy->count(), 0);
    m_proxy->setAdvancedQuery(oql::Node::notOf(blank));
    QCOMPARE(m_proxy->count(), 5);
}

// --- Misc ordering / combinations / bounds ----------------------------------

void TestPhotoFilterModel::folderFirstGroupsByFolder()
{
    m_source->setPhotos({
        makePhoto(1, QStringLiteral("/b/2.jpg"), QStringLiteral("2.jpg")),
        makePhoto(2, QStringLiteral("/a/9.jpg"), QStringLiteral("9.jpg")),
        makePhoto(3, QStringLiteral("/a/1.jpg"), QStringLiteral("1.jpg")),
        makePhoto(4, QStringLiteral("/b/1.jpg"), QStringLiteral("1.jpg")),
    });

    m_proxy->setFolderFirst(true);
    // Grouped by containing folder (/a before /b), then by natural file name
    // within each folder: /a/1, /a/9, /b/1, /b/2.
    QCOMPARE(proxyIds(), (QList<int>{3, 2, 4, 1}));
}

void TestPhotoFilterModel::combinedTagAndSearchFilters()
{
    const int dog = 1, cat = 2;
    m_source->setPhotos({
        makePhoto(10, QStringLiteral("/p/park1.jpg"), QStringLiteral("park.jpg"), {dog}),
        makePhoto(11, QStringLiteral("/p/beach.jpg"), QStringLiteral("beach.jpg"), {dog}),
        makePhoto(12, QStringLiteral("/p/park2.jpg"), QStringLiteral("park.jpg"), {cat}),
    });

    // Tag filter and text search stack: must carry the tag AND match the text.
    m_proxy->setSelectedTagIds({dog});
    m_proxy->setSearchText(QStringLiteral("park"));
    QCOMPARE(proxyIds(), QList<int>{10}); // dog + "park" name; 11 fails text, 12 fails tag
}

void TestPhotoFilterModel::accessorsHandleOutOfRange()
{
    m_source->setPhotos({
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg")),
    });

    // Valid row.
    QCOMPARE(m_proxy->idAt(0), 10);
    QVERIFY(!m_proxy->sourceAt(0).isEmpty());
    QVERIFY(!m_proxy->photoAt(0).isEmpty());

    // Out-of-range rows return safe empties rather than crashing or asserting.
    QCOMPARE(m_proxy->idAt(-1), -1);
    QCOMPARE(m_proxy->idAt(999), -1);
    QVERIFY(m_proxy->sourceAt(-1).isEmpty());
    QVERIFY(m_proxy->sourceAt(999).isEmpty());
    QVERIFY(m_proxy->photoAt(-1).isEmpty());
    QVERIFY(m_proxy->photoAt(999).isEmpty());
}

void TestPhotoFilterModel::setPhotosSkipsResetWhenUnchanged()
{
    const int dog = 1;
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg"), {dog}),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg")),
    };
    m_source->setPhotos(photos);

    QSignalSpy resets(m_source, &QAbstractItemModel::modelReset);

    // Re-setting an identical set must not reset the model — that reset is what
    // tears down every delegate and blinks the thumbnails on a no-op launch reload.
    m_source->setPhotos(photos);
    QCOMPARE(resets.count(), 0);

    // A real change (a favorite flips) is signalled for that row, not by a reset.
    QSignalSpy changed(m_source, &QAbstractItemModel::dataChanged);
    photos[1].favorite = true;
    m_source->setPhotos(photos);
    QCOMPARE(resets.count(), 0);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toModelIndex().row(), 1);
    QVERIFY(m_source->photoById(11).favorite);
}

void TestPhotoFilterModel::setPhotosSplicesRemovalsInsertionsAndEdits()
{
    const int dog = 1, cat = 2;
    QVector<Photo> photos;
    for (int id = 10; id < 18; ++id)
        photos.append(makePhoto(id, QStringLiteral("/p/%1.jpg").arg(id), QStringLiteral("%1.jpg").arg(id)));
    m_source->setPhotos(photos);

    QSignalSpy resets(m_source, &QAbstractItemModel::modelReset);
    QSignalSpy removed(m_source, &QAbstractItemModel::rowsRemoved);
    QSignalSpy inserted(m_source, &QAbstractItemModel::rowsInserted);
    QSignalSpy changed(m_source, &QAbstractItemModel::dataChanged);

    // The reload after a tag edit plus a trash and an import: rows 11-12 are gone,
    // 15 is gone, 13 gained tags, a photo was added before 14 and two at the end.
    QVector<Photo> next;
    next.append(photos.at(0));                                                         // 10
    Photo tagged = photos.at(3);                                                      // 13
    tagged.tagIds = {dog, cat};
    tagged.tagNames = {QStringLiteral("cat"), QStringLiteral("dog")};
    next.append(tagged);
    next.append(makePhoto(30, QStringLiteral("/p/30.jpg"), QStringLiteral("30.jpg")));
    next.append(photos.at(4));                                                         // 14
    next.append(photos.at(6));                                                         // 16
    next.append(photos.at(7));                                                         // 17
    next.append(makePhoto(31, QStringLiteral("/p/31.jpg"), QStringLiteral("31.jpg")));
    next.append(makePhoto(32, QStringLiteral("/p/32.jpg"), QStringLiteral("32.jpg")));
    m_source->setPhotos(next);

    QCOMPARE(resets.count(), 0);
    // Two removal runs (11-12, then 15), two insertion runs (30; 31-32), one edit.
    QCOMPARE(removed.count(), 2);
    QCOMPARE(inserted.count(), 2);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toModelIndex().row(), 1); // 13's new row

    // The model equals the new set, row lookups follow, and the search blob of the
    // edited row was rebuilt (so a search for its new tag finds it).
    QCOMPARE(m_source->photos().size(), next.size());
    for (int i = 0; i < next.size(); ++i) {
        QCOMPARE(m_source->photos().at(i).id, next.at(i).id);
        QCOMPARE(m_source->rowForId(next.at(i).id), i);
    }
    QVERIFY(m_source->rowForId(11) < 0);
    QVERIFY(m_source->photoById(13).searchFold.contains(QStringLiteral("dog")));
    // The proxy tracked the splices row by row.
    QCOMPARE(proxyIds(), (QList<int>{10, 13, 14, 16, 17, 30, 31, 32}));
}

void TestPhotoFilterModel::setPhotosResetsOnReorderOrEmptySet()
{
    QVector<Photo> photos{
        makePhoto(10, QStringLiteral("/p/a.jpg"), QStringLiteral("a.jpg")),
        makePhoto(11, QStringLiteral("/p/b.jpg"), QStringLiteral("b.jpg")),
        makePhoto(12, QStringLiteral("/p/c.jpg"), QStringLiteral("c.jpg")),
    };
    m_source->setPhotos(photos);
    QSignalSpy resets(m_source, &QAbstractItemModel::modelReset);

    // Survivors out of order: splicing can't express it, so the model resets.
    std::swap(photos[0], photos[2]);
    m_source->setPhotos(photos);
    QCOMPARE(resets.count(), 1);
    QCOMPARE(proxyIds(), (QList<int>{10, 11, 12})); // the proxy still sorts by name

    // Emptying, and filling from empty, reset too.
    m_source->setPhotos({});
    QCOMPARE(resets.count(), 2);
    QCOMPARE(m_source->rowCount(), 0);
    m_source->setPhotos(photos);
    QCOMPARE(resets.count(), 3);
    QCOMPARE(m_source->rowCount(), 3);
}

// Custom entry point instead of QTEST_GUILESS_MAIN: PhotoFilterModel sorts with a
// QCollator in numeric mode, and ICU only applies numeric collation under a real
// locale — the C/POSIX locale (common in minimal CI containers) silently degrades
// to lexical order. Pin a known locale so the natural-sort assertion is
// deterministic regardless of the host's configured locale. The app itself keeps
// following the user's locale; this only steers the test process.
int main(int argc, char *argv[])
{
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    QCoreApplication app(argc, argv);
    QTEST_SET_MAIN_SOURCE_PATH
    TestPhotoFilterModel tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_photofiltermodel.moc"
