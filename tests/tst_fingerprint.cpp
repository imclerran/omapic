// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include "fingerprint.h"

// The arithmetic behind `like:`: the tier table, Hamming distance, the tier
// rule over six-slot sets, and the stored forms (the 40-byte blob and the
// 16-hex literal). Pixels are tst_perceptualhash's business.
class TestFingerprint : public QObject {
    Q_OBJECT

private slots:
    void tierTable();
    void distanceAndTierRule();
    void emptySetsNeverMatch();
    void packAndHex();
};

void TestFingerprint::tierTable()
{
    using namespace fingerprint;
    QCOMPARE(allTiers().size(), 5);
    QCOMPARE(allTiers().first(), Tier::Same);
    QCOMPARE(tierName(Tier::Related), QStringLiteral("related"));
    Tier t;
    QVERIFY(tierFromName(QStringLiteral("LOOSE"), t));
    QCOMPARE(t, Tier::Loose);
    QVERIFY(!tierFromName(QStringLiteral("nearish"), t));
    QCOMPARE(kMaxDistance[int(Tier::Same)], 2);
    QCOMPARE(kMaxDistance[int(Tier::Loose)], 18);
    QCOMPARE(kDefaultTier, Tier::Near);
    for (Tier tier : allTiers())
        QVERIFY(!tierDetail(tier).isEmpty());
}

void TestFingerprint::distanceAndTierRule()
{
    using namespace fingerprint;
    QCOMPARE(distance(0, 0), 0);
    QCOMPARE(distance(0, ~0ULL), 64);
    QCOMPARE(distance(0b1011, 0b0001), 2);
    QCOMPARE(distance(0b1011, 0b0001), distance(0b0001, 0b1011));

    Set ref;
    ref.count = 6;
    ref.h[0] = 0;
    ref.h[2] = 0xF0F0; // the reference's square window
    Set photo;
    photo.count = 6;
    photo.h[0] = 0xF0F0; // the photo's full frame equals the reference's square window
    QCOMPARE(tierDistance(Tier::Near, ref, photo), distance(0, 0xF0F0)); // full vs full only
    QCOMPARE(tierDistance(Tier::Same, ref, photo), 8);
    QCOMPARE(tierDistance(Tier::Close, ref, photo), 0); // the window reaches it
    QVERIFY(!matches(Tier::Near, ref, photo));
    QVERIFY(matches(Tier::Close, ref, photo));
    // The other direction: the photo's window matches the reference's frame.
    QCOMPARE(tierDistance(Tier::Close, photo, ref), 0);
    QVERIFY(matches(Tier::Close, photo, ref));

    for (int j = 1; j < 6; ++j)
        photo.h[j] = ~0ULL; // noise in the photo's windows
    Set lit;
    lit.count = 1;
    lit.h[0] = 0; // a # literal: full frame only
    QCOMPARE(tierDistance(Tier::Close, lit, photo), 8); // lit full vs photo full beats the noisy windows
    QVERIFY(matches(Tier::Close, lit, photo));
    QVERIFY(!matches(Tier::Near, lit, photo));
}

void TestFingerprint::emptySetsNeverMatch()
{
    using namespace fingerprint;
    Set full;
    full.count = 6;
    Set none;
    QVERIFY(none.isNull());
    QVERIFY(!matches(Tier::Loose, full, none));
    QVERIFY(!matches(Tier::Loose, none, full));
    QCOMPARE(tierDistance(Tier::Loose, full, none), 64);
}

void TestFingerprint::packAndHex()
{
    using namespace fingerprint;
    Set s;
    s.count = 6;
    for (int i = 0; i < 6; ++i)
        s.h[i] = 0x0102030405060708ULL * (i + 1);
    const QByteArray rest = packRest(s);
    QCOMPARE(rest.size(), 40);
    QCOMPARE(quint8(rest[0]), quint8(0x02)); // big-endian: slot 1's high byte first
    Set back;
    QVERIFY(unpackRest(s.h[0], rest, back));
    QCOMPARE(back.count, 6);
    for (int i = 0; i < 6; ++i)
        QCOMPARE(back.h[i], s.h[i]);

    Set one;
    QVERIFY(unpackRest(42, QByteArray(), one));
    QCOMPARE(one.count, 1);
    QCOMPARE(one.h[0], 42ULL);
    QVERIFY(!unpackRest(1, QByteArray(39, 0), back));
    QVERIFY(packRest(one).isEmpty());

    QCOMPARE(toHex(0xA3F09C1E5B2D7F40ULL), QStringLiteral("a3f09c1e5b2d7f40"));
    QCOMPARE(toHex(0x1ULL), QStringLiteral("0000000000000001"));
    quint64 v = 0;
    QVERIFY(fromHex(u"A3F09C1E5B2D7F40", v));
    QCOMPARE(v, 0xA3F09C1E5B2D7F40ULL);
    QVERIFY(fromHex(QStringView(toHex(0xFFFFFFFFFFFFFFFFULL)), v));
    QCOMPARE(v, 0xFFFFFFFFFFFFFFFFULL);
    QVERIFY(!fromHex(u"a3f0", v));
    QVERIFY(!fromHex(u"a3f09c1e5b2d7f4g", v));
    QVERIFY(!fromHex(u"a3f09c1e5b2d7f400", v));
}

QTEST_GUILESS_MAIN(TestFingerprint)
#include "tst_fingerprint.moc"
