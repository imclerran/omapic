// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSet>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <functional>

#include "clipboard.h"
#include "fingerprint.h"
#include "oql.h"
#include "textmatch.h"

// The query builder (qml/QueryBuilder.qml) driven as a user would: loaded from
// the source tree against a mock library that answers parseQuery /
// tokenizeQuery / queryMatchCount / queryVocabulary with the real engine over a
// fixed vocabulary, and typed into with real key events. Checks the token list,
// the validation verdict and the text that would be saved.
namespace {

// Fingerprint sets for the mock photos: the full frame and the center square,
// the other windows fillers far from everything else used here.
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
const quint64 kFullA = 0xF0F0F0F0F0F0F0F0ULL;
const quint64 kSquareA = 0x0F0F0F0F0F0F0F0FULL;
const quint64 kOther = 0x00FF00FF00FF00FFULL;
const QString kHashA = QStringLiteral("3fa9c2d1e0aa1111") + QString(48, QLatin1Char('1'));
const QString kHashB = QStringLiteral("3fa9c2d1e0bb2222") + QString(48, QLatin1Char('2'));
const QString kHashPending = QString(64, QLatin1Char('7'));

// What Library offers the builder, over a hand-built vocabulary and photo set.
class MockLibrary : public QObject {
    Q_OBJECT
public:
    MockLibrary()
    {
        // Photo a: the reference; b: a.jpg's center square as a full frame
        // (matches at close, not near); p: imported but not fingerprinted yet.
        m_vocab.addPhoto(kHashA, setOf(kFullA, kSquareA), QStringLiteral("a.jpg"));
        m_vocab.addPhoto(kHashB, setOf(kSquareA, kOther), QStringLiteral("b.jpg"));
        m_vocab.addPhoto(kHashPending, fingerprint::Set(), QStringLiteral("p.jpg"));
        m_vocab.addTag(1, QStringLiteral("beach"));
        m_vocab.addTag(2, QStringLiteral("sunset"));
        m_vocab.addTag(3, QStringLiteral("people"));
        m_vocab.addTag(4, QStringLiteral("dinner (2019)"));
        m_vocab.addTag(5, QStringLiteral("(untitled)"));
        m_vocab.addAlias(QStringLiteral("seaside"), 1);
        m_vocab.addAlbum(10, QStringLiteral("Trip"));
        m_vocab.addSmartAlbum(20, QStringLiteral("Best"));
        m_vocab.addCategory(30, QStringLiteral("Place"));
        m_vocab.addAutoTag(40, QStringLiteral("photo"));
        m_vocab.addAutoTag(41, QStringLiteral("video"));
        m_vocab.addAutoTag(42, QStringLiteral("portrait"));
        m_vocab.addAutoTag(43, QStringLiteral("landscape"));
        m_vocab.addAutoTag(44, QStringLiteral("square"));
        m_photos = {{1}, {1, 2, 11}, {1, 3}, {2}, {3, 10}, {}};
        m_sets = {setOf(kFullA, kSquareA), setOf(kSquareA, kOther), setOf(kOther, kOther),
                  fingerprint::Set(), fingerprint::Set(), fingerprint::Set()};
        m_ctx.favoritesTagId = 11;
        m_ctx.albumTagIds = {10, 11};
        m_ctx.tagCategory = {{1, 30}};
    }

    Q_INVOKABLE QVariantMap parseQuery(const QString &text) const
    {
        const oql::ParseResult r = oql::parse(text, m_vocab);
        if (!r.ok())
            return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), r.error.message},
                    {QStringLiteral("start"), r.error.span.start}, {QStringLiteral("length"), r.error.span.length},
                    {QStringLiteral("suggestions"), r.error.suggestions}};
        return {{QStringLiteral("ok"), true}, {QStringLiteral("canonical"), oql::format(r.root, m_vocab)}};
    }
    Q_INVOKABLE QVariantList tokenizeQuery(const QString &text) const
    {
        QVariantList out;
        for (const oql::Token &t : oql::tokenize(text, m_vocab)) {
            QString type = QStringLiteral("bad");
            switch (t.kind) {
            case oql::Token::Tag: type = QStringLiteral("tag"); break;
            case oql::Token::Predicate: type = QStringLiteral("pred"); break;
            case oql::Token::Open: type = QStringLiteral("open"); break;
            case oql::Token::Close: type = QStringLiteral("close"); break;
            case oql::Token::Or: type = QStringLiteral("or"); break;
            case oql::Token::Unknown: break;
            }
            QVariantMap m{{QStringLiteral("type"), type}, {QStringLiteral("negated"), t.negated},
                          {QStringLiteral("name"), t.name}, {QStringLiteral("id"), t.id},
                          {QStringLiteral("value"), t.value}, {QStringLiteral("colorSlot"), -1},
                          {QStringLiteral("categoryName"), QString()}, {QStringLiteral("kind"), QString()},
                          {QStringLiteral("start"), t.span.start}, {QStringLiteral("length"), t.span.length},
                          {QStringLiteral("tier"), QString()}, {QStringLiteral("contentHash"), QString()},
                          {QStringLiteral("thumbPath"), QString()}, {QStringLiteral("pending"), false}};
            if (t.kind == oql::Token::Predicate && t.name == QStringLiteral("like")) {
                m.insert(QStringLiteral("tier"), fingerprint::tierName(t.tier));
                m.insert(QStringLiteral("contentHash"), t.contentHash);
                m.insert(QStringLiteral("pending"), t.pending);
                oql::PhotoEntry e;
                if (!t.contentHash.isEmpty() && m_vocab.photoByHash(t.contentHash, e))
                    m.insert(QStringLiteral("thumbPath"), QStringLiteral("/p/") + e.name);
            }
            out.append(m);
        }
        return out;
    }
    Q_INVOKABLE int queryMatchCount(const QString &text) const
    {
        const oql::ParseResult r = oql::parse(text, m_vocab);
        if (!r.ok())
            return -1;
        int n = 0;
        for (int i = 0; i < m_photos.size(); ++i)
            if (oql::matches(r.root, oql::PhotoFacts{m_photos[i], &m_sets[i]}, m_ctx))
                ++n;
        return n;
    }
    Q_INVOKABLE QVariantList similarityTiers() const
    {
        QVariantList out;
        for (fingerprint::Tier t : fingerprint::allTiers())
            out.append(QVariantMap{{QStringLiteral("name"), fingerprint::tierName(t)},
                                   {QStringLiteral("detail"), fingerprint::tierDetail(t)}});
        return out;
    }
    Q_INVOKABLE QVariantMap queryVocabulary() const
    {
        return {{QStringLiteral("albums"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("Trip")}, {QStringLiteral("smart"), false}},
                                                       QVariantMap{{QStringLiteral("name"), QStringLiteral("Best")}, {QStringLiteral("smart"), true}}}},
                {QStringLiteral("categories"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("Place")}, {QStringLiteral("colorSlot"), 0}}}}};
    }

private:
    oql::MapVocabulary m_vocab;
    QVector<QSet<int>> m_photos;
    QVector<fingerprint::Set> m_sets;
    oql::EvalContext m_ctx;
};

class MockTheme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList categoryPalette READ categoryPalette CONSTANT)
public:
    QVariantList categoryPalette() const { return {QStringLiteral("#ff0000"), QStringLiteral("#00ff00")}; }
};

} // namespace

class TestQueryBuilder : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void loadsTextAsChips();
    void commitsTypedTagsWithTabAndEnter();
    void aliasAndPredicateRows();
    void groupsAndParentheses();
    void backspaceSelectsThenEdits();
    void negationAndOr();
    void clipboard();
    void badTokensAndErrors();
    void rawTextToggle();
    void enterOnUnresolvedTextOffersSplit();
    void autoTagRowsAndSerialization();

    // The like: predicate
    void likeChipShowsPrefixTierAndThumbnail();
    void firstClickSelectsSecondOpensPopover();
    void atKeyOpensPopoverAndChangesTier();
    void enterStillClearsSelection();
    void likeSuggestionRowsAndHint();
    void pasteLiteralResolves();

private:
    // The chip item showing token `index`, or null.
    QQuickItem *chipItem(int index) const;
    void clickChip(int index, Qt::KeyboardModifiers mods = Qt::NoModifier);
    bool tierPopupOpen() const { return m_builder->property("tierPopupOpen").toBool(); }
    QVariantList tokens() const { return m_builder->property("tokens").toList(); }
    QString tokenType(int i) const { return tokens().at(i).toMap().value(QStringLiteral("type")).toString(); }
    QString tokenName(int i) const { return tokens().at(i).toMap().value(QStringLiteral("name")).toString(); }
    bool tokenNegated(int i) const { return tokens().at(i).toMap().value(QStringLiteral("negated")).toBool(); }
    QString text() const { return m_builder->property("text").toString(); }
    bool valid() const { return m_builder->property("valid").toBool(); }
    int cursor() const { return m_builder->property("cursor").toInt(); }
    QString inputText() const { return m_input->property("text").toString(); }
    void load(const QString &query);
    void type(const QString &s)
    {
        for (const QChar c : s) // keyClicks has no QWindow overload
            QTest::keyClick(m_window, c.toLatin1());
    }
    void key(Qt::Key k, Qt::KeyboardModifiers mods = Qt::NoModifier) { QTest::keyClick(m_window, k, mods); }

    QQmlEngine *m_engine = nullptr;
    MockLibrary m_library;
    MockTheme m_theme;
    QQuickWindow *m_window = nullptr;
    QQuickItem *m_builder = nullptr;
    QQuickItem *m_input = nullptr;
};

void TestQueryBuilder::initTestCase()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    qmlRegisterSingletonType<TextMatch>("Omapic", 1, 0, "TextMatch",
                                        [](QQmlEngine *, QJSEngine *) -> QObject * { return new TextMatch; });
    qmlRegisterSingletonType<Clipboard>("Omapic", 1, 0, "Clipboard",
                                        [](QQmlEngine *, QJSEngine *) -> QObject * { return new Clipboard; });
}

void TestQueryBuilder::init()
{
    m_engine = new QQmlEngine(this);
    m_engine->rootContext()->setContextProperty(QStringLiteral("mockLibrary"), &m_library);
    m_engine->rootContext()->setContextProperty(QStringLiteral("omarchyTheme"), &m_theme);
    const QString qmlDir = QStringLiteral(OMAPIC_QML_DIR);
    QQmlComponent component(m_engine);
    component.setData(QByteArrayLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import QtQuick.Window\n"
        "Window {\n"
        "    width: 900; height: 500; visible: true\n"
        "    QueryBuilder {\n"
        "        objectName: \"builder\"; width: 860; library: mockLibrary\n"
        "        tags: [{name: \"beach\", colorSlot: 0, categoryName: \"Place\"},"
        "               {name: \"sunset\", colorSlot: -1, categoryName: \"\"},"
        "               {name: \"people\", colorSlot: -1, categoryName: \"\"},"
        "               {name: \"dinner (2019)\", colorSlot: -1, categoryName: \"\"},"
        "               {name: \"(untitled)\", colorSlot: -1, categoryName: \"\"}]\n"
        "        aliases: [{aliasName: \"seaside\", tagName: \"beach\", colorSlot: 0, categoryName: \"Place\"}]\n"
        "    }\n"
        "}\n"), QUrl::fromLocalFile(qmlDir + QStringLiteral("/harness.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QObject *root = component.create();
    QVERIFY2(root, qPrintable(component.errorString()));
    m_window = qobject_cast<QQuickWindow *>(root);
    QVERIFY(m_window);
    m_builder = m_window->findChild<QQuickItem *>(QStringLiteral("builder"));
    QVERIFY(m_builder);
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    m_window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(m_window));
    QMetaObject::invokeMethod(m_builder, "focusInput");
    QTRY_VERIFY(m_window->activeFocusItem() != nullptr);
    // The entry field is whatever took the focus: the TagAutoField's TextField.
    m_input = m_window->activeFocusItem();
    QVERIFY2(QString::fromLatin1(m_input->metaObject()->className()).contains(QStringLiteral("TextField")),
             m_input->metaObject()->className());
}

void TestQueryBuilder::cleanup()
{
    delete m_window;
    m_window = nullptr;
    delete m_engine;
    m_engine = nullptr;
}

void TestQueryBuilder::load(const QString &query)
{
    QMetaObject::invokeMethod(m_builder, "setQueryText", Q_ARG(QVariant, query));
}

QQuickItem *TestQueryBuilder::chipItem(int index) const
{
    // Repeater delegates have no QObject parent, so walk the item tree.
    std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *item) -> QQuickItem * {
        if (item->objectName() == QStringLiteral("chip") && item->property("tokenIndex").toInt() == index)
            return item;
        for (QQuickItem *c : item->childItems())
            if (QQuickItem *hit = find(c))
                return hit;
        return nullptr;
    };
    return find(m_builder);
}

void TestQueryBuilder::clickChip(int index, Qt::KeyboardModifiers mods)
{
    // A click moves the cursor, which re-creates the chips around the entry
    // field; the Flow lays them out on the next frame, so let one pass first.
    QTest::qWait(20);
    QQuickItem *c = chipItem(index);
    QVERIFY2(c, "no chip for that token");
    const QPointF center = c->mapToScene(QPointF(c->width() / 2, c->height() / 2));
    QTest::mouseClick(m_window, Qt::LeftButton, mods, center.toPoint());
    QTest::qWait(20);
}

void TestQueryBuilder::loadsTextAsChips()
{
    load(QStringLiteral("beach -people (sunset | album:Trip) cat:Place is:fav"));
    QCOMPARE(tokens().size(), 9);
    QCOMPARE(tokenType(0), QStringLiteral("tag"));
    QCOMPARE(tokenType(1), QStringLiteral("tag"));
    QVERIFY(tokenNegated(1));
    QCOMPARE(tokenType(2), QStringLiteral("open"));
    QCOMPARE(tokenType(4), QStringLiteral("or"));
    QCOMPARE(tokenType(5), QStringLiteral("pred"));
    QCOMPARE(tokens().at(5).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("Trip"));
    QCOMPARE(tokenType(6), QStringLiteral("close"));
    QCOMPARE(tokenType(8), QStringLiteral("pred"));
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach -people (sunset | album:Trip) cat:Place is:fav"));
    QCOMPARE(cursor(), 9);
    QCOMPARE(m_builder->property("matchCount").toInt(), 1); // {1,2,11}
    QVERIFY(m_builder->property("unmatched").toList().isEmpty());
}

void TestQueryBuilder::commitsTypedTagsWithTabAndEnter()
{
    load(QStringLiteral("beach"));
    // Space never commits; Tab does, and the typed name becomes a chip.
    type(QStringLiteral("sun set"));
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(inputText(), QStringLiteral("sun set"));
    key(Qt::Key_Backspace); key(Qt::Key_Backspace); key(Qt::Key_Backspace); key(Qt::Key_Backspace);
    type(QStringLiteral("set"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokenName(1), QStringLiteral("sunset"));
    QCOMPARE(inputText(), QString());
    // A multi-word name commits whole on Enter (the exact match is pre-highlighted).
    type(QStringLiteral("dinner (2019)"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(tokenName(2), QStringLiteral("dinner (2019)"));
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach sunset dinner (2019)"));
    // Enter on an empty field submits.
    QSignalSpy submitted(m_builder, SIGNAL(submitted()));
    QVERIFY(submitted.isValid());
    key(Qt::Key_Return);
    QCOMPARE(submitted.count(), 1);
}

void TestQueryBuilder::aliasAndPredicateRows()
{
    load(QString());
    // An alias commits its canonical tag.
    type(QStringLiteral("seaside"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(tokenName(0), QStringLiteral("beach"));
    // Predicates: is:fav offered and committed as a chip; album:<name> from the
    // vocabulary's album names.
    type(QStringLiteral("is:fav"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokenType(1), QStringLiteral("pred"));
    QCOMPARE(tokens().at(1).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("fav"));
    type(QStringLiteral("album:trip"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(tokens().at(2).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("Trip"));
    type(QStringLiteral("cat:Place"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 4);
    QCOMPARE(text(), QStringLiteral("beach is:fav album:Trip cat:Place"));
    QVERIFY(valid());
}

void TestQueryBuilder::groupsAndParentheses()
{
    load(QStringLiteral("beach"));
    // "(" offers the "( )" row first; Enter inserts both with the cursor between.
    type(QStringLiteral("("));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(tokenType(1), QStringLiteral("open"));
    QCOMPARE(tokenType(2), QStringLiteral("close"));
    QCOMPARE(cursor(), 2);
    type(QStringLiteral("sunset"));
    key(Qt::Key_Tab);
    QCOMPARE(cursor(), 3);
    // ")" steps over the auto-inserted one rather than adding another.
    type(QStringLiteral(")"));
    QCOMPARE(tokens().size(), 4);
    QCOMPARE(cursor(), 4);
    QCOMPARE(inputText(), QString());
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach sunset"));
    // Backspace on an empty "()" removes both.
    type(QStringLiteral("("));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 6);
    key(Qt::Key_Backspace);
    QCOMPARE(tokens().size(), 4);
    // A ")" typed inside a name stays in the name; an unmatched one is flagged.
    type(QStringLiteral("dinner (2019)"));
    QCOMPARE(inputText(), QStringLiteral("dinner (2019)"));
    key(Qt::Key_Tab);
    QCOMPARE(tokenName(4), QStringLiteral("dinner (2019)"));
    type(QStringLiteral(")"));
    QCOMPARE(tokenType(5), QStringLiteral("close"));
    QCOMPARE(m_builder->property("unmatched").toList(), QVariantList{5});
    QVERIFY(!valid());
    // The quoted form is the tag, not a group, and the formatter quotes it back.
    load(QString());
    type(QStringLiteral("(untitled)"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(tokenName(0), QStringLiteral("(untitled)"));
    QCOMPARE(text(), QStringLiteral("\"(untitled)\""));
}

void TestQueryBuilder::backspaceSelectsThenEdits()
{
    load(QStringLiteral("beach sunset"));
    key(Qt::Key_Backspace);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    QCOMPARE(tokens().size(), 2);
    key(Qt::Key_Backspace);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(inputText(), QStringLiteral("sunset"));
    QCOMPARE(cursor(), 1);
    // ←/→ step across chips when the field is empty.
    key(Qt::Key_Backspace); key(Qt::Key_Backspace); key(Qt::Key_Backspace);
    key(Qt::Key_Backspace); key(Qt::Key_Backspace); key(Qt::Key_Backspace);
    QCOMPARE(inputText(), QString());
    key(Qt::Key_Left);
    QCOMPARE(cursor(), 0);
    key(Qt::Key_Right);
    QCOMPARE(cursor(), 1);
    // Shift+← selects a range; Delete removes it.
    load(QStringLiteral("beach sunset people"));
    key(Qt::Key_Left, Qt::ShiftModifier);
    key(Qt::Key_Left, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    QCOMPARE(m_builder->property("selEnd").toInt(), 2);
    key(Qt::Key_Delete);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(text(), QStringLiteral("beach"));
}

void TestQueryBuilder::negationAndOr()
{
    load(QStringLiteral("beach sunset"));
    // "-" on a selected chip toggles its negation.
    key(Qt::Key_Left, Qt::ShiftModifier);
    type(QStringLiteral("-"));
    QVERIFY(tokenNegated(1));
    QCOMPARE(inputText(), QString());
    type(QStringLiteral("-"));
    QVERIFY(!tokenNegated(1));
    key(Qt::Key_Escape);
    // "-" with nothing selected offers NOT…; choosing it negates the next chip.
    load(QStringLiteral("beach"));
    type(QStringLiteral("-"));
    key(Qt::Key_Return);
    QVERIFY(m_builder->property("pendingNegate").toBool());
    type(QStringLiteral("people"));
    key(Qt::Key_Tab);
    QVERIFY(tokenNegated(1));
    QCOMPARE(text(), QStringLiteral("beach -people"));
    // "|" between chips makes an OR.
    type(QStringLiteral("|"));
    QCOMPARE(tokenType(2), QStringLiteral("or"));
    type(QStringLiteral("sunset"));
    key(Qt::Key_Tab);
    QCOMPARE(text(), QStringLiteral("beach (-people | sunset)"));
    QVERIFY(valid());
}

void TestQueryBuilder::clipboard()
{
    load(QStringLiteral("beach | sunset"));
    key(Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 0);
    QCOMPARE(m_builder->property("selEnd").toInt(), 2);
    key(Qt::Key_C, Qt::ControlModifier);
    Clipboard clip;
    QCOMPARE(clip.text(), QStringLiteral("beach | sunset"));
    load(QString());
    key(Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(text(), QStringLiteral("beach | sunset"));
    // Pasting text with an unknown name keeps it as a highlighted bad chip.
    clip.setText(QStringLiteral("people zzz"));
    key(Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(tokens().size(), 5);
    QCOMPARE(tokenType(4), QStringLiteral("bad"));
    QCOMPARE(m_builder->property("selStart").toInt(), 4);
}

void TestQueryBuilder::badTokensAndErrors()
{
    load(QStringLiteral("beach zzz"));
    QCOMPARE(tokenType(1), QStringLiteral("bad"));
    QVERIFY(!valid());
    QCOMPARE(m_builder->property("errorToken").toInt(), 1);
    QVERIFY(m_builder->property("errorMessage").toString().contains(QStringLiteral("Unknown tag")));
    QCOMPARE(m_builder->property("matchCount").toInt(), -1);
    // Removing it restores validity.
    key(Qt::Key_Backspace);
    key(Qt::Key_Backspace);
    QCOMPARE(inputText(), QStringLiteral("zzz"));
    key(Qt::Key_Backspace); key(Qt::Key_Backspace); key(Qt::Key_Backspace);
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach"));
    // A dangling OR is an error pointing at the bar.
    load(QStringLiteral("beach |"));
    QVERIFY(!valid());
    QCOMPARE(m_builder->property("errorToken").toInt(), 1);
}

void TestQueryBuilder::rawTextToggle()
{
    load(QStringLiteral("beach -people"));
    QMetaObject::invokeMethod(m_builder, "setRawMode", Q_ARG(QVariant, true));
    QCOMPARE(m_builder->property("rawText").toString(), QStringLiteral("beach -people"));
    m_builder->setProperty("rawText", QStringLiteral("sunset | people"));
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("sunset | people"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 4);
    QMetaObject::invokeMethod(m_builder, "setRawMode", Q_ARG(QVariant, false));
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(tokenType(1), QStringLiteral("or"));
    // Invalid raw text is reported, and comes back as chips with the bad span.
    QMetaObject::invokeMethod(m_builder, "setRawMode", Q_ARG(QVariant, true));
    m_builder->setProperty("rawText", QStringLiteral("sunset zzz"));
    QVERIFY(!valid());
    QCOMPARE(text(), QStringLiteral("sunset zzz"));
    QMetaObject::invokeMethod(m_builder, "setRawMode", Q_ARG(QVariant, false));
    QCOMPARE(tokenType(1), QStringLiteral("bad"));
}

void TestQueryBuilder::enterOnUnresolvedTextOffersSplit()
{
    load(QString());
    // "sunset people" is no tag: Enter keeps the text and offers to split it.
    type(QStringLiteral("sunset people"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 0);
    QCOMPARE(inputText(), QStringLiteral("sunset people"));
    const QVariantList corrections = m_builder->property("corrections").toList();
    QVERIFY(!corrections.isEmpty());
    QCOMPARE(corrections.first().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("split"));
    // The split row is pre-highlighted; Enter takes it.
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(text(), QStringLiteral("sunset people"));
    // A typo gets "did you mean" tag rows.
    type(QStringLiteral("sunsets"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 2);
    const QVariantList fix = m_builder->property("corrections").toList();
    QVERIFY(!fix.isEmpty());
    QCOMPARE(fix.first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("sunset"));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 3);
    QCOMPARE(tokenName(2), QStringLiteral("sunset"));
}

void TestQueryBuilder::autoTagRowsAndSerialization()
{
    load(QString());
    // Typing a prefix offers the is:portrait predicate row; Down highlights it
    // (only an exact match is pre-highlighted), Tab picks it, and the chip
    // serializes as is:portrait (never as a quoted name).
    type(QStringLiteral("is:po"));
    key(Qt::Key_Down);
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(tokenType(0), QStringLiteral("pred"));
    QCOMPARE(tokens().at(0).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("portrait"));
    QCOMPARE(text(), QStringLiteral("is:portrait"));
    QVERIFY(valid());
    // A loaded bare automatic name becomes a pred chip too, and the saved text is canonical.
    load(QStringLiteral("landscape beach"));
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokenType(0), QStringLiteral("pred"));
    QCOMPARE(tokenType(1), QStringLiteral("tag"));
    QCOMPARE(text(), QStringLiteral("is:landscape beach"));
}

// --- The like: predicate ------------------------------------------------------

void TestQueryBuilder::likeChipShowsPrefixTierAndThumbnail()
{
    load(QStringLiteral("beach like:3fa9c2d1e0a@close"));
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokenType(1), QStringLiteral("pred"));
    QCOMPARE(tokenName(1), QStringLiteral("like"));
    const QVariantMap tok = tokens().at(1).toMap();
    QCOMPARE(tok.value(QStringLiteral("value")).toString(), QStringLiteral("3fa9c2d1e0a"));
    QCOMPARE(tok.value(QStringLiteral("tier")).toString(), QStringLiteral("close"));
    QCOMPARE(tok.value(QStringLiteral("contentHash")).toString(), kHashA);
    QCOMPARE(tok.value(QStringLiteral("thumbPath")).toString(), QStringLiteral("/p/a.jpg"));
    QVERIFY(!tok.value(QStringLiteral("pending")).toBool());
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach like:3fa9c2d1e0a@close"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 2); // a and b, both tagged beach
    // The chip reads like its text form, tier included, with the thumbnail after it.
    QQuickItem *chip = chipItem(1);
    QVERIFY(chip);
    QQuickItem *label = chip->findChild<QQuickItem *>(QStringLiteral("chipLabel"));
    QVERIFY(label);
    QCOMPARE(label->property("text").toString(), QStringLiteral("like:3fa9c2d1e0a@close"));
    QQuickItem *thumb = chip->findChild<QQuickItem *>(QStringLiteral("likeThumb"));
    QVERIFY(thumb);
    QVERIFY(thumb->isVisible());
    QCOMPARE(thumb->width(), 16.0);
    QVERIFY2(thumb->property("source").toUrl().toString().contains(QStringLiteral("%2Fp%2Fa.jpg")),
             qPrintable(thumb->property("source").toUrl().toString()));
    QCOMPARE(chip->width(), label->property("implicitWidth").toReal() + 33);
    // The default tier is shown on the chip even though the canonical text omits it.
    load(QStringLiteral("like:3fa9c2d1e0a"));
    QCOMPARE(chipItem(0)->findChild<QQuickItem *>(QStringLiteral("chipLabel"))->property("text").toString(),
             QStringLiteral("like:3fa9c2d1e0a@near"));
    QCOMPARE(text(), QStringLiteral("like:3fa9c2d1e0a"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 1);
    // A pending reference is marked; a literal has no thumbnail.
    load(QStringLiteral("like:777777"));
    QVERIFY(tokens().at(0).toMap().value(QStringLiteral("pending")).toBool());
    QCOMPARE(m_builder->property("matchCount").toInt(), 0);
    load(QStringLiteral("like:#0f0f0f0f0f0f0f0f@loose"));
    QCOMPARE(tokens().at(0).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("#0f0f0f0f0f0f0f0f"));
    // The thumbnail slot stays (a generic glyph), with nothing to load.
    QVERIFY(chipItem(0)->findChild<QQuickItem *>(QStringLiteral("likeThumb"))->property("source").toUrl().isEmpty());
    QCOMPARE(text(), QStringLiteral("like:#0f0f0f0f0f0f0f0f@loose"));
}

void TestQueryBuilder::firstClickSelectsSecondOpensPopover()
{
    load(QStringLiteral("beach like:3fa9c2d1e0a@close"));
    QVERIFY(!tierPopupOpen());
    // The first click selects, like any chip.
    clickChip(1);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    QCOMPARE(m_builder->property("selEnd").toInt(), 1);
    QVERIFY(!tierPopupOpen());
    // The second click on the already selected chip opens the tier popover.
    clickChip(1);
    QTRY_VERIFY(tierPopupOpen());
    QCOMPARE(m_builder->property("tierPopupIndex").toInt(), 1);
    key(Qt::Key_Escape);
    QTRY_VERIFY(!tierPopupOpen());
    QCOMPARE(tokens().size(), 2);
    // A second click on an ordinary chip does nothing of the kind.
    clickChip(0);
    clickChip(0);
    QVERIFY(!tierPopupOpen());
    QCOMPARE(m_builder->property("selStart").toInt(), 0);
    // Shift+click extends the selection instead of opening anything.
    clickChip(1, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 0);
    QCOMPARE(m_builder->property("selEnd").toInt(), 1);
    QVERIFY(!tierPopupOpen());
}

void TestQueryBuilder::atKeyOpensPopoverAndChangesTier()
{
    load(QStringLiteral("beach like:3fa9c2d1e0a@close"));
    // @ with the like: chip selected opens the popover; choosing a tier
    // rewrites the chip and the saved text.
    key(Qt::Key_Left, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    type(QStringLiteral("@"));
    QTRY_VERIFY(tierPopupOpen());
    QCOMPARE(inputText(), QString());
    QMetaObject::invokeMethod(m_builder, "chooseTier", Q_ARG(QVariant, QStringLiteral("related")));
    QTRY_VERIFY(!tierPopupOpen());
    QCOMPARE(tokens().at(1).toMap().value(QStringLiteral("tier")).toString(), QStringLiteral("related"));
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach like:3fa9c2d1e0a@related"));
    QCOMPARE(m_builder->property("serialized").toString(), QStringLiteral("\"beach\" like:3fa9c2d1e0a@related"));
    // Back to the default: the chip says @near, the canonical text omits it.
    // (The cursor sits before the chip after the first selection, so Shift+→
    // selects it again.)
    key(Qt::Key_Escape);
    key(Qt::Key_Right, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    type(QStringLiteral("@"));
    QTRY_VERIFY(tierPopupOpen());
    QMetaObject::invokeMethod(m_builder, "chooseTier", Q_ARG(QVariant, QStringLiteral("near")));
    QCOMPARE(text(), QStringLiteral("beach like:3fa9c2d1e0a"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 1);
    // @ with no selection, right after a like: chip, offers the tiers as rows.
    key(Qt::Key_Escape);
    QVERIFY(!m_builder->property("hasSelection").toBool());
    type(QStringLiteral("@"));
    QVERIFY(!tierPopupOpen());
    QVERIFY(m_builder->findChild<QObject *>(QStringLiteral("input"))->property("popupOpen").toBool());
    key(Qt::Key_Down); key(Qt::Key_Down); key(Qt::Key_Down); key(Qt::Key_Down); key(Qt::Key_Down); // @loose
    key(Qt::Key_Tab);
    QCOMPARE(inputText(), QString());
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(text(), QStringLiteral("beach like:3fa9c2d1e0a@loose"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 2);
    // @ elsewhere (after a tag) is just text.
    load(QStringLiteral("beach"));
    type(QStringLiteral("@"));
    QCOMPARE(inputText(), QStringLiteral("@"));
}

void TestQueryBuilder::enterStillClearsSelection()
{
    load(QStringLiteral("beach like:3fa9c2d1e0a@close"));
    QSignalSpy submitted(m_builder, SIGNAL(submitted()));
    key(Qt::Key_Left, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    key(Qt::Key_Return);
    QVERIFY(!m_builder->property("hasSelection").toBool());
    QVERIFY(!tierPopupOpen());
    QCOMPARE(submitted.count(), 0);
    QCOMPARE(tokens().size(), 2);
    // - on the selected like: chip negates it, as for any chip. (The cursor
    // stayed before the chip, so Shift+→ selects it again.)
    key(Qt::Key_Right, Qt::ShiftModifier);
    QCOMPARE(m_builder->property("selStart").toInt(), 1);
    type(QStringLiteral("-"));
    QVERIFY(tokenNegated(1));
    QCOMPARE(text(), QStringLiteral("beach -like:3fa9c2d1e0a@close"));
    QCOMPARE(m_builder->property("matchCount").toInt(), 1); // {1,3}: beach, far from a
}

void TestQueryBuilder::likeSuggestionRowsAndHint()
{
    load(QString());
    // "like:" is offered among the predicates and, picked, waits for a value.
    type(QStringLiteral("lik"));
    key(Qt::Key_Down);
    key(Qt::Key_Tab);
    QCOMPARE(inputText(), QStringLiteral("like:"));
    QCOMPARE(tokens().size(), 0);
    // With no gallery selection, a single hint row that commits nothing.
    QObject *input = m_builder->findChild<QObject *>(QStringLiteral("input"));
    QVERIFY(input);
    QVariantMap row = input->property("highlightedRow").toMap();
    key(Qt::Key_Down);
    row = input->property("highlightedRow").toMap();
    QCOMPARE(row.value(QStringLiteral("kind")).toString(), QStringLiteral("hint"));
    QVERIFY(row.value(QStringLiteral("name")).toString().contains(QStringLiteral("Find similar")));
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 0);
    QCOMPARE(inputText(), QStringLiteral("like:"));
    // With a selection, one row per photo committing like:<prefix>.
    m_builder->setProperty("similarCandidates", QVariantList{
        QVariantMap{{QStringLiteral("prefix"), QStringLiteral("3fa9c2d1e0a")}, {QStringLiteral("name"), QStringLiteral("a.jpg")}, {QStringLiteral("thumbPath"), QStringLiteral("/p/a.jpg")}},
        QVariantMap{{QStringLiteral("prefix"), QStringLiteral("3fa9c2d1e0b")}, {QStringLiteral("name"), QStringLiteral("b.jpg")}, {QStringLiteral("thumbPath"), QStringLiteral("/p/b.jpg")}},
    });
    QMetaObject::invokeMethod(input, "refreshSuggestions");
    key(Qt::Key_Down);
    row = input->property("highlightedRow").toMap();
    QCOMPARE(row.value(QStringLiteral("kind")).toString(), QStringLiteral("photo"));
    QCOMPARE(row.value(QStringLiteral("name")).toString(), QStringLiteral("a.jpg"));
    key(Qt::Key_Down);
    key(Qt::Key_Return);
    QCOMPARE(tokens().size(), 1);
    QCOMPARE(tokens().at(0).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("3fa9c2d1e0b"));
    QCOMPARE(text(), QStringLiteral("like:3fa9c2d1e0b"));
    QCOMPARE(inputText(), QString());
    // Typed text keeps the photo rows that match: a file name (folded,
    // contains) or a hash prefix (starts with); an exact name pre-highlights.
    type(QStringLiteral("like:A.J"));
    key(Qt::Key_Down);
    row = input->property("highlightedRow").toMap();
    QCOMPARE(row.value(QStringLiteral("kind")).toString(), QStringLiteral("photo"));
    QCOMPARE(row.value(QStringLiteral("name")).toString(), QStringLiteral("a.jpg"));
    key(Qt::Key_Down); // only a.jpg matches, so Down stays on it
    QCOMPARE(input->property("highlightedRow").toMap().value(QStringLiteral("name")).toString(), QStringLiteral("a.jpg"));
    // The row draws the photo's thumbnail to the right of its name.
    std::function<QQuickItem *(QQuickItem *)> findThumb = [&](QQuickItem *item) -> QQuickItem * {
        if (item->objectName() == QLatin1String("photoThumb") && item->isVisible())
            return item;
        for (QQuickItem *c : item->childItems())
            if (QQuickItem *hit = findThumb(c))
                return hit;
        return nullptr;
    };
    QQuickItem *thumb = nullptr;
    QTRY_VERIFY((thumb = findThumb(m_window->contentItem())) != nullptr);
    QVERIFY(thumb->property("source").toUrl().toString().contains(QStringLiteral("thumbs/64/%2Fp%2Fa.jpg")));
    m_input->setProperty("text", QString());
    type(QStringLiteral("like:3fa9c2d1e0b"));
    row = input->property("highlightedRow").toMap(); // exact prefix match is pre-highlighted
    QCOMPARE(row.value(QStringLiteral("name")).toString(), QStringLiteral("b.jpg"));
    m_input->setProperty("text", QString());
    type(QStringLiteral("like:zzz"));
    key(Qt::Key_Down);
    QVERIFY(input->property("highlightedRow").toMap().isEmpty()); // no row, no hint: the text resolves itself
    m_input->setProperty("text", QString());
    // A typed prefix with a tier resolves on Tab like any token.
    type(QStringLiteral("like:3FA9C2D1E0A@same"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(tokens().at(1).toMap().value(QStringLiteral("tier")).toString(), QStringLiteral("same"));
    QCOMPARE(text(), QStringLiteral("like:3fa9c2d1e0b like:3fa9c2d1e0a@same"));
    // An ambiguous prefix stays as text with the parser's message.
    type(QStringLiteral("like:3fa9c2"));
    key(Qt::Key_Tab);
    QCOMPARE(tokens().size(), 2);
    QCOMPARE(inputText(), QStringLiteral("like:3fa9c2"));
}

void TestQueryBuilder::pasteLiteralResolves()
{
    load(QStringLiteral("beach"));
    Clipboard clip;
    clip.setText(QStringLiteral("like:#0F0F0F0F0F0F0F0F@close | like:3fa9c2d1e0a"));
    key(Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(tokens().size(), 4);
    QCOMPARE(tokenType(1), QStringLiteral("pred"));
    QCOMPARE(tokens().at(1).toMap().value(QStringLiteral("value")).toString(), QStringLiteral("#0f0f0f0f0f0f0f0f"));
    QCOMPARE(tokens().at(1).toMap().value(QStringLiteral("tier")).toString(), QStringLiteral("close"));
    QCOMPARE(tokenType(2), QStringLiteral("or"));
    QCOMPARE(tokenType(3), QStringLiteral("pred"));
    QVERIFY(valid());
    QCOMPARE(text(), QStringLiteral("beach (like:#0f0f0f0f0f0f0f0f@close | like:3fa9c2d1e0a)"));
    QVERIFY(!m_builder->property("hasSelection").toBool());
    // A bad reference pastes as a highlighted bad chip.
    clip.setText(QStringLiteral("like:abcdef"));
    key(Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(tokens().size(), 5);
    QCOMPARE(tokenType(4), QStringLiteral("bad"));
    QCOMPARE(m_builder->property("selStart").toInt(), 4);
}

QTEST_MAIN(TestQueryBuilder)
#include "tst_querybuilder.moc"
