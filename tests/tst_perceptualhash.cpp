// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include "perceptualhash.h"
#include "thumbcache.h"

// The pHash and the six-window set over synthetic images: what survives a
// re-encode, what a mirror and a crop do to the full frame, and which window
// catches them. Then the decode helper's preference for the grid's cache.
class TestPerceptualHash : public QObject {
    Q_OBJECT

private slots:
    void reencodeAndResizeAreSame();
    void mirrorIsZeroAgainstMirrorWindow();
    void cropMatchesThroughWindowsOnly();
    void borderCropMatchesThroughInset();
    void distanceIsSymmetric();
    void differentImagesAreFar();
    void setOrderIsFixed();
    void nullImage();
    void decodeUsesThumbnailWhenLargeEnough();

private:
    // A scene with enough structure that crops and mirrors differ from the
    // frame: a diagonal gradient with filled shapes at fixed, off-center spots.
    static QImage scene(int w, int h, int variant = 0);
    static QImage reencoded(const QImage &img, int quality);
    static QImage mirrorOf(const QImage &img);
};

QImage TestPerceptualHash::mirrorOf(const QImage &img)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return img.flipped(Qt::Horizontal);
#else
    return img.mirrored(true, false);
#endif
}

QImage TestPerceptualHash::scene(int w, int h, int variant)
{
    QImage img(w, h, QImage::Format_RGB32);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, w, h);
    g.setColorAt(0.0, variant ? QColor(20, 40, 120) : QColor(230, 220, 180));
    g.setColorAt(1.0, variant ? QColor(200, 230, 255) : QColor(40, 30, 60));
    p.fillRect(img.rect(), g);
    p.setPen(Qt::NoPen);
    if (variant == 0) {
        p.setBrush(QColor(250, 250, 250));
        p.drawEllipse(QRectF(w * 0.08, h * 0.10, w * 0.22, h * 0.30));
        p.setBrush(QColor(15, 15, 15));
        p.drawRect(QRectF(w * 0.62, h * 0.55, w * 0.30, h * 0.35));
        p.setBrush(QColor(200, 40, 40));
        p.drawEllipse(QRectF(w * 0.40, h * 0.20, w * 0.12, h * 0.18));
        p.setBrush(QColor(40, 160, 60));
        p.drawRect(QRectF(w * 0.05, h * 0.70, w * 0.18, h * 0.08));
    } else {
        p.setBrush(QColor(255, 240, 200));
        p.drawRect(QRectF(w * 0.10, h * 0.60, w * 0.35, h * 0.25));
        p.setBrush(QColor(10, 10, 10));
        p.drawEllipse(QRectF(w * 0.55, h * 0.08, w * 0.35, h * 0.40));
        p.setBrush(QColor(240, 200, 30));
        p.drawEllipse(QRectF(w * 0.30, h * 0.30, w * 0.10, h * 0.14));
    }
    p.end();
    return img;
}

QImage TestPerceptualHash::reencoded(const QImage &img, int quality)
{
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPEG", quality);
    buf.close();
    QImage back;
    back.loadFromData(bytes, "JPEG");
    return back;
}

void TestPerceptualHash::reencodeAndResizeAreSame()
{
    const QImage orig = scene(1200, 800);
    const quint64 h0 = perceptualhash::hash(orig);
    QVERIFY(h0 != 0);
    QVERIFY(fingerprint::distance(h0, perceptualhash::hash(reencoded(orig, 50))) <= 3);
    QVERIFY(fingerprint::distance(h0, perceptualhash::hash(orig.scaled(600, 400, Qt::IgnoreAspectRatio, Qt::SmoothTransformation))) <= 3);
}

void TestPerceptualHash::mirrorIsZeroAgainstMirrorWindow()
{
    const QImage orig = scene(1200, 800);
    const fingerprint::Set set = perceptualhash::hashSet(orig);
    const quint64 mirror = perceptualhash::hash(mirrorOf(orig));
    QVERIFY(fingerprint::distance(mirror, set.h[1]) <= 1);
    QVERIFY(fingerprint::distance(mirror, set.h[0]) >= 15);
}

void TestPerceptualHash::cropMatchesThroughWindowsOnly()
{
    const QImage orig = scene(1200, 800);
    const QImage crop = orig.copy(200, 0, 800, 800); // the centered square
    const fingerprint::Set origSet = perceptualhash::hashSet(orig);
    const fingerprint::Set cropSet = perceptualhash::hashSet(crop);
    QVERIFY(fingerprint::distance(cropSet.h[0], origSet.h[0]) >= 10);
    QVERIFY(fingerprint::distance(cropSet.h[0], origSet.h[2]) <= 3);
    QVERIFY(fingerprint::matches(fingerprint::Tier::Close, cropSet, origSet));
    QVERIFY(fingerprint::matches(fingerprint::Tier::Close, origSet, cropSet));
    QVERIFY(!fingerprint::matches(fingerprint::Tier::Near, cropSet, origSet));
    QVERIFY(!fingerprint::matches(fingerprint::Tier::Near, origSet, cropSet));
}

void TestPerceptualHash::borderCropMatchesThroughInset()
{
    const QImage orig = scene(1200, 800);
    const QImage crop = orig.copy(120, 80, 960, 640); // keep the central 80 %
    const fingerprint::Set origSet = perceptualhash::hashSet(orig);
    const fingerprint::Set cropSet = perceptualhash::hashSet(crop);
    QVERIFY(fingerprint::distance(cropSet.h[0], origSet.h[5]) <= fingerprint::kMaxDistance[int(fingerprint::Tier::Close)]);
    QVERIFY(fingerprint::matches(fingerprint::Tier::Close, cropSet, origSet));
    QVERIFY(fingerprint::matches(fingerprint::Tier::Close, origSet, cropSet));
    QVERIFY(!fingerprint::matches(fingerprint::Tier::Near, cropSet, origSet));
    QVERIFY(!fingerprint::matches(fingerprint::Tier::Near, origSet, cropSet));
}

void TestPerceptualHash::distanceIsSymmetric()
{
    const quint64 a = perceptualhash::hash(scene(1200, 800, 0));
    const quint64 b = perceptualhash::hash(scene(1200, 800, 1));
    const quint64 c = perceptualhash::hash(scene(800, 1200, 0));
    QCOMPARE(fingerprint::distance(a, b), fingerprint::distance(b, a));
    QCOMPARE(fingerprint::distance(a, c), fingerprint::distance(c, a));
}

void TestPerceptualHash::differentImagesAreFar()
{
    const quint64 a = perceptualhash::hash(scene(1200, 800, 0));
    const quint64 b = perceptualhash::hash(scene(1200, 800, 1));
    QVERIFY(fingerprint::distance(a, b) >= 20);
}

void TestPerceptualHash::setOrderIsFixed()
{
    const QImage orig = scene(1200, 800);
    const fingerprint::Set set = perceptualhash::hashSet(orig);
    QCOMPARE(set.count, 6);
    QCOMPARE(set.h[0], perceptualhash::hash(orig));
    QCOMPARE(set.h[1], perceptualhash::hash(mirrorOf(orig)));
    QCOMPARE(set.h[2], perceptualhash::hash(orig.copy(200, 0, 800, 800)));
    QCOMPARE(set.h[5], perceptualhash::hash(orig.copy(90, 60, 1020, 680)));
    // A portrait frame gets portrait windows: the 16:9 slot is 9:16 of the full height.
    const QImage tall = scene(800, 1200);
    const fingerprint::Set tallSet = perceptualhash::hashSet(tall);
    QCOMPARE(tallSet.h[4], perceptualhash::hash(tall.copy(62, 0, 675, 1200)));
}

void TestPerceptualHash::nullImage()
{
    QCOMPARE(perceptualhash::hash(QImage()), 0ULL);
    QVERIFY(perceptualhash::hashSet(QImage()).isNull());
    QVERIFY(perceptualhash::decodeForFingerprint(QStringLiteral("/nonexistent/x.jpg"), false, QDir::tempPath()).isNull());
}

void TestPerceptualHash::decodeUsesThumbnailWhenLargeEnough()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cache = dir.path() + QStringLiteral("/cache");
    QVERIFY(QDir().mkpath(cache));

    // Empty cache: a scaled decode around a 320 box.
    const QString photo = dir.path() + QStringLiteral("/a.png");
    QVERIFY(scene(1200, 800).save(photo));
    QImage img = perceptualhash::decodeForFingerprint(photo, false, cache);
    QCOMPARE(img.size(), QSize(320, 213));

    // A cached 384-box thumbnail under the provider's key is preferred.
    const qint64 mtime = QFileInfo(photo).lastModified().toSecsSinceEpoch();
    QVERIFY(scene(384, 256).save(thumbcache::entryPath(cache, photo, mtime, 384), "JPEG", 85));
    img = perceptualhash::decodeForFingerprint(photo, false, cache);
    QCOMPARE(img.size(), QSize(384, 256));

    // A 4:1 panorama's 384-box thumbnail is only 96 px tall: skipped for a
    // decode that keeps the short side at kMinSourcePx.
    const QString pano = dir.path() + QStringLiteral("/pano.png");
    QVERIFY(scene(1600, 400).save(pano));
    const qint64 panoMtime = QFileInfo(pano).lastModified().toSecsSinceEpoch();
    QVERIFY(scene(384, 96).save(thumbcache::entryPath(cache, pano, panoMtime, 384), "JPEG", 85));
    img = perceptualhash::decodeForFingerprint(pano, false, cache);
    QCOMPARE(img.size(), QSize(512, 128));

    // A 2:1 frame's 384-box thumbnail (192 px tall) is used.
    const QString wide = dir.path() + QStringLiteral("/wide.png");
    QVERIFY(scene(1200, 600).save(wide));
    const qint64 wideMtime = QFileInfo(wide).lastModified().toSecsSinceEpoch();
    QVERIFY(scene(384, 192).save(thumbcache::entryPath(cache, wide, wideMtime, 384), "JPEG", 85));
    img = perceptualhash::decodeForFingerprint(wide, false, cache);
    QCOMPARE(img.size(), QSize(384, 192));

    // A small original is decoded at its own size, never upscaled.
    const QString small = dir.path() + QStringLiteral("/small.png");
    QVERIFY(scene(200, 150).save(small));
    img = perceptualhash::decodeForFingerprint(small, false, cache);
    QCOMPARE(img.size(), QSize(200, 150));
}

QTEST_GUILESS_MAIN(TestPerceptualHash)
#include "tst_perceptualhash.moc"
