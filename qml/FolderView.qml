// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls
import Omapic

// Folder browser: one photo-style grid holding the navigable folders (an Up
// entry plus subfolders, each a 2x2 cover mosaic) followed by the photos in the
// current folder. The folder entries come from Library.folderEntries(); the
// photos come from library.filtered (restricted to the folder) and are addressed
// by proxy row, exactly like the main grid — so selection/slideshow are shared.
Item {
    id: fv

    property var library
    property var entries: []
    property string currentFolder: ""
    property color accent: "#4a90d9"
    property bool crop: true
    property int cellSize: 184
    property var selectedIds: []
    property var selectedFolders: []
    // True while a search is active: the view shows flat recursive results, so the
    // empty state reads as "no matches" rather than "no photos in this folder".
    property bool searching: false

    // Folder cells occupy the first `folderCount` grid indices; the rest are
    // photos at proxy row (index - folderCount).
    readonly property int folderCount: entries.length

    // Bumped on any model change so photo cells (which read photoAt() once)
    // re-fetch — a tag edit updates a badge, and a re-sort (layoutChanged) or a
    // reload (modelReset) re-reads every cell in the new order.
    property int dataRevision: 0
    Connections {
        target: fv.library ? fv.library.filtered : null
        function onDataChanged() { fv.dataRevision++ }
        function onLayoutChanged() { fv.dataRevision++ }
        function onModelReset() { fv.dataRevision++ }
    }
    // A favorite/tag change made in another view can remove or alter rows without
    // a dataChanged this view observes, leaving its cached photoAt() snapshots
    // stale. Re-fetch them whenever the view is (re)shown.
    onVisibleChanged: if (visible) fv.dataRevision++

    // The grid's model is a plain count (tiles + photos), so every change to
    // it hands the view a new model: delegates are rebuilt and the scroll drops
    // to the top. The photo count changes under the user's feet — a tag edit
    // moves a photo out of a smart album or a tag filter — so apply those by
    // hand and put the scroll back, now and again after the relayout. (A change
    // in the tiles is navigation, which Main re-anchors anyway.)
    property int photoCount: 0
    function applyPhotoCount() {
        const n = fv.library ? fv.library.filtered.count : 0
        if (n === fv.photoCount)
            return
        const y = fgrid ? fgrid.contentY : 0
        fv.photoCount = n
        if (!fgrid || y <= 0)
            return
        fgrid.contentY = y
        fgrid.returnToBounds()
        Qt.callLater(function () { fgrid.contentY = y; fgrid.returnToBounds() })
    }
    Connections {
        target: fv.library ? fv.library.filtered : null
        // Coalesce a burst of count changes into one rebuild: a filter change
        // removes or inserts rows one contiguous range at a time, and every
        // change to `photoCount` hands the grid a new model (every delegate
        // rebuilt). A tag that alternates photo by photo, like the automatic
        // orientation tags, produces hundreds of ranges per click, which froze
        // the window for seconds. Qt.callLater collapses repeats within a tick.
        function onCountChanged() { Qt.callLater(fv.applyPhotoCount) }
    }
    onLibraryChanged: applyPhotoCount()
    Component.onCompleted: applyPhotoCount()

    signal goUp()                            // climb one level (Up button / Alt+Up)
    signal enterFolder(string path)          // descend into a folder (Enter on a selected folder)
    signal cellClicked(int gridIndex, int modifiers)
    signal cellDoubleClicked(int gridIndex)  // folder -> enter, photo -> slideshow
    signal cellRightClicked(int gridIndex)
    signal selectAllRequested()
    signal slideshowRequested(bool play)
    signal cursorMove(string dir, bool extend)  // arrow-key navigation over the combined grid
    signal tabForward()                          // Tab / Shift+Tab focus cycle (routed by Main)
    signal tabBackward()

    // Columns currently shown, so arrow Up/Down can step a whole row.
    readonly property int columns: fgrid ? Math.max(1, Math.floor(fgrid.width / fgrid.cellWidth)) : 1

    function toTop() { if (fgrid) fgrid.positionViewAtBeginning() }
    // Scroll position, saved/restored by the window around triage mode.
    function scrollY() { return fgrid ? fgrid.contentY : 0 }
    function setScrollY(y) { if (fgrid) fgrid.contentY = y }
    function focusView() { fgrid.forceActiveFocus() }
    // Scroll so the given grid index (used by arrow navigation) stays on screen.
    function ensureVisible(index) { if (fgrid) fgrid.positionViewAtIndex(index, GridView.Contain) }

    // Enter/Return: open the selected folder (descend into it) when exactly one
    // folder and no photos are selected; otherwise start the slideshow as before.
    function activateSelection() {
        if (fv.selectedFolders.length === 1 && fv.selectedIds.length === 0)
            fv.enterFolder(fv.selectedFolders[0])
        else
            fv.slideshowRequested(false)
    }

    // "#rrggbb" for a color, for embedding in the Up button's SVG.
    function hex(c) {
        function h(v) { const s = Math.round(v * 255).toString(16); return s.length < 2 ? "0" + s : s }
        return "#" + h(c.r) + h(c.g) + h(c.b)
    }

    Column {
        anchors.fill: parent
        spacing: 0

        // Title bar: an Up/back button (hidden at the root) plus the current path.
        Rectangle {
            width: parent.width
            height: 36
            color: palette.alternateBase

            ToolButton {
                id: upButton
                anchors.right: parent.right
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                width: 30
                height: 30
                visible: fv.currentFolder !== ""
                onClicked: fv.goUp()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Up")
                contentItem: Image {
                    anchors.centerIn: parent
                    source: "data:image/svg+xml," + encodeURIComponent(
                        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path fill='"
                        + fv.hex(fv.accent)
                        + "' d='M12 3 L20 11 L15 11 L15 20 L9 20 L9 11 L4 11 Z'/></svg>")
                    sourceSize.width: 16
                    sourceSize.height: 16
                    smooth: true
                }
            }
            Label {
                id: crumb
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 10
                anchors.right: upButton.visible ? upButton.left : parent.right
                anchors.rightMargin: upButton.visible ? 6 : 10
                text: fv.currentFolder === "" ? qsTr("Library") : fv.currentFolder
                elide: Text.ElideMiddle
                font.pixelSize: 12
                color: palette.placeholderText
            }
        }

        GridView {
            id: fgrid
            width: parent.width
            height: parent.height - y
            clip: true
            cellWidth: fv.cellSize
            cellHeight: fv.cellSize
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            cacheBuffer: 1200
            flickDeceleration: 2500
            maximumFlickVelocity: 6000
            ScrollBar.vertical: ScrollBar {}

            model: fv.folderCount + fv.photoCount

            focus: true
            keyNavigationEnabled: false
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                    fv.selectAllRequested()
                    event.accepted = true
                }
            }
            // Arrow keys move the selection cursor over the combined folder+photo
            // grid. Alt+Up is the "go up a folder" shortcut, so let it fall through.
            Keys.onLeftPressed: (event) => { fv.cursorMove("left", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onRightPressed: (event) => { fv.cursorMove("right", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onUpPressed: (event) => {
                if (event.modifiers & Qt.AltModifier) { event.accepted = false; return }
                fv.cursorMove("up", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true
            }
            Keys.onDownPressed: (event) => { fv.cursorMove("down", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onSpacePressed: (event) => { fv.slideshowRequested(true); event.accepted = true }
            Keys.onReturnPressed: (event) => { fv.activateSelection(); event.accepted = true }
            Keys.onEnterPressed: (event) => { fv.activateSelection(); event.accepted = true }
            Keys.onTabPressed: (event) => { fv.tabForward(); event.accepted = true }
            Keys.onBacktabPressed: (event) => { fv.tabBackward(); event.accepted = true }

            delegate: Item {
                id: cell
                required property int index
                width: fgrid.cellWidth
                height: fgrid.cellHeight

                readonly property bool isFolder: index < fv.folderCount
                readonly property var entry: isFolder ? fv.entries[index] : null
                readonly property int proxyRow: index - fv.folderCount
                readonly property var photo: {
                    fv.dataRevision
                    return isFolder ? null : (fv.library.filtered.photoAt(proxyRow) || null)
                }

                Loader {
                    anchors.fill: parent
                    sourceComponent: cell.isFolder ? folderComp : photoComp
                }

                Component {
                    id: folderComp
                    FolderMosaicCell {
                        entry: cell.entry
                        accent: fv.accent
                        selected: cell.entry && fv.selectedFolders.indexOf(cell.entry.path) !== -1
                        // Click selects (Ctrl/Shift extend); double-click enters.
                        onClicked: (modifiers) => fv.cellClicked(cell.index, modifiers)
                        onDoubleClicked: fv.cellDoubleClicked(cell.index)
                    }
                }
                Component {
                    id: photoComp
                    PhotoDelegate {
                        accent: fv.accent
                        crop: fv.crop
                        filePath: cell.photo ? cell.photo.filePath : ""
                        isVideo: cell.photo ? (cell.photo.isVideo === true) : false
                        tagCount: cell.photo ? cell.photo.tagCount : 0
                        orientation: cell.photo ? (cell.photo.orientation || "") : ""
                        favorite: cell.photo ? (cell.photo.favorite === true) : false
                        selected: cell.photo ? (fv.selectedIds.indexOf(cell.photo.id) !== -1) : false
                        onClicked: (modifiers) => { if (cell.photo) fv.cellClicked(cell.index, modifiers) }
                        onDoubleClicked: { if (cell.photo) fv.cellDoubleClicked(cell.index) }
                        onRightClicked: { if (cell.photo) fv.cellRightClicked(cell.index) }
                        onFavoriteToggled: { if (cell.photo) fv.library.toggleFavorite(cell.photo.id) }
                    }
                }
            }

            // Match the gallery grid's wheel/trackpad feel: one row per notch.
            WheelScroller { flickable: fgrid; step: fgrid.cellHeight }

            Label {
                anchors.centerIn: parent
                visible: fgrid.count === 0
                text: fv.searching ? qsTr("No photos match your search.")
                                   : qsTr("This folder has no photos.")
                color: palette.placeholderText
            }
        }
    }
}
