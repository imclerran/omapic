// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringView>
#include <QVector>
#include <QtGlobal>

// Perceptual fingerprints and the similarity tiers behind OQL's `like:`.
//
// A photo's fingerprint set is six 64-bit pHashes of one decoded image, in a
// fixed order: the full frame, its horizontal mirror, the center square, the
// center 4:5 and 16:9 windows, and an 85 % centered inset. The full frame is
// what `same` and `near` compare; the other five let `close` and the wider
// tiers recognize crops and mirrored copies. A `like:#…` literal carries only
// the full frame (count 1).
//
// This header is part of the core library (no GUI/QML/database dependency):
// computing the hashes from pixels lives in perceptualhash.h, which needs Qt
// Gui. Everything here is arithmetic over the stored values.
namespace fingerprint {

constexpr int kSetSize = 6;

enum class Window { Full, Mirror, Square, FourFive, SixteenNine, Inset };

struct Set {
    quint64 h[kSetSize] = {};
    int count = 0; // 0 = none, 1 = full frame only (a # literal), 6 = complete
    bool isNull() const { return count == 0; }
    quint64 full() const { return h[0]; }
    bool operator==(const Set &o) const
    {
        if (count != o.count)
            return false;
        for (int i = 0; i < count; ++i) {
            if (h[i] != o.h[i])
                return false;
        }
        return true;
    }
    bool operator!=(const Set &o) const { return !(*this == o); }
};

enum class Tier { Same, Near, Close, Related, Loose };

constexpr Tier kDefaultTier = Tier::Near;

// Maximum differing bits per tier, indexed by int(Tier). The words are the
// contract; these numbers are tuned for 64-bit pHash and free to change.
constexpr int kMaxDistance[] = {2, 5, 9, 13, 18};

// Every tier, tightest first.
const QVector<Tier> &allTiers();

// The query word, e.g. "near".
QString tierName(Tier tier);

// Match a (case-folded) word against the tiers. Returns true and sets out on
// a match, false otherwise.
bool tierFromName(const QString &folded, Tier &out);

// The short detail shown beside the word in the builder's popover and in
// `omapic predicates like --tsv`, e.g. "crops and edits".
QString tierDetail(Tier tier);

// Hamming distance: the popcount of the XOR.
int distance(quint64 a, quint64 b);

// The distance the tier rule compares against kMaxDistance. `same` and `near`
// compare the two full frames only; `close` and outward take the minimum of
// the reference's slots against the photo's full frame and the reference's
// full frame against the photo's slots, so a crop matches in both directions.
// Returns 64 when either set is empty.
int tierDistance(Tier tier, const Set &reference, const Set &photo);

// tierDistance(...) <= kMaxDistance[tier], and false when either set is empty.
bool matches(Tier tier, const Set &reference, const Set &photo);

// Slots 1..5 as 40 bytes big-endian, the photos.phash_set blob. Empty when
// count < 6.
QByteArray packRest(const Set &set);

// Rebuild a set from the stored full frame and blob. An empty blob gives a
// count-1 set; any other size but 40 is rejected.
bool unpackRest(quint64 full, const QByteArray &rest, Set &out);

// 16 lowercase hex digits, the text of a `like:#…` literal.
QString toHex(quint64 value);

// Exactly 16 hex digits (either case) to a value.
bool fromHex(QStringView hex, quint64 &out);

} // namespace fingerprint
