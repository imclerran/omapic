// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include "autotags.h"

// The automatic tag vocabulary (photo/video, portrait/landscape/square) and the
// orientation classifier. Everything the auto-tagging feature stores or filters
// on goes through these names, so a drift here would orphan stored tags.
class TestAutoTags : public QObject {
    Q_OBJECT

private slots:
    void classifiesByDisplaySize();
    void namesRoundTrip();
};

void TestAutoTags::classifiesByDisplaySize()
{
    using autotags::Kind;
    QCOMPARE(autotags::classify(false, 4000, 3000), (QVector<Kind>{Kind::Photo, Kind::Landscape}));
    QCOMPARE(autotags::classify(false, 3000, 4000), (QVector<Kind>{Kind::Photo, Kind::Portrait}));
    QCOMPARE(autotags::classify(true, 1920, 1080), (QVector<Kind>{Kind::Video, Kind::Landscape}));
    QCOMPARE(autotags::classify(false, 1000, 1000), (QVector<Kind>{Kind::Photo, Kind::Square}));
    QCOMPARE(autotags::classify(false, 1000, 970), (QVector<Kind>{Kind::Photo, Kind::Square}));   // ratio 0.97: square
    QCOMPARE(autotags::classify(false, 970, 1000), (QVector<Kind>{Kind::Photo, Kind::Square}));
    QCOMPARE(autotags::classify(false, 1000, 969), (QVector<Kind>{Kind::Photo, Kind::Landscape})); // 0.969: not square
    QCOMPARE(autotags::classify(false, 969, 1000), (QVector<Kind>{Kind::Photo, Kind::Portrait}));
    QCOMPARE(autotags::classify(false, 0, 0), (QVector<Kind>{Kind::Photo}));   // unreadable: media type only
    QCOMPARE(autotags::classify(true, 0, 1080), (QVector<Kind>{Kind::Video}));
}

void TestAutoTags::namesRoundTrip()
{
    QCOMPARE(autotags::storedName(autotags::Kind::Portrait), QStringLiteral("_auto:portrait"));
    QCOMPARE(autotags::displayName(autotags::Kind::Square), QStringLiteral("square"));
    QVERIFY(autotags::isStoredName(QStringLiteral("_auto:video")));
    QVERIFY(!autotags::isStoredName(QStringLiteral("video")));
    QCOMPARE(autotags::displayFromStored(QStringLiteral("_auto:landscape")), QStringLiteral("landscape"));
    QCOMPARE(autotags::displayFromStored(QStringLiteral("beach")), QStringLiteral("beach"));
    autotags::Kind k;
    QVERIFY(autotags::kindFromDisplayName(QStringLiteral("portrait"), k));
    QCOMPARE(k, autotags::Kind::Portrait);
    QVERIFY(!autotags::kindFromDisplayName(QStringLiteral("beach"), k));
    QCOMPARE(autotags::all().size(), 5);
    QCOMPARE(autotags::orientationName({QStringLiteral("photo"), QStringLiteral("square")}), QStringLiteral("square"));
    QCOMPARE(autotags::orientationName({QStringLiteral("video")}), QString());
}

QTEST_GUILESS_MAIN(TestAutoTags)
#include "tst_autotags.moc"
