// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "thumbcache.h"

#include <QCryptographicHash>
#include <QDir>
#include <QStandardPaths>

namespace thumbcache {

int snapToLadder(int px)
{
    for (int s : kLadder) {
        if (px <= s)
            return s;
    }
    return kMaxBox;
}

QString defaultDir()
{
    // Pinned to ~/.cache/omapic regardless of organizationName (set for
    // QSettings), which would otherwise nest CacheLocation under a second
    // "omapic". Thumbnails are regenerable, so no migration is needed either way.
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
                        + QStringLiteral("/omapic/thumbnails");
    QDir().mkpath(dir);
    return dir;
}

QString entryPath(const QString &cacheDir, const QString &path, qint64 mtimeSecs, int box)
{
    const QByteArray keySrc = (path + QLatin1Char('|') + QString::number(mtimeSecs)
                               + QLatin1Char('|') + QString::number(box))
                                  .toUtf8();
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(keySrc, QCryptographicHash::Sha1).toHex());
    return cacheDir + QLatin1Char('/') + key + QStringLiteral(".jpg");
}

} // namespace thumbcache
