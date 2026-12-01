// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls
import Omapic

// Album browser, modeled on FolderView: album tiles (2x2 cover mosaics) at the
// list level, then one album's photos once opened. Albums are logical folders —
// the album entries come from Library.albums; the photos come from
// library.filtered (restricted to the album tag) and are addressed by proxy row,
// exactly like the main grid. Keyboard navigation, selection and slideshow mirror
// the folder view one-for-one (see the av* helpers in Main.qml). Favorites is
// always the first tile; tag filtering and search apply just as in folder view.
Item {
    id: av

    property var library
    property var entries: []
    property int currentAlbum: -1
    property string currentAlbumName: ""
    property color accent: "#4a90d9"
    property bool crop: true
    property int cellSize: 184
    property var selectedIds: []
    property var selectedAlbums: []
    // True while a search is active: the view flattens to matching photos.
    property bool searching: false

    // Album tiles occupy the first `albumCount` grid indices (only at the album
    // list level with no search); the rest are photos at proxy row index-albumCount.
    readonly property int albumCount: entries.length

    // Bumped on any model change so photo cells (which read photoAt() once)
    // re-fetch — a favorite toggle updates a star, and a re-sort (layoutChanged)
    // or a reload (modelReset) re-reads every cell in the new order.
    property int dataRevision: 0
    Connections {
        target: av.library ? av.library.filtered : null
        function onDataChanged() { av.dataRevision++ }
        function onLayoutChanged() { av.dataRevision++ }
        function onModelReset() { av.dataRevision++ }
    }
    // A favorite/tag change made in another view can remove or alter rows without
    // a dataChanged this view observes, leaving its cached photoAt() snapshots
    // stale. Re-fetch them whenever the view is (re)shown.
    onVisibleChanged: if (visible) av.dataRevision++

    // The grid's model is a plain count (tiles + photos), so every change to
    // it hands the view a new model: delegates are rebuilt and the scroll drops
    // to the top. The photo count changes under the user's feet — a tag edit
    // moves a photo out of a smart album or a tag filter — so apply those by
    // hand and put the scroll back, now and again after the relayout. (A change
    // in the tiles is navigation, which Main re-anchors anyway.)
    property int photoCount: 0
    function applyPhotoCount() {
        const n = av.library ? av.library.filtered.count : 0
        if (n === av.photoCount)
            return
        const y = agrid ? agrid.contentY : 0
        av.photoCount = n
        if (!agrid || y <= 0)
            return
        agrid.contentY = y
        agrid.returnToBounds()
        Qt.callLater(function () { agrid.contentY = y; agrid.returnToBounds() })
    }
    Connections {
        target: av.library ? av.library.filtered : null
        // Coalesce a burst of count changes into one rebuild (see FolderView):
        // a filter change arrives as one signal per contiguous row range, and
        // each `photoCount` change rebuilds every delegate in the grid.
        function onCountChanged() { Qt.callLater(av.applyPhotoCount) }
    }
    onLibraryChanged: applyPhotoCount()
    Component.onCompleted: applyPhotoCount()

    signal goUp()                            // back to the album list (Alt+Up / Back)
    signal enterAlbum(int albumId)           // open an album (Enter on a selected tile)
    signal newSmartAlbumRequested()          // the "New Smart Album" button
    signal cellClicked(int gridIndex, int modifiers)
    signal cellDoubleClicked(int gridIndex)  // album -> open, photo -> view
    signal cellRightClicked(int gridIndex)
    signal photoFavoriteToggled(int id)
    signal selectAllRequested()
    signal slideshowRequested(bool play)
    signal cursorMove(string dir, bool extend)  // arrow-key nav over the combined grid
    signal tabForward()
    signal tabBackward()

    // Columns currently shown, so arrow Up/Down can step a whole row.
    readonly property int columns: agrid ? Math.max(1, Math.floor(agrid.width / agrid.cellWidth)) : 1

    function toTop() { if (agrid) agrid.positionViewAtBeginning() }
    // Scroll position, saved/restored by the window around triage mode.
    function scrollY() { return agrid ? agrid.contentY : 0 }
    function setScrollY(y) { if (agrid) agrid.contentY = y }
    function focusView() { if (agrid) agrid.forceActiveFocus() }
    function ensureVisible(index) { if (agrid) agrid.positionViewAtIndex(index, GridView.Contain) }

    // Enter/Return: open the selected album (descend into it) when exactly one
    // album tile and no photos are selected; otherwise start the slideshow.
    function activateSelection() {
        if (av.selectedAlbums.length === 1 && av.selectedIds.length === 0)
            av.enterAlbum(av.selectedAlbums[0])
        else
            av.slideshowRequested(false)
    }

    // "#rrggbb" for a color, for the Up button's SVG (matches FolderView).
    function hex(c) {
        function h(v) { const s = Math.round(v * 255).toString(16); return s.length < 2 ? "0" + s : s }
        return "#" + h(c.r) + h(c.g) + h(c.b)
    }

    Column {
        anchors.fill: parent
        spacing: 0

        // Title bar: a Back button (only inside an album) plus the album name.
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
                visible: av.currentAlbum > 0
                onClicked: av.goUp()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Back to albums")
                contentItem: Image {
                    anchors.centerIn: parent
                    source: "data:image/svg+xml," + encodeURIComponent(
                        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path fill='"
                        + av.hex(av.accent)
                        + "' d='M12 3 L20 11 L15 11 L15 20 L9 20 L9 11 L4 11 Z'/></svg>")
                    sourceSize.width: 16
                    sourceSize.height: 16
                    smooth: true
                }
            }
            // Create a smart album; only at the album-list level (there's no "add
            // to" concept inside an album, and smart albums have no manual members).
            Button {
                id: newSmartBtn
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                height: 28
                flat: true
                visible: av.currentAlbum <= 0 && !av.searching
                text: qsTr("＋ Smart Album")
                font.pixelSize: 12
                onClicked: av.newSmartAlbumRequested()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Create an album that auto-fills from a tag query")
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 10
                anchors.right: upButton.visible ? upButton.left
                             : newSmartBtn.visible ? newSmartBtn.left : parent.right
                anchors.rightMargin: (upButton.visible || newSmartBtn.visible) ? 6 : 10
                text: av.currentAlbum > 0 ? av.currentAlbumName : qsTr("Albums")
                elide: Text.ElideMiddle
                font.pixelSize: 12
                color: palette.placeholderText
            }
        }

        GridView {
            id: agrid
            width: parent.width
            height: parent.height - y
            clip: true
            cellWidth: av.cellSize
            cellHeight: av.cellSize
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            cacheBuffer: 1200
            flickDeceleration: 2500
            maximumFlickVelocity: 6000
            ScrollBar.vertical: ScrollBar {}

            model: av.albumCount + av.photoCount

            focus: true
            keyNavigationEnabled: false
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                    av.selectAllRequested()
                    event.accepted = true
                }
            }
            // Arrow keys move the selection cursor over the combined album+photo
            // grid. Alt+Up is "back to the album list", so let it fall through.
            Keys.onLeftPressed: (event) => { av.cursorMove("left", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onRightPressed: (event) => { av.cursorMove("right", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onUpPressed: (event) => {
                if (event.modifiers & Qt.AltModifier) { event.accepted = false; return }
                av.cursorMove("up", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true
            }
            Keys.onDownPressed: (event) => { av.cursorMove("down", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
            Keys.onSpacePressed: (event) => { av.slideshowRequested(true); event.accepted = true }
            Keys.onReturnPressed: (event) => { av.activateSelection(); event.accepted = true }
            Keys.onEnterPressed: (event) => { av.activateSelection(); event.accepted = true }
            Keys.onTabPressed: (event) => { av.tabForward(); event.accepted = true }
            Keys.onBacktabPressed: (event) => { av.tabBackward(); event.accepted = true }

            delegate: Item {
                id: cell
                required property int index
                width: agrid.cellWidth
                height: agrid.cellHeight

                readonly property bool isAlbum: index < av.albumCount
                readonly property var entry: isAlbum ? av.entries[index] : null
                readonly property int proxyRow: index - av.albumCount
                readonly property var photo: {
                    av.dataRevision
                    return isAlbum ? null : (av.library.filtered.photoAt(proxyRow) || null)
                }

                Loader {
                    anchors.fill: parent
                    sourceComponent: cell.isAlbum ? albumComp : photoComp
                }

                Component {
                    id: albumComp
                    FolderMosaicCell {
                        // Prefix a star on the Favorites tile so it reads as special;
                        // carry `smart` so the cell shows the smart-album badge.
                        entry: cell.entry ? ({
                            name: (cell.entry.favorite ? "★  " : "") + cell.entry.name,
                            count: cell.entry.count,
                            thumbs: cell.entry.thumbs,
                            smart: cell.entry.smart === true
                        }) : ({})
                        accent: av.accent
                        selected: cell.entry && av.selectedAlbums.indexOf(cell.entry.id) !== -1
                        onClicked: (modifiers) => av.cellClicked(cell.index, modifiers)
                        onDoubleClicked: av.cellDoubleClicked(cell.index)
                        onRightClicked: av.cellRightClicked(cell.index)
                    }
                }
                Component {
                    id: photoComp
                    PhotoDelegate {
                        accent: av.accent
                        crop: av.crop
                        filePath: cell.photo ? cell.photo.filePath : ""
                        isVideo: cell.photo ? (cell.photo.isVideo === true) : false
                        tagCount: cell.photo ? cell.photo.tagCount : 0
                        orientation: cell.photo ? (cell.photo.orientation || "") : ""
                        favorite: cell.photo ? (cell.photo.favorite === true) : false
                        selected: cell.photo ? (av.selectedIds.indexOf(cell.photo.id) !== -1) : false
                        onClicked: (modifiers) => { if (cell.photo) av.cellClicked(cell.index, modifiers) }
                        onDoubleClicked: { if (cell.photo) av.cellDoubleClicked(cell.index) }
                        onRightClicked: { if (cell.photo) av.cellRightClicked(cell.index) }
                        onFavoriteToggled: { if (cell.photo) av.photoFavoriteToggled(cell.photo.id) }
                    }
                }
            }

            WheelScroller { flickable: agrid; step: agrid.cellHeight }

            Label {
                anchors.centerIn: parent
                width: parent.width - 48
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: agrid.count === 0
                text: av.searching ? qsTr("No photos match your search.")
                    : av.currentAlbum > 0 ? qsTr("This album is empty.")
                    : qsTr("No albums yet. Right-click a photo and choose “Add to album” to create one.")
                color: palette.placeholderText
            }
        }
    }
}
