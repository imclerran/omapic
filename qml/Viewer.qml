// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Window
import Omapic

// Standalone viewer root for `omapic <file> […]` and for the query launches
// (`omapic view '<query>'`, `omapic slideshow '<query>'`). No Library, no
// database — just the PhotoViewer over the launch files, with a SlideshowView
// it can hand off to (or, for a slideshow launch, start in straight away).
// launchUrls / launchSinglePath / launchSlideshow / launchSlideshowOptions /
// launchFullscreen are set as context properties by main.cpp.
PhotoViewer {
    id: viewer

    sources: launchUrls

    // The slideshow runs full screen over this window, which stays mapped
    // underneath (see transientParent below). So a playing video is paused for
    // the handoff — otherwise its audio would carry on under the slideshow — and
    // picked up again when the slideshow ends.
    property bool resumeMediaAfterSlideshow: false

    // Position the current photo within a (possibly reordered) playlist, then run.
    function startSlideshowAt(list, srcUrl) {
        const s = String(srcUrl)
        let pos = 0
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i]) === s) { pos = i; break }
        }
        resumeMediaAfterSlideshow = viewer.mediaPlaying
        viewer.pauseMedia()
        slideshow.sources = list
        slideshow.startAt(pos, true)
    }

    onSlideshowRequested: {
        // One launch path => slideshow the whole directory tree (enumerated
        // off-thread, .nomedia-aware); a list of paths => just those files.
        if (launchSinglePath && viewer.currentSource !== "")
            scanner.expandDirectoryTree(viewer.currentSource)
        else
            viewer.startSlideshowAt(viewer.sources, viewer.currentSource)
    }
    onCloseRequested: Qt.quit()

    MediaScanner {
        id: scanner
        onExpanded: (urls) => viewer.startSlideshowAt(urls, viewer.currentSource)
    }

    SlideshowView {
        id: slideshow
        // Theme actions need the Library, which the standalone viewer doesn't
        // have, so they stay unconnected here (the menu items are no-ops).

        // A nested Window is transient for its enclosing Window by default, and
        // Qt's Wayland backend never maps a toplevel whose transient parent is
        // hidden. On a command-line slideshow launch the viewer window is never
        // shown, so the slideshow must stand on its own or it never appears.
        transientParent: launchSlideshow ? null : viewer

        // A slideshow launched from the command line is the whole session:
        // leaving it (Esc) quits rather than dropping back to a viewer window
        // that was never shown. One started from the viewer drops back to it,
        // resuming the video it paused for the handoff.
        onVisibilityChanged: {
            if (visibility !== Window.Hidden)
                return
            if (launchSlideshow) {
                Qt.quit()
                return
            }
            if (viewer.resumeMediaAfterSlideshow) {
                viewer.resumeMediaAfterSlideshow = false
                viewer.resumeMedia()
            }
        }
    }

    Component.onCompleted: {
        if (launchSlideshow) {
            const o = launchSlideshowOptions
            slideshow.intervalMs = o.intervalMs
            slideshow.shuffle = o.shuffle
            slideshow.transitionMs = o.fade ? 280 : 0
            slideshow.loop = o.loop
            slideshow.sources = launchUrls
            slideshow.startAt(o.startIndex, true)
            return
        }
        viewer.openAt(0)
        viewer.visibility = launchFullscreen ? Window.FullScreen : Window.Windowed
    }
}
