// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QtTest>

#include <QGuiApplication>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

// The viewer and slideshow windows own a MediaPlayer that keeps running when the
// window is merely hidden — the audio of a playing video carried on after the
// gallery closed the viewer, until the next open reset it. These tests load
// qml/PhotoViewer.qml and qml/SlideshowView.qml from the source tree, play a
// generated clip, hide the window the way the hosts do (visibility, not the Esc
// handler), and check that playback stops with it.
//
// Needs ffmpeg to synthesise the clip and a Qt Multimedia backend that plays in
// the offscreen platform; the test skips when either is missing.
class TestViewerMedia : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void photoViewerStopsWhenHidden();
    void slideshowStopsWhenHidden();

private:
    QQuickWindow *load(const QString &file, QVariantMap props = {});
    bool waitPlaying(QObject *w, bool playing, int ms)
    {
        return QTest::qWaitFor([w, playing] { return w->property("mediaPlaying").toBool() == playing; }, ms);
    }

    QTemporaryDir m_dir;
    QString m_clip;
    QQmlEngine *m_engine = nullptr;
    QQuickWindow *m_window = nullptr;
};

void TestViewerMedia::initTestCase()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty())
        QSKIP("ffmpeg not found; cannot synthesise a test clip");
    QVERIFY(m_dir.isValid());
    m_clip = m_dir.filePath(QStringLiteral("clip.mp4"));
    // Two seconds of test pattern with a sine tone, so the clip has an audio
    // track like the videos the bug was reported with.
    const int rc = QProcess::execute(ffmpeg, {QStringLiteral("-loglevel"), QStringLiteral("error"), QStringLiteral("-y"),
                                              QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("testsrc=size=64x64:rate=10"),
                                              QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
                                              QStringLiteral("-t"), QStringLiteral("2"), QStringLiteral("-shortest"),
                                              QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), m_clip});
    QVERIFY2(rc == 0 && QFileInfo::exists(m_clip), "ffmpeg failed to write the clip");
}

void TestViewerMedia::init()
{
    m_engine = new QQmlEngine(this);
    // main.cpp sets these for the HEIC/AVIF hint overlay; the viewer reads them unconditionally.
    m_engine->rootContext()->setContextProperty(QStringLiteral("heifSupported"), true);
    m_engine->rootContext()->setContextProperty(QStringLiteral("avifSupported"), true);
}

void TestViewerMedia::cleanup()
{
    delete m_window;
    m_window = nullptr;
    delete m_engine;
    m_engine = nullptr;
}

QQuickWindow *TestViewerMedia::load(const QString &file, QVariantMap props)
{
    QQmlComponent component(m_engine, QUrl::fromLocalFile(QStringLiteral(OMAPIC_QML_DIR) + QLatin1Char('/') + file));
    if (!component.isReady()) {
        qWarning() << component.errorString();
        return nullptr;
    }
    props.insert(QStringLiteral("sources"), QVariant(QStringList{QUrl::fromLocalFile(m_clip).toString()}));
    QObject *root = component.createWithInitialProperties(props);
    if (!root)
        qWarning() << component.errorString();
    m_window = qobject_cast<QQuickWindow *>(root);
    return m_window;
}

void TestViewerMedia::photoViewerStopsWhenHidden()
{
    QVERIFY(load(QStringLiteral("PhotoViewer.qml")));
    QVERIFY(m_window->property("currentIsVideo").toBool());
    QMetaObject::invokeMethod(m_window, "openAt", Q_ARG(QVariant, 0));
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    if (!waitPlaying(m_window, true, 10000))
        QSKIP("the media backend never started playing in the offscreen platform");

    // The gallery closes the viewer by hiding its window (Main.qml's
    // onCloseRequested / onSlideshowRequested), never via player.stop().
    m_window->setVisibility(QWindow::Hidden);
    QVERIFY2(waitPlaying(m_window, false, 3000), "video kept playing after the viewer window was hidden");

    // Re-opening the same item plays it again (the pre-existing restart path).
    QMetaObject::invokeMethod(m_window, "openAt", Q_ARG(QVariant, 0));
    QVERIFY(waitPlaying(m_window, true, 10000));
}

void TestViewerMedia::slideshowStopsWhenHidden()
{
    // Loop the clip: it is only two seconds long, and a video that simply ran
    // out would look like one that was stopped.
    QVERIFY(load(QStringLiteral("SlideshowView.qml"), {{QStringLiteral("loop"), true}}));
    QMetaObject::invokeMethod(m_window, "startAt", Q_ARG(QVariant, 0), Q_ARG(QVariant, true));
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    if (!waitPlaying(m_window, true, 10000))
        QSKIP("the media backend never started playing in the offscreen platform");

    // Esc goes through stop(), which stops the player itself; closing the window
    // from the window manager only hides it, so hiding alone must suffice.
    m_window->setVisibility(QWindow::Hidden);
    QVERIFY2(waitPlaying(m_window, false, 3000), "video kept playing after the slideshow window was hidden");
}

QTEST_MAIN(TestViewerMedia)
#include "tst_viewermedia.moc"
