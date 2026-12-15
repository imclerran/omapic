// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include "fingerprint.h"

#include <QtEndian>

#include <algorithm>

namespace fingerprint {

const QVector<Tier> &allTiers()
{
    static const QVector<Tier> tiers{Tier::Same, Tier::Near, Tier::Close, Tier::Related, Tier::Loose};
    return tiers;
}

QString tierName(Tier tier)
{
    switch (tier) {
    case Tier::Same:
        return QStringLiteral("same");
    case Tier::Near:
        return QStringLiteral("near");
    case Tier::Close:
        return QStringLiteral("close");
    case Tier::Related:
        return QStringLiteral("related");
    case Tier::Loose:
        return QStringLiteral("loose");
    }
    return QString();
}

bool tierFromName(const QString &folded, Tier &out)
{
    for (Tier t : allTiers()) {
        if (folded.compare(tierName(t), Qt::CaseInsensitive) == 0) {
            out = t;
            return true;
        }
    }
    return false;
}

QString tierDetail(Tier tier)
{
    switch (tier) {
    case Tier::Same:
        return QStringLiteral("re-encodes and resizes");
    case Tier::Near:
        return QStringLiteral("near-duplicates");
    case Tier::Close:
        return QStringLiteral("crops and edits");
    case Tier::Related:
        return QStringLiteral("same scene, different shot");
    case Tier::Loose:
        return QStringLiteral("passing resemblance");
    }
    return QString();
}

int distance(quint64 a, quint64 b)
{
    return qPopulationCount(a ^ b);
}

int tierDistance(Tier tier, const Set &reference, const Set &photo)
{
    if (reference.isNull() || photo.isNull())
        return 64;
    int best = distance(reference.h[0], photo.h[0]);
    if (tier == Tier::Same || tier == Tier::Near)
        return best;
    // The reference's windows against the photo's full frame: the photo is a
    // crop or mirror of the reference.
    for (int i = 1; i < reference.count; ++i)
        best = std::min(best, distance(reference.h[i], photo.h[0]));
    // The reference's full frame against the photo's windows: the reference is
    // a crop or mirror of the photo.
    for (int j = 1; j < photo.count; ++j)
        best = std::min(best, distance(reference.h[0], photo.h[j]));
    return best;
}

bool matches(Tier tier, const Set &reference, const Set &photo)
{
    if (reference.isNull() || photo.isNull())
        return false;
    return tierDistance(tier, reference, photo) <= kMaxDistance[int(tier)];
}

QByteArray packRest(const Set &set)
{
    if (set.count < kSetSize)
        return {};
    QByteArray out(8 * (kSetSize - 1), Qt::Uninitialized);
    for (int i = 1; i < kSetSize; ++i)
        qToBigEndian<quint64>(set.h[i], out.data() + 8 * (i - 1));
    return out;
}

bool unpackRest(quint64 full, const QByteArray &rest, Set &out)
{
    Set s;
    s.h[0] = full;
    if (rest.isEmpty()) {
        s.count = 1;
    } else if (rest.size() == 8 * (kSetSize - 1)) {
        for (int i = 1; i < kSetSize; ++i)
            s.h[i] = qFromBigEndian<quint64>(rest.constData() + 8 * (i - 1));
        s.count = kSetSize;
    } else {
        return false;
    }
    out = s;
    return true;
}

QString toHex(quint64 value)
{
    return QStringLiteral("%1").arg(value, 16, 16, QLatin1Char('0'));
}

bool fromHex(QStringView hex, quint64 &out)
{
    if (hex.size() != 16)
        return false;
    bool ok = false;
    const quint64 v = hex.toULongLong(&ok, 16);
    if (!ok)
        return false;
    out = v;
    return true;
}

} // namespace fingerprint
