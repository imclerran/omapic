// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "perceptualhash.h"

#include <QDateTime>
#include <QFileInfo>
#include <QImageReader>
#include <QProcess>

#include <algorithm>
#include <array>
#include <cmath>

#include "thumbcache.h"

namespace perceptualhash {

namespace {

constexpr int kDctSize = 32;
constexpr int kBlock = 8;

// cos((2x + 1) u pi / 2N) for the separable DCT, built once.
const std::array<float, kDctSize * kDctSize> &cosineTable()
{
    static const std::array<float, kDctSize * kDctSize> table = [] {
        std::array<float, kDctSize * kDctSize> t{};
        for (int u = 0; u < kDctSize; ++u) {
            for (int x = 0; x < kDctSize; ++x)
                t[u * kDctSize + x] = float(std::cos((2.0 * x + 1.0) * u * M_PI / (2.0 * kDctSize)));
        }
        return t;
    }();
    return table;
}

// Center window of `aspect` (width / height) at most the image's size.
QImage centerWindow(const QImage &img, double aspect)
{
    const int w = img.width();
    const int h = img.height();
    int ww = w;
    int wh = h;
    if (double(w) / double(h) > aspect)
        ww = qMax(1, int(std::lround(h * aspect)));
    else
        wh = qMax(1, int(std::lround(w / aspect)));
    return img.copy((w - ww) / 2, (h - wh) / 2, ww, wh);
}

QImage mirrored(const QImage &img)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return img.flipped(Qt::Horizontal);
#else
    return img.mirrored(true, false);
#endif
}

QImage videoFrame(const QString &path, const QString &cachePath, int box)
{
    QProcess proc;
    proc.start(QStringLiteral("ffmpegthumbnailer"),
               {QStringLiteral("-i"), path, QStringLiteral("-o"), cachePath,
                QStringLiteral("-s"), QString::number(box), QStringLiteral("-q"), QStringLiteral("8")});
    if (!proc.waitForStarted(5000))
        return {};
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        return {};
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
        return {};
    QImage img;
    if (img.load(cachePath))
        return img;
    return {};
}

} // namespace

quint64 hash(const QImage &oriented)
{
    if (oriented.isNull())
        return 0;
    const QImage gray = oriented.convertToFormat(QImage::Format_Grayscale8)
                            .scaled(kDctSize, kDctSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (gray.isNull())
        return 0;

    const auto &cosv = cosineTable();
    // Rows first: only the kBlock lowest frequencies are needed in the end, so
    // the row pass keeps kDctSize outputs (the column pass reads every row)
    // and the column pass keeps kBlock.
    float rows[kDctSize][kBlock];
    for (int y = 0; y < kDctSize; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int u = 0; u < kBlock; ++u) {
            float acc = 0.0f;
            const float *c = &cosv[u * kDctSize];
            for (int x = 0; x < kDctSize; ++x)
                acc += c[x] * float(line[x]);
            rows[y][u] = acc;
        }
    }
    float block[kBlock * kBlock];
    for (int v = 0; v < kBlock; ++v) {
        const float *c = &cosv[v * kDctSize];
        for (int u = 0; u < kBlock; ++u) {
            float acc = 0.0f;
            for (int y = 0; y < kDctSize; ++y)
                acc += c[y] * rows[y][u];
            block[v * kBlock + u] = acc;
        }
    }

    // Median of the 63 AC terms; the DC term (index 0) carries only the mean
    // brightness and is left out of both the median and the bits.
    float ac[kBlock * kBlock - 1];
    std::copy(block + 1, block + kBlock * kBlock, ac);
    std::nth_element(ac, ac + 31, ac + 63);
    const float median = ac[31];

    quint64 bits = 0;
    for (int i = 1; i < kBlock * kBlock; ++i) {
        if (block[i] > median)
            bits |= quint64(1) << i;
    }
    return bits;
}

fingerprint::Set hashSet(const QImage &oriented)
{
    fingerprint::Set set;
    if (oriented.isNull())
        return set;
    const int w = oriented.width();
    const int h = oriented.height();
    const bool landscape = w >= h;
    const int side = qMin(w, h);

    set.h[0] = hash(oriented);
    set.h[1] = hash(mirrored(oriented));
    set.h[2] = hash(oriented.copy((w - side) / 2, (h - side) / 2, side, side));
    set.h[3] = hash(centerWindow(oriented, landscape ? 5.0 / 4.0 : 4.0 / 5.0));
    set.h[4] = hash(centerWindow(oriented, landscape ? 16.0 / 9.0 : 9.0 / 16.0));
    const int iw = qMax(1, int(std::lround(w * 0.85)));
    const int ih = qMax(1, int(std::lround(h * 0.85)));
    set.h[5] = hash(oriented.copy((w - iw) / 2, (h - ih) / 2, iw, ih));
    set.count = fingerprint::kSetSize;
    return set;
}

QImage decodeForFingerprint(const QString &path, bool isVideo, const QString &thumbCacheDir)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return {};
    const qint64 mtime = fi.lastModified().toSecsSinceEpoch();

    // The grid's cached thumbnail is the whole frame with orientation applied,
    // so it is the cheapest adequate input when it is large enough.
    for (int box : thumbcache::kLadder) {
        const QString entry = thumbcache::entryPath(thumbCacheDir, path, mtime, box);
        if (!QFileInfo::exists(entry))
            continue;
        QImage img;
        if (img.load(entry) && qMin(img.width(), img.height()) >= kMinSourcePx)
            return img;
    }

    if (isVideo) {
        const int box = thumbcache::kLadder[0];
        return videoFrame(path, thumbcache::entryPath(thumbCacheDir, path, mtime, box), box);
    }

    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize orig = reader.size();
    if (orig.isValid() && !orig.isEmpty()) {
        // Scale to a 320 box as the grid does, but never below kMinSourcePx
        // on the short side (panoramas), and never above the original.
        const int longSide = qMax(orig.width(), orig.height());
        const int shortSide = qMin(orig.width(), orig.height());
        int box = 320;
        const int forShort = int(std::ceil(double(kMinSourcePx) * longSide / shortSide));
        box = qMax(box, forShort);
        if (box < longSide)
            reader.setScaledSize(orig.scaled(box, box, Qt::KeepAspectRatio));
    }
    return reader.read();
}

} // namespace perceptualhash
