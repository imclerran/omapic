// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtCore
import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Omapic

ApplicationWindow {
    id: win
    width: 1280
    height: 820
    visible: true
    title: qsTr("Omapic")
    // Match the gallery's background so a resize (or any un-painted frame) exposes
    // the theme colour rather than Qt's default window grey. Read it from the
    // application palette (SystemPalette), not the window's own `palette`: the
    // gtk3 platform theme stamps a light palette on the window at creation (see
    // main.cpp), so `palette.base` here is that light grey, while the gallery and
    // delegates — which resolve against the app palette — are correctly dark.
    color: appPalette.base
    SystemPalette { id: appPalette }

    readonly property color accent: omarchyTheme.accent

    // Grid thumbnail sizes (square cell edge, px): xs, sm, md, lg, xl. "md" is
    // the original default. The chosen index is persisted in gallerySettings.
    readonly property var thumbSizes: [120, 152, 184, 240, 320]
    readonly property int thumbIndex: Math.max(0, Math.min(thumbSizes.length - 1, gallerySettings.thumbIndex))
    readonly property int cellSize: thumbSizes[thumbIndex]

    // Sample photos for the tag-info popover (the autocomplete's side panel): the
    // two best photos carrying a tag (most-tagged and most varied, favorites
    // boosted). Hosts get the lookup only while the setting is on; null leaves
    // the popover text-only.
    function tagSamples(name) { return library.tagSamplePaths(name, 2) }
    readonly property var tagSampleFn: gallerySettings.tagPopoverThumbs ? win.tagSamples : null

    // Below this window width the four-view segmented bar can't share the toolbar
    // with the other controls, so it collapses to a single current-view button
    // that opens a vertical bar popup. Tunable.
    readonly property bool compactViews: width < 1040

    // Multi-selection state: ids of selected photos, plus the anchor row for
    // shift-range selection. Reassign selectedIds wholesale so bindings update.
    property var selectedIds: []
    property int anchorIndex: -1
    property int cursorIndex: -1

    // Folder-view selection: paths of selected folders (photos reuse selectedIds),
    // with a grid-index anchor/cursor spanning folders and photos for Shift-range.
    property var selectedFolders: []
    property int fvAnchor: -1
    property int fvCursor: -1

    // Album-view selection: ids of selected album tiles (photos reuse selectedIds),
    // with a grid-index anchor/cursor spanning album tiles and photos — the album
    // mirror of the folder-view selection state above.
    property var selectedAlbums: []
    property int avAnchor: -1
    property int avCursor: -1

    // The photo the right-click context menu currently targets. Set when the
    // menu opens and read by the menu items and the remove/delete confirm dialogs.
    property int menuPhotoId: -1
    property string menuPhotoName: ""
    property bool menuPhotoIsVideo: false
    // Albums the current context-menu target(s) already belong to, so the "Add to
    // album" submenu can mark them (a check, or a filled star for Favorites).
    // Recomputed each time the menu opens (see openPhotoMenu).
    property var menuAlbumIds: []

    // Central view mode: "ungrouped", "timeline", "folder", or "albums". Restored
    // from and persisted to gallerySettings (see below). The header switch sets it.
    property string viewMode: "timeline"

    // --- Triage mode -------------------------------------------------------------
    // Tag photos one at a time without leaving the keyboard. While active, the
    // header, left column, central view and footer each swap to a triage
    // counterpart (StackLayouts keyed on this one flag); the hidden gallery
    // regions neither paint nor receive keys. The session object holds the queue,
    // history, recent tags and undo stack shared by those regions; the actions
    // themselves go through the Library (see triageApply & co. below), so
    // implications, aliases and sidecar export behave exactly as they do in the
    // detail panel. The gallery's selection and scroll position are captured at
    // entry and restored on exit.
    readonly property bool triageActive: triage.active
    TriageSession { id: triage }

    // Ctrl+T enters triage from the keyboard (the header button and the photo
    // context menu are the other two entry points; all three share one rule).
    Shortcut {
        sequence: "Ctrl+T"
        enabled: !win.triageActive && library.fatalError === ""
        onActivated: win.enterTriage()
    }

    // Ctrl+Space toggles Favorites for the selected photo(s), the gallery-side
    // counterpart of triage's favorite key. Window-wide (like Ctrl+T) so it works
    // in all four views and from the detail panel; the viewer and slideshow are
    // separate windows, so it never fires over them. Kept enabled even with an
    // empty selection so Ctrl+Space doesn't fall through to a view's plain-Space
    // handler and start a slideshow.
    Shortcut {
        sequence: "Ctrl+Space"
        enabled: !win.triageActive && library.fatalError === ""
        onActivated: win.toggleSelectedFavorites()
    }
    // One favorite status across the selection flips it; a mix adds the
    // non-favorites, so a partly starred selection ends up fully starred rather
    // than losing stars the user already set.
    function toggleSelectedFavorites() {
        const ids = win.selectedIds
        if (ids.length === 0)
            return
        const notFav = ids.filter(function (id) { return !library.isFavorite(id) })
        if (notFav.length === 0)
            library.setFavorite(ids, false)     // all favorites → unstar them all
        else
            library.setFavorite(notFav, true)   // none or some → star the rest
    }

    // Display label for a view mode (the compact switcher's current-view button).
    function viewLabel(mode) {
        return mode === "timeline" ? qsTr("Timeline")
             : mode === "folder"   ? qsTr("Folders")
             : mode === "albums"   ? qsTr("Albums")
                                   : qsTr("Flat")
    }

    // Folder view: the directory currently shown. "" = the root level (library
    // root folders as tiles, plus any orphan photos in the grid).
    property string currentFolder: ""
    // The navigable entries (up tile + subfolders, or the roots) for currentFolder.
    // Refreshed explicitly since folderEntries() isn't a notifying property.
    property var folderEntries: []
    function refreshFolderEntries() {
        // While searching, folder view flattens to recursive results — hide the
        // navigation tiles so only the matching photos show.
        const searching = library.filtered.searchText.length > 0
        win.folderEntries = (win.viewMode === "folder" && !searching)
                            ? library.folderEntries(win.currentFolder) : []
    }

    // Album view: the album currently open (-1 = the album-list level), its name
    // for the breadcrumb, and the album tiles shown at the list level.
    property int currentAlbum: -1
    property string currentAlbumName: ""
    property var albumEntries: []
    function refreshAlbumEntries() {
        // Tiles show only at the album-list level with no search; inside an album
        // or while searching, the grid flattens to photos (like folder view).
        const searching = library.filtered.searchText.length > 0
        win.albumEntries = (win.viewMode === "albums" && win.currentAlbum <= 0 && !searching)
                           ? library.albums : []
    }

    // Open an album (drill into its photos); leave it (back to the album list).
    function enterAlbum(id) {
        for (let i = 0; i < win.albumEntries.length; ++i) {
            if (win.albumEntries[i].id === id) {
                win.currentAlbumName = win.albumEntries[i].name
                break
            }
        }
        win.currentAlbum = id // onCurrentAlbumChanged refilters + refreshes
        win.focusGalleryView()
    }
    // Climb back to the album list, landing with the album just left selected and
    // the grid focused — mirroring folder view's fvGoUp.
    function leaveAlbum() {
        if (win.currentAlbum <= 0)
            return
        const left = win.currentAlbum
        win.currentAlbum = -1 // onCurrentAlbumChanged refilters + rebuilds tiles
        win.currentAlbumName = ""
        const idx = win.avAlbumIndexOf(left)
        if (idx >= 0)
            win.avSelectGridIndex(idx)
        win.focusGalleryView()
    }

    onViewModeChanged: {
        if (win.viewMode === "folder") {
            win.currentFolder = ""
            win.refreshFolderEntries()
        }
        if (win.viewMode === "albums") {
            win.currentAlbum = -1
            win.currentAlbumName = ""
            win.refreshAlbumEntries()
        }
        win.applyViewFilter() // batch dedup/sort/folder/album changes into one re-filter
        win.scrollGalleryToTop()
    }
    onCurrentAlbumChanged: {
        // Opening/closing an album is a fresh context; drop the selection.
        win.selectedIds = []
        win.selectedAlbums = []
        win.anchorIndex = -1
        win.cursorIndex = -1
        win.avAnchor = -1
        win.avCursor = -1
        win.applyViewFilter()     // restrict to the album (or back to the list)
        win.refreshAlbumEntries()
        win.scrollGalleryToTop()
    }
    onCurrentFolderChanged: {
        // Entering a new folder is a fresh context; drop the previous selection.
        win.selectedIds = []
        win.selectedFolders = []
        win.fvAnchor = -1
        win.fvCursor = -1
        win.applyViewFilter() // restrict to the new directory in one pass
        win.refreshFolderEntries()
        win.scrollGalleryToTop()
    }

    // Alt+Up climbs one folder level while browsing folders, mirroring the Up
    // button. Disabled at the root (nothing to climb to).
    Shortcut {
        sequence: "Alt+Up"
        enabled: !win.triageActive
                 && ((win.viewMode === "folder" && win.currentFolder !== "")
                     || (win.viewMode === "albums" && win.currentAlbum > 0))
        onActivated: win.viewMode === "folder" ? win.fvGoUp() : win.leaveAlbum()
    }

    // --- Tab focus cycle: add-a-tag field → tag filter → gallery → main search ---
    // Four stops. focusStop(i) returns false when stop i is currently unavailable
    // (the add-tag field with no photo selected, or the tag filter with no tags),
    // so tabStepTo skips it and keeps going the same direction. The gallery stop
    // routes to whichever of the three views is active.
    function focusGalleryView() {
        // Deferred: moving focus to the view synchronously from the text field's
        // own Tab key event doesn't stick (the GridView/ListView ends up handing
        // focus to an internal item). Run it after the key event settles.
        Qt.callLater(function () {
            if (win.viewMode === "timeline") timelineView.focusView()
            else if (win.viewMode === "folder") folderView.focusView()
            else if (win.viewMode === "albums") albumView.focusView()
            else grid.forceActiveFocus()
        })
    }
    function focusStop(i) {
        if (i === 0) return detailPanel.focusTagInput()   // false: no photo selected
        if (i === 1) return tagSidebar.focusSearch()      // false: no tags to filter
        if (i === 2) { win.focusGalleryView(); return true }
        if (i === 3) { gallerySearch.forceActiveFocus(); return true }
        return false
    }
    function tabStepTo(index, forward) {
        for (let k = 0; k < 4; ++k) {
            const i = ((index % 4) + 4) % 4
            if (win.focusStop(i))
                return
            index += forward ? 1 : -1
        }
    }

    // Brief, self-dismissing status message (wallpaper added, Aether failed, …).
    function toast(message) {
        toastLabel.text = message
        toastPopup.open()
        toastTimer.restart()
    }

    // The unshuffled slideshow playlist (grid order), kept so shuffle can be
    // toggled live.
    property var slideshowBase: []
    // Image-shuffle state for the CURRENT slideshow only; seeded from the saved
    // setting at start, toggled by 's' without changing the saved default.
    property bool slideshowShuffleActive: false
    // Folder-shuffle state for the CURRENT slideshow: play each folder's photos
    // together but visit the folders in random order. Seeded from the saved
    // setting at start; folder order stays fixed while 's' toggles image shuffle.
    property bool slideshowFolderShuffleActive: false

    // The folder (directory) portion of a source URL/path.
    function folderOf(src) {
        const s = "" + src
        const slash = s.lastIndexOf('/')
        return slash >= 0 ? s.substring(0, slash) : ""
    }

    // Fisher-Yates shuffle of arr[from+1 .. end] in place, leaving arr[0..from]
    // pinned. from = -1 (default) shuffles the whole array.
    function shuffleTail(arr, from) {
        if (from === undefined)
            from = -1
        for (let i = arr.length - 1; i > from + 1; --i) {
            const j = from + 1 + Math.floor(Math.random() * (i - from))
            const t = arr[i]; arr[i] = arr[j]; arr[j] = t
        }
    }

    // The order in which folders first appear in a source list.
    function folderSequence(list) {
        const seen = ({})
        const seq = []
        for (let i = 0; i < list.length; ++i) {
            const d = folderOf(list[i])
            if (!seen[d]) { seen[d] = true; seq.push(d) }
        }
        return seq
    }

    // Reorder `base` (grid order) into folder-grouped play order: folders are
    // visited in random order (or `fixedFolderOrder` when given, so live image-
    // shuffle toggles don't re-scramble the folders), and photos within a folder
    // keep grid order unless `imageShuffle` is on. When `pinnedSrc` is given (and
    // no fixed order), its folder goes first and begins on that photo, so the
    // result opens on it.
    function orderByFolderShuffle(base, imageShuffle, pinnedSrc, fixedFolderOrder) {
        pinnedSrc = pinnedSrc || ""
        const groups = ({})
        const natural = []
        for (let k = 0; k < base.length; ++k) {
            const d = folderOf(base[k])
            if (groups[d] === undefined) { groups[d] = []; natural.push(d) }
            groups[d].push(base[k])
        }

        const pinnedDir = pinnedSrc !== "" ? folderOf(pinnedSrc) : null
        const usingFixed = fixedFolderOrder !== undefined && fixedFolderOrder.length > 0
        let dirs
        if (usingFixed) {
            dirs = []
            for (let i = 0; i < fixedFolderOrder.length; ++i)
                if (groups[fixedFolderOrder[i]] !== undefined && dirs.indexOf(fixedFolderOrder[i]) === -1)
                    dirs.push(fixedFolderOrder[i])
            // Append any folders the fixed order didn't mention (robustness).
            for (let i = 0; i < natural.length; ++i)
                if (dirs.indexOf(natural[i]) === -1) dirs.push(natural[i])
        } else {
            dirs = natural.slice()
            let pinnedCount = 0
            if (pinnedDir !== null && groups[pinnedDir] !== undefined) {
                dirs.splice(dirs.indexOf(pinnedDir), 1); dirs.unshift(pinnedDir); pinnedCount = 1
            }
            shuffleTail(dirs, pinnedCount - 1)
        }

        const out = []
        for (let di = 0; di < dirs.length; ++di) {
            let items = groups[dirs[di]].slice()
            const isPinnedFolder = !usingFixed && pinnedDir !== null && di === 0 && dirs[di] === pinnedDir
            if (isPinnedFolder) {
                const p = items.indexOf(pinnedSrc)
                if (imageShuffle) {
                    if (p > 0) { items.splice(p, 1); items.unshift(pinnedSrc) }
                    shuffleTail(items, 0) // keep the pinned photo first, shuffle the rest
                } else if (p > 0) {
                    items = items.slice(p).concat(items.slice(0, p)) // rotate to start on it
                }
            } else if (imageShuffle) {
                shuffleTail(items, -1)
            }
            for (let m = 0; m < items.length; ++m) out.push(items[m])
        }
        return out
    }

    function selectRange(a, b) {
        const lo = Math.min(a, b)
        const hi = Math.max(a, b)
        const ids = []
        for (let r = lo; r <= hi; ++r) {
            const rid = library.filtered.idAt(r)
            if (rid >= 0)
                ids.push(rid)
        }
        selectedIds = ids
    }

    // Clear the gallery selection (e.g. clicking empty space in the grid).
    function clearSelection() {
        selectedIds = []
        selectedFolders = []
        anchorIndex = -1
        cursorIndex = -1
        fvAnchor = -1
        fvCursor = -1
        grid.forceActiveFocus()
    }

    // Select every photo in the current (filtered) gallery.
    function selectAll() {
        const n = library.filtered.count
        if (n === 0)
            return
        selectRange(0, n - 1)
        anchorIndex = 0
        cursorIndex = n - 1
    }

    // Re-anchor the gallery to the top. Deferred so it runs after the filter
    // model has updated, avoiding a GridView originY gap (blank space above the
    // results) when the filter changes while scrolled down.
    function scrollGalleryToTop() {
        Qt.callLater(function () {
            grid.positionViewAtBeginning()
            timelineView.toTop()
            folderView.toTop()
            albumView.toTop()
        })
    }

    // Set while a mutation that must keep the gallery in place is running, so the
    // foldersChanged handler skips its scroll-to-top (see withPreservedGalleryScroll).
    property bool preservingGalleryScroll: false

    // Run a mutation that refreshes the photo model (tag rename/delete, image
    // delete/remove) without the gallery jumping to the top. Those paths call
    // setPhotos(), which splices the model in place and so keeps the view where
    // it was; capturing and restoring contentY around it, deferred once more for
    // the view's relayout, backstops the cases where it has to reset instead.
    function withPreservedGalleryScroll(fn) {
        const y = grid.contentY
        preservingGalleryScroll = true
        try {
            fn()
        } finally {
            grid.contentY = y
            Qt.callLater(function () {
                grid.contentY = y
                win.preservingGalleryScroll = false
            })
        }
    }

    // Keep the gallery in place when applying/removing tags. Small edits update
    // the model in place and don't move the grid; a large selection runs on the
    // worker thread and reloads the model (setPhotos) on completion, which splices
    // the rows in place and keeps the grid too, except when it has to reset.
    // Capture contentY around the operation and restore it as a backstop —
    // immediately for the synchronous (small) case, and again once the background
    // job finishes (busy returns to false) for the large case.
    property real galleryTagScrollY: 0
    property bool galleryTagScrollPending: false
    function withPreservedGalleryScrollTagging(fn) {
        const y = grid.contentY
        galleryTagScrollY = y
        fn()
        if (library.busy) {
            // The edit was handed to the worker; restore after it reloads the model.
            galleryTagScrollPending = true
        } else {
            grid.contentY = y
            Qt.callLater(function () { grid.contentY = y })
        }
    }

    Connections {
        target: library
        function onBusyChanged() {
            if (!library.busy && win.galleryTagScrollPending) {
                win.galleryTagScrollPending = false
                grid.contentY = win.galleryTagScrollY
                Qt.callLater(function () { grid.contentY = win.galleryTagScrollY })
            }
        }
    }

    // Drop any selected ids whose photos are no longer visible in the gallery —
    // either gone from the active set (a folder was disabled or removed) or hidden
    // by the current tag/search filter. This keeps context-menu actions and the
    // detail pane from touching photos the user can't actually see.
    function pruneSelection() {
        if (selectedIds.length === 0)
            return
        const kept = selectedIds.filter(function (id) { return library.filtered.containsId(id) })
        if (kept.length !== selectedIds.length) {
            selectedIds = kept
            if (kept.length === 0) {
                anchorIndex = -1
                cursorIndex = -1
            }
        }
    }

    function handleClick(index, id, modifiers) {
        if ((modifiers & Qt.ShiftModifier) && anchorIndex >= 0) {
            cursorIndex = index
            selectRange(anchorIndex, cursorIndex)
        } else if (modifiers & Qt.ControlModifier) {
            const arr = selectedIds.slice()
            const pos = arr.indexOf(id)
            if (pos === -1)
                arr.push(id)
            else
                arr.splice(pos, 1)
            selectedIds = arr
            anchorIndex = index
            cursorIndex = index
        } else {
            selectedIds = [id]
            anchorIndex = index
            cursorIndex = index
        }
        // Return keyboard focus to whichever view is showing, so arrow keys and
        // Space keep working right after a click.
        if (win.viewMode === "timeline")
            timelineView.focusView()
        else if (win.viewMode === "folder")
            folderView.focusView()
        else if (win.viewMode === "albums")
            albumView.focusView()
        else
            grid.forceActiveFocus()
    }

    // Open the right-click context menu for a photo, matching the grid's behavior:
    // a right-click on a photo outside the current multi-selection selects just
    // that one first; a right-click inside it keeps the whole selection. Shared by
    // the grid and timeline so both menus behave identically.
    function openPhotoMenu(index, id, fileName, isVideo) {
        if (win.selectedIds.length <= 1 || win.selectedIds.indexOf(id) === -1)
            win.handleClick(index, id, 0)
        win.menuPhotoId = id
        win.menuPhotoName = fileName
        win.menuPhotoIsVideo = isVideo === true
        // Which albums the target(s) are already in, for the "Add to album" marks.
        win.menuAlbumIds = library.commonAlbumIds(win.selectedIds)
        if (win.selectedIds.length > 1)
            multiPhotoMenu.popup()
        else
            photoMenu.popup()
    }

    // --- Folder-view selection ----------------------------------------------
    // The folder grid indexes an optional Up cell, then folders, then photos.
    // Map a grid index to its item, or null for Up / an empty row.
    function fvItemAt(gridIndex) {
        const fc = folderView.folderCount
        if (gridIndex < fc) {
            const e = folderView.entries[gridIndex]
            return e ? { type: "folder", path: e.path } : null
        }
        const id = library.filtered.idAt(gridIndex - fc)
        return id >= 0 ? { type: "photo", id: id } : null
    }

    // Select the contiguous grid range [a, b] into selectedFolders/selectedIds.
    function fvApplyRange(a, b) {
        const lo = Math.min(a, b), hi = Math.max(a, b)
        const folders = [], ids = []
        for (let i = lo; i <= hi; ++i) {
            const it = fvItemAt(i)
            if (!it) continue
            if (it.type === "folder") folders.push(it.path)
            else ids.push(it.id)
        }
        selectedFolders = folders
        selectedIds = ids
    }

    // Click on a folder or photo cell: plain = replace, Ctrl = toggle, Shift =
    // range from the anchor. (The Up cell navigates instead; see FolderView.)
    function fvClick(gridIndex, modifiers) {
        const it = fvItemAt(gridIndex)
        if (!it)
            return
        if ((modifiers & Qt.ShiftModifier) && fvAnchor >= 0) {
            fvCursor = gridIndex
            fvApplyRange(fvAnchor, fvCursor)
        } else if (modifiers & Qt.ControlModifier) {
            if (it.type === "folder") {
                const arr = selectedFolders.slice()
                const p = arr.indexOf(it.path)
                if (p === -1) arr.push(it.path); else arr.splice(p, 1)
                selectedFolders = arr
            } else {
                const arr = selectedIds.slice()
                const p = arr.indexOf(it.id)
                if (p === -1) arr.push(it.id); else arr.splice(p, 1)
                selectedIds = arr
            }
            fvAnchor = gridIndex; fvCursor = gridIndex
        } else {
            if (it.type === "folder") { selectedFolders = [it.path]; selectedIds = [] }
            else { selectedIds = [it.id]; selectedFolders = [] }
            fvAnchor = gridIndex; fvCursor = gridIndex
        }
        folderView.focusView()
    }

    // Double-click: enter a folder, or view a photo.
    function fvDoubleClick(gridIndex) {
        const fc = folderView.folderCount
        if (gridIndex < fc) {
            const e = folderView.entries[gridIndex]
            if (e)
                win.fvEnterFolder(e.path)
        } else {
            const id = library.filtered.idAt(gridIndex - fc)
            if (id >= 0) win.openViewer(id)
        }
    }

    function fvRightClick(gridIndex) {
        const fc = folderView.folderCount
        if (gridIndex < fc)
            return // no context menu for folders
        const row = gridIndex - fc
        const id = library.filtered.idAt(row)
        if (id < 0)
            return
        const ph = library.filtered.photoAt(row)
        win.openPhotoMenu(row, id, ph ? ph.fileName : "", ph ? ph.isVideo === true : false)
    }

    // Ctrl+A in the folder grid selects every folder and photo shown.
    function fvSelectAll() {
        const total = folderView.folderCount + library.filtered.count
        if (total === 0) return
        fvApplyRange(0, total - 1)
        fvAnchor = 0; fvCursor = total - 1
    }

    // Arrow-key navigation over the folder grid (folders then photos). Plain
    // arrows move a single selection; Shift+arrows extend a range from the
    // anchor. Mirrors the gallery's navigate(), but spans both item kinds.
    function fvNavigate(dir, extend) {
        const total = folderView.folderCount + library.filtered.count
        if (total === 0)
            return
        const cols = Math.max(1, folderView.columns)
        let base = (fvCursor >= 0 && fvCursor < total) ? fvCursor
                 : (fvAnchor >= 0 && fvAnchor < total) ? fvAnchor : 0
        let target = base
        if (selectedFolders.length > 0 || selectedIds.length > 0) {
            if (dir === "left")       target = base - 1
            else if (dir === "right") target = base + 1
            else if (dir === "up")    target = base - cols
            else if (dir === "down")  target = base + cols
        }
        target = Math.max(0, Math.min(total - 1, target))
        if (extend) {
            if (!fvItemAt(target)) return
            if (fvAnchor < 0 || fvAnchor >= total) fvAnchor = target
            fvCursor = target
            fvApplyRange(fvAnchor, fvCursor)
            folderView.ensureVisible(target)
        } else {
            win.fvSelectGridIndex(target)
        }
    }

    // Select just the item at grid index `i` (a folder or a photo), move the
    // cursor/anchor there, and scroll it into view.
    function fvSelectGridIndex(i) {
        const it = fvItemAt(i)
        if (!it)
            return
        if (it.type === "folder") { selectedFolders = [it.path]; selectedIds = [] }
        else { selectedIds = [it.id]; selectedFolders = [] }
        fvAnchor = i; fvCursor = i
        folderView.ensureVisible(i)
    }

    // Grid index of the folder entry with this path, or -1.
    function fvFolderIndexOf(path) {
        for (let i = 0; i < folderView.folderCount; ++i) {
            const e = folderView.entries[i]
            if (e && e.path === path)
                return i
        }
        return -1
    }

    // --- Album-view selection (mirrors the folder-view fv* helpers) -----------
    // The album grid indexes album tiles first, then the current album's photos.
    // Map a grid index to its item, or null for an empty row.
    function avItemAt(gridIndex) {
        const ac = albumView.albumCount
        if (gridIndex < ac) {
            const e = win.albumEntries[gridIndex]
            return e ? { type: "album", id: e.id } : null
        }
        const id = library.filtered.idAt(gridIndex - ac)
        return id >= 0 ? { type: "photo", id: id } : null
    }

    // Select the contiguous grid range [a, b] into selectedAlbums/selectedIds.
    function avApplyRange(a, b) {
        const lo = Math.min(a, b), hi = Math.max(a, b)
        const albums = [], ids = []
        for (let i = lo; i <= hi; ++i) {
            const it = avItemAt(i)
            if (!it) continue
            if (it.type === "album") albums.push(it.id)
            else ids.push(it.id)
        }
        selectedAlbums = albums
        selectedIds = ids
    }

    // Click on an album tile or photo cell: plain = replace, Ctrl = toggle, Shift
    // = range from the anchor. (Double-click enters an album; see avDoubleClick.)
    function avClick(gridIndex, modifiers) {
        const it = avItemAt(gridIndex)
        if (!it)
            return
        if ((modifiers & Qt.ShiftModifier) && avAnchor >= 0) {
            avCursor = gridIndex
            avApplyRange(avAnchor, avCursor)
        } else if (modifiers & Qt.ControlModifier) {
            if (it.type === "album") {
                const arr = selectedAlbums.slice()
                const p = arr.indexOf(it.id)
                if (p === -1) arr.push(it.id); else arr.splice(p, 1)
                selectedAlbums = arr
            } else {
                const arr = selectedIds.slice()
                const p = arr.indexOf(it.id)
                if (p === -1) arr.push(it.id); else arr.splice(p, 1)
                selectedIds = arr
            }
            avAnchor = gridIndex; avCursor = gridIndex
        } else {
            if (it.type === "album") { selectedAlbums = [it.id]; selectedIds = [] }
            else { selectedIds = [it.id]; selectedAlbums = [] }
            avAnchor = gridIndex; avCursor = gridIndex
        }
        albumView.focusView()
    }

    // Double-click: open an album, or view a photo.
    function avDoubleClick(gridIndex) {
        const ac = albumView.albumCount
        if (gridIndex < ac) {
            const e = win.albumEntries[gridIndex]
            if (e)
                win.enterAlbum(e.id)
        } else {
            const id = library.filtered.idAt(gridIndex - ac)
            if (id >= 0) win.openViewer(id)
        }
    }

    // Open the album-tile context menu, first normalizing the album selection the
    // way openPhotoMenu does for photos: right-clicking a tile outside the current
    // multi-selection selects just it, so the menu acts on what you clicked.
    function openAlbumMenu(gridIndex) {
        const entry = win.albumEntries[gridIndex]
        if (!entry)
            return
        if (win.selectedAlbums.length <= 1 || win.selectedAlbums.indexOf(entry.id) === -1) {
            win.selectedAlbums = [entry.id]
            win.selectedIds = []
        }
        // Flags for the menu: how many of the selection can be deleted (Favorites
        // is permanent), and whether a lone smart album is selected (editable).
        const favId = library.favoriteAlbumId()
        let deletable = 0
        for (const id of win.selectedAlbums)
            if (id !== favId)
                ++deletable
        albumMenu.selCount = win.selectedAlbums.length
        albumMenu.singleId = win.selectedAlbums.length === 1 ? win.selectedAlbums[0] : -1
        albumMenu.singleSmart = albumMenu.singleId >= 0 && library.isSmartAlbum(albumMenu.singleId)
        albumMenu.deletableCount = deletable
        albumMenu.popup()
    }

    // Delete every selected album (skipping Favorites): smart albums drop their
    // saved query, regular albums drop their hidden tag + memberships.
    function deleteSelectedAlbums() {
        const favId = library.favoriteAlbumId()
        const ids = win.selectedAlbums.slice()
        for (const id of ids) {
            if (id === favId)
                continue
            if (library.isSmartAlbum(id))
                library.deleteSmartAlbum(id)
            else
                library.deleteAlbum(id)
        }
        win.selectedAlbums = []
    }

    function avRightClick(gridIndex) {
        const ac = albumView.albumCount
        if (gridIndex < ac) {
            win.openAlbumMenu(gridIndex)
            return
        }
        const row = gridIndex - ac
        const id = library.filtered.idAt(row)
        if (id < 0)
            return
        const ph = library.filtered.photoAt(row)
        win.openPhotoMenu(row, id, ph ? ph.fileName : "", ph ? ph.isVideo === true : false)
    }

    // Ctrl+A in the album grid selects every album and photo shown.
    function avSelectAll() {
        const total = albumView.albumCount + library.filtered.count
        if (total === 0) return
        avApplyRange(0, total - 1)
        avAnchor = 0; avCursor = total - 1
    }

    // Arrow-key navigation over the album grid (tiles then photos). Mirrors
    // fvNavigate: plain arrows move a single selection, Shift+arrows extend.
    function avNavigate(dir, extend) {
        const total = albumView.albumCount + library.filtered.count
        if (total === 0)
            return
        const cols = Math.max(1, albumView.columns)
        let base = (avCursor >= 0 && avCursor < total) ? avCursor
                 : (avAnchor >= 0 && avAnchor < total) ? avAnchor : 0
        let target = base
        if (selectedAlbums.length > 0 || selectedIds.length > 0) {
            if (dir === "left")       target = base - 1
            else if (dir === "right") target = base + 1
            else if (dir === "up")    target = base - cols
            else if (dir === "down")  target = base + cols
        }
        target = Math.max(0, Math.min(total - 1, target))
        if (extend) {
            if (!avItemAt(target)) return
            if (avAnchor < 0 || avAnchor >= total) avAnchor = target
            avCursor = target
            avApplyRange(avAnchor, avCursor)
            albumView.ensureVisible(target)
        } else {
            win.avSelectGridIndex(target)
        }
    }

    // Select just the item at grid index `i` (an album or a photo), move the
    // cursor/anchor there, and scroll it into view.
    function avSelectGridIndex(i) {
        const it = avItemAt(i)
        if (!it)
            return
        if (it.type === "album") { selectedAlbums = [it.id]; selectedIds = [] }
        else { selectedIds = [it.id]; selectedAlbums = [] }
        avAnchor = i; avCursor = i
        albumView.ensureVisible(i)
    }

    // Grid index of the album tile with this id, or -1.
    function avAlbumIndexOf(id) {
        for (let i = 0; i < albumView.albumCount; ++i) {
            const e = win.albumEntries[i]
            if (e && e.id === id)
                return i
        }
        return -1
    }

    // Build the slideshow set for album view: the contents of every selected album
    // plus every selected photo when more than one item is selected; otherwise
    // every album shown. Inside an open album the grid is just photos, so the
    // normal grid slideshow (over library.filtered) is used instead — see
    // slideshowFromFocus.
    function startAlbumSlideshow(play) {
        let albumIds = []
        let photoIds = []
        const selectedCount = win.selectedAlbums.length + win.selectedIds.length
        if (selectedCount > 1 || win.selectedAlbums.length === 1) {
            albumIds = win.selectedAlbums.slice()
            photoIds = win.selectedIds.slice()
        } else {
            for (let i = 0; i < win.albumEntries.length; ++i)
                albumIds.push(win.albumEntries[i].id)
        }
        const srcs = library.albumSlideshowSources(albumIds, photoIds)
        win.playSlideshow(srcs, "", play, false)
    }

    // Descend into a folder, landing with its first item selected and the grid
    // focused so arrow keys work immediately.
    function fvEnterFolder(path) {
        win.currentFolder = path        // onCurrentFolderChanged clears selection + refreshes entries
        win.fvSelectGridIndex(0)
        win.focusGalleryView()
    }

    // Climb one level, landing with the folder just left selected and the grid
    // focused. No-op at the root.
    function fvGoUp() {
        if (win.currentFolder === "")
            return
        const from = win.currentFolder
        win.currentFolder = library.upFolder(from)
        const idx = win.fvFolderIndexOf(from)
        win.fvSelectGridIndex(idx >= 0 ? idx : 0)
        win.focusGalleryView()
    }

    // Commit the selection cursor to a proxy row. Plain move replaces the
    // selection; extend (Shift) grows a contiguous range from the anchor. View-
    // agnostic: the grid and the timeline both drive selection through this, each
    // handling its own scrolling. Returns true when the move was applied.
    function moveCursorTo(target, extend) {
        const count = library.filtered.count
        if (count === 0)
            return false
        target = Math.max(0, Math.min(count - 1, target))
        if (extend) {
            if (anchorIndex < 0 || anchorIndex >= count)
                anchorIndex = target
            cursorIndex = target
            selectRange(anchorIndex, cursorIndex)
        } else {
            const id = library.filtered.idAt(target)
            if (id < 0)
                return false
            selectedIds = [id]
            anchorIndex = target
            cursorIndex = target
        }
        return true
    }

    // Arrow-key navigation for the grid. Plain arrows move a single selection;
    // Shift+arrows extend a contiguous selection from the anchor to a moving
    // cursor. (The timeline has its own month-aware navigation; both commit
    // through moveCursorTo.)
    function navigate(dir, extend) {
        const count = library.filtered.count
        if (count === 0)
            return
        const cols = Math.max(1, Math.floor(grid.width / grid.cellWidth))
        let base = (cursorIndex >= 0 && cursorIndex < count) ? cursorIndex
                 : (anchorIndex >= 0 && anchorIndex < count) ? anchorIndex : 0

        let target = base
        if (selectedIds.length > 0) {
            if (dir === "left")       target = base - 1
            else if (dir === "right") target = base + 1
            else if (dir === "up")    target = base - cols
            else if (dir === "down")  target = base + cols
        }
        target = Math.max(0, Math.min(count - 1, target))

        if (moveCursorTo(target, extend))
            grid.positionViewAtIndex(target, GridView.Contain)
    }

    // Start a slideshow at the currently focused photo. play=false opens paused.
    function slideshowFromFocus(play) {
        if (win.viewMode === "folder") {
            win.startFolderSlideshow(-1, play)
            return
        }
        // Album list level: play the selected album tiles (or all albums). Inside
        // an open album the grid is photos, so fall through to the grid path over
        // library.filtered (restricted to that album).
        if (win.viewMode === "albums" && win.currentAlbum <= 0) {
            win.startAlbumSlideshow(play)
            return
        }
        startSlideshow(win.focusedPhotoId(), play)
    }

    // Open the single-item viewer (fit/pan/zoom, left/right nav) over the same set
    // a slideshow would use — the selection when several are selected, otherwise
    // the whole view — in grid order (unshuffled), positioned at startId. This is
    // the Enter / double-click "view" action; the viewer offers its own slideshow.
    function openViewer(startId) {
        let srcs = []
        let startSrc = ""
        if (win.viewMode === "folder") {
            let folderPaths = []
            let photoIds = []
            const selectedCount = win.selectedFolders.length + win.selectedIds.length
            if (selectedCount > 1) {
                folderPaths = win.selectedFolders.slice()
                photoIds = win.selectedIds.slice()
            } else {
                for (let i = 0; i < folderView.entries.length; ++i) {
                    const e = folderView.entries[i]
                    if (e && e.type === "folder")
                        folderPaths.push(e.path)
                }
                for (let r = 0; r < library.filtered.count; ++r)
                    photoIds.push(library.filtered.idAt(r))
            }
            srcs = library.folderSlideshowSources(folderPaths, photoIds)
            if (startId >= 0) {
                for (let r = 0; r < library.filtered.count; ++r) {
                    if (library.filtered.idAt(r) === startId) {
                        startSrc = "" + library.filtered.sourceAt(r)
                        break
                    }
                }
            }
        } else {
            const selectedOnly = selectedIds.length > 1
            const n = library.filtered.count
            for (let r = 0; r < n; ++r) {
                const id = library.filtered.idAt(r)
                if (selectedOnly && selectedIds.indexOf(id) === -1)
                    continue
                const s = "" + library.filtered.sourceAt(r)
                if (id === startId)
                    startSrc = s
                srcs.push(s)
            }
        }
        if (srcs.length === 0)
            return
        const v = win.ensurePhotoViewer()
        v.sources = srcs
        v.openAt(Math.max(0, srcs.indexOf(startSrc)))
    }

    // Enter in the grid/timeline: view the focused photo. (Folder view routes its
    // own Enter — a selected folder is entered, a photo opens here.)
    function openViewerFromFocus() {
        if (win.viewMode === "folder") {
            // Open at the focused photo when a single one is selected, else the set.
            win.openViewer(win.selectedIds.length === 1 ? win.selectedIds[0] : -1)
            return
        }
        win.openViewer(win.focusedPhotoId())
    }

    // The photo the keyboard focus rests on, as a library id, or -1 when none.
    // The grid and timeline track it as anchorIndex (a library.filtered row); the
    // Albums view keeps its own avAnchor, a grid index that counts the album tiles
    // ahead of the photos, so it is translated here rather than mirrored.
    function focusedPhotoId() {
        if (win.viewMode === "albums") {
            const row = avAnchor - albumView.albumCount
            if (row >= 0 && row < library.filtered.count)
                return library.filtered.idAt(row)
            return selectedIds.length === 1 ? selectedIds[0] : -1
        }
        return (anchorIndex >= 0 && anchorIndex < library.filtered.count)
               ? library.filtered.idAt(anchorIndex) : -1
    }

    // Build the slideshow set for the grid/timeline: the selection when more than
    // one is selected, otherwise the whole filtered set — in grid order, starting
    // at startId. Delegates the shuffle/start handling to playSlideshow.
    function startSlideshow(startId, play, forceStart) {
        const selectedOnly = selectedIds.length > 1
        const srcs = []
        let startSrc = ""
        const n = library.filtered.count
        for (let r = 0; r < n; ++r) {
            const id = library.filtered.idAt(r)
            if (selectedOnly && selectedIds.indexOf(id) === -1)
                continue
            const s = "" + library.filtered.sourceAt(r)
            if (id === startId)
                startSrc = s
            srcs.push(s)
        }
        playSlideshow(srcs, startSrc, play, forceStart)
    }

    // Build the slideshow set for the folder view: the contents of every selected
    // folder (recursively) plus every selected photo when more than one item is
    // selected; otherwise everything in the current folder (all subfolders'
    // contents plus the loose photos) — the folder-view "whole set". startId, when
    // >= 0, is a loose photo to open on (double-clicked).
    function startFolderSlideshow(startId, play) {
        let folderPaths = []
        let photoIds = []
        const selectedCount = win.selectedFolders.length + win.selectedIds.length
        if (selectedCount > 1) {
            folderPaths = win.selectedFolders.slice()
            photoIds = win.selectedIds.slice()
        } else {
            // All siblings: every folder shown here plus every loose photo.
            for (let i = 0; i < folderView.entries.length; ++i) {
                const e = folderView.entries[i]
                if (e && e.type === "folder")
                    folderPaths.push(e.path)
            }
            for (let r = 0; r < library.filtered.count; ++r)
                photoIds.push(library.filtered.idAt(r))
        }
        const srcs = library.folderSlideshowSources(folderPaths, photoIds)
        // Open on the double-clicked loose photo when there is one.
        let startSrc = ""
        if (startId >= 0) {
            for (let r = 0; r < library.filtered.count; ++r) {
                if (library.filtered.idAt(r) === startId) {
                    startSrc = "" + library.filtered.sourceAt(r)
                    break
                }
            }
        }
        playSlideshow(srcs, startSrc, play, false)
    }

    // Shared slideshow runner: given the source list and an optional source to
    // open on, apply the shuffle / folder-shuffle / random-start settings and
    // start the show. play=false opens paused; forceStart honors startSrc even
    // when playing (Enter / double-click / "Play from here").
    function playSlideshow(srcs, startSrc, play, forceStart) {
        if (!srcs || srcs.length === 0)
            return

        // Open on a specific photo (and ignore random start) for paused opens and
        // "Play from here"; Play/Space otherwise let random start win.
        const honorStart = (startSrc !== "") && (!play || forceStart === true)
        let startPos = 0
        if (startSrc !== "") {
            const p = srcs.indexOf(startSrc)
            if (p >= 0)
                startPos = p
        }

        slideshowBase = srcs.slice()
        slideshowShuffleActive = appSettings.shuffle
        slideshowFolderShuffleActive = appSettings.shuffleFolders

        const randomize = appSettings.randomStart && !honorStart
        const pin = (startSrc !== "") && !randomize

        if (slideshowFolderShuffleActive) {
            // Group by folder and visit the folders in random order; image shuffle
            // (if on) reorders photos within each folder. A honored start photo
            // opens the show from its folder.
            const pinnedSrc = (pin && startSrc !== "") ? startSrc : ""
            srcs.splice(0, srcs.length)
            const ordered = orderByFolderShuffle(slideshowBase, slideshowShuffleActive, pinnedSrc)
            for (let i = 0; i < ordered.length; ++i) srcs.push(ordered[i])
            startPos = 0
        } else if (slideshowShuffleActive) {
            // Pin the chosen start photo first and shuffle the rest — unless
            // random start applies, in which case shuffle everything so the
            // slideshow opens on a random photo.
            if (pin && startPos > 0) {
                const s = srcs[0]; srcs[0] = srcs[startPos]; srcs[startPos] = s
            }
            shuffleTail(srcs, pin ? 0 : -1)
            startPos = 0
        } else if (randomize) {
            // Random start applies to Play/Space (and whenever there's no specific
            // photo to honor) — within the selection if several are selected,
            // otherwise the whole set. Enter/double-click keep their photo.
            startPos = Math.floor(Math.random() * srcs.length)
        }

        const s = win.ensureSlideshow()
        s.sources = srcs
        s.startAt(startPos, play)
    }

    // Toggle image shuffle while the slideshow is running: reorder the upcoming
    // photos but keep the current one on screen.
    function toggleSlideshowShuffle() {
        slideshowShuffleActive = !slideshowShuffleActive
        if (slideshowBase.length === 0)
            return

        // Only reachable while a slideshow is running, so it is already created.
        const s = win.slideshow
        if (!s)
            return
        const cur = s.currentSource

        if (slideshowFolderShuffleActive) {
            // Keep the folders in their current order (don't re-scramble them on an
            // image-shuffle toggle); only the within-folder order changes. The
            // current photo stays on screen at its new position.
            const order = orderByFolderShuffle(slideshowBase, slideshowShuffleActive,
                                                "", folderSequence(s.sources))
            s.setSources(order, Math.max(0, order.indexOf(cur)))
            return
        }

        const list = slideshowBase.slice()
        if (slideshowShuffleActive) {
            const idx = list.indexOf(cur)
            if (idx > 0) {
                list.splice(idx, 1)
                list.unshift(cur)
            }
            shuffleTail(list, 0) // keep the current photo at the front
            s.setSources(list, 0)
        } else {
            const pos = Math.max(0, list.indexOf(cur))
            s.setSources(list, pos)
        }
    }

    // --- Triage -----------------------------------------------------------------

    // The vertical scroll position of whichever gallery view is showing, and its
    // inverse. Used to hand the gallery back exactly where triage found it.
    function galleryScrollY() {
        if (win.viewMode === "timeline") return timelineView.scrollY()
        if (win.viewMode === "folder") return folderView.scrollY()
        if (win.viewMode === "albums") return albumView.scrollY()
        return grid.contentY
    }
    function setGalleryScrollY(y) {
        if (win.viewMode === "timeline") timelineView.setScrollY(y)
        else if (win.viewMode === "folder") folderView.setScrollY(y)
        else if (win.viewMode === "albums") albumView.setScrollY(y)
        else grid.contentY = y
    }
    // Set it now and once more after the views have relaid out (the timeline
    // rebuilds its rows when shown, and a model reset snaps a grid to the top) —
    // the same two-step the other scroll guards use.
    function restoreGalleryScroll(y) {
        win.setGalleryScrollY(y)
        Qt.callLater(function () { win.setGalleryScrollY(y) })
    }

    // What the current view is scoped to, for the triage header's description.
    function triageScopeLabel() {
        const search = library.filtered.searchText
        if (search.length > 0)
            return qsTr("“%1”").arg(search)
        if (win.viewMode === "folder" && win.currentFolder !== "") {
            const slash = win.currentFolder.lastIndexOf('/')
            return win.currentFolder.substring(slash + 1) || win.currentFolder
        }
        if (win.viewMode === "albums" && win.currentAlbum > 0)
            return win.currentAlbumName
        return win.viewLabel(win.viewMode)
    }

    // Start triage over the current view. One rule for every entry point (the
    // Manage menu and the context-menu item), applied by TriageSession.buildQueue:
    // two or more selected → the selected photos; otherwise → every photo in the
    // view. Always in the view's current sort order. With exactly one selected,
    // the whole view is triaged but it opens on that photo (earlier ones are a
    // Ctrl+← away).
    function enterTriage() {
        if (win.triageActive)
            return
        const ids = triage.buildQueue(library.filtered, win.selectedIds)
        if (ids.length === 0) {
            win.toast(qsTr("Nothing to triage"))
            return
        }
        const scope = win.triageScopeLabel()
        const desc = win.selectedIds.length >= 2 ? qsTr("%n selected photo(s)", "", ids.length)
                                                 : qsTr("all in %1").arg(scope)
        // One photo selected → start on it (its position in the view); otherwise
        // start at the top.
        let startIndex = 0
        if (win.selectedIds.length === 1) {
            const k = ids.indexOf(win.selectedIds[0])
            if (k >= 0)
                startIndex = k
        }
        // Everything to put back on exit, kept with the session.
        triage.begin(ids, desc, {
            selectedIds: win.selectedIds.slice(),
            anchorIndex: win.anchorIndex,
            cursorIndex: win.cursorIndex,
            scrollY: win.galleryScrollY(),
        }, startIndex)
        // The regions have swapped (triage.active); focus the field once they've
        // settled so typing works immediately.
        Qt.callLater(function () { triageSidebar.focusTagInput() })
    }

    // Leave triage, restoring the gallery's selection and scroll position from
    // when it was entered (minus any photo trashed meanwhile).
    function exitTriage() {
        if (!win.triageActive)
            return
        // Snapshot the saved gallery state into plain values *before* end(): the
        // galleryState property reads the session's live map, so its contents go
        // empty the moment end() clears it. (slice() copies the id array out.)
        const st = triage.galleryState
        const savedIds = (st.selectedIds || []).slice()
        const savedAnchor = st.anchorIndex
        const savedCursor = st.cursorIndex
        const savedScroll = st.scrollY || 0
        triage.end() // the regions swap back
        // Deferred so the gallery's filter proxy has re-settled after the swap
        // before containsId() is consulted.
        Qt.callLater(function () {
            const ids = savedIds.filter(function (id) { return library.filtered.containsId(id) })
            win.selectedIds = ids
            win.anchorIndex = ids.length > 0 ? savedAnchor : -1
            win.cursorIndex = ids.length > 0 ? savedCursor : -1
            win.restoreGalleryScroll(savedScroll)
            win.focusGalleryView()
        })
    }

    // Enter on an empty field: advance; once the queue is exhausted, leave.
    function triageNext() {
        if (triage.finished)
            win.exitTriage()
        else
            triage.next()
    }

    // Each triage action is one undo step, pushed as an opaque map the matching
    // branch of triageUndo knows how to reverse. Advancing is not a step (Ctrl+←
    // is its inverse).
    function triageApply(name) {
        const id = triage.currentId
        if (id < 0 || !name || name.trim().length === 0)
            return
        // Same entry point as the detail panel, plus a record of exactly which
        // links (the tag and any implied tags that weren't already there) it
        // inserted, so the undo removes only those.
        const rec = library.addTagRecorded(id, name)
        if (!rec || rec.tagId === undefined)
            return
        triage.recordTag(rec.tagName) // canonical name — an alias resolves to its tag
        if (rec.changed)
            triage.pushUndo({ kind: "apply", photoId: id, tagName: rec.tagName, record: rec })
    }
    function triageRemoveTag(tagId, tagName) {
        const id = triage.currentId
        if (id < 0 || tagId < 0)
            return
        library.removeTag(id, tagId)
        triage.pushUndo({ kind: "remove", photoId: id, tagId: tagId, tagName: tagName })
    }
    function triageToggleFavorite() {
        const id = triage.currentId
        if (id < 0)
            return
        const on = !library.isFavorite(id)
        library.toggleFavorite(id)
        triage.pushUndo({ kind: "favorite", photoId: id, on: on })
    }
    // Trash asks once per session, then just does it.
    function triageTrash() {
        if (triage.currentId < 0)
            return
        if (!triage.trashConfirmed) {
            triageTrashConfirm.open()
            return
        }
        win.triageDoTrash()
    }
    function triageDoTrash() {
        const id = triage.currentId
        if (id < 0)
            return
        const rec = library.trashPhoto(id)
        if (!rec || rec.ok !== true) {
            win.toast(qsTr("Couldn't move the file to the Trash"))
            return
        }
        triage.removeCurrent() // gone from the session; what followed is current
        triage.pushUndo({ kind: "trash", record: rec, fileName: rec.fileName })
    }
    function triageUndo() {
        const step = triage.popUndo()
        if (!step || step.kind === undefined)
            return
        switch (step.kind) {
        case "apply":
            library.revertTagApply(step.record)
            win.toast(qsTr("Removed “%1”").arg(step.tagName))
            break
        case "remove":
            library.relinkTag(step.photoId, step.tagId)
            win.toast(qsTr("Restored “%1”").arg(step.tagName))
            break
        case "favorite":
            library.setFavorite([step.photoId], !step.on)
            win.toast(step.on ? qsTr("Removed from Favorites") : qsTr("Added back to Favorites"))
            break
        case "trash": {
            // Back out of the Trash and into the library under a new id, which
            // takes the current photo's place so it can be looked at again.
            const newId = library.restoreTrashedPhoto(step.record)
            if (newId < 0) {
                win.toast(qsTr("Couldn't restore “%1” from the Trash").arg(step.fileName))
                break
            }
            triage.insertCurrent(newId)
            win.toast(qsTr("Restored “%1” from the Trash").arg(step.fileName))
            break
        }
        }
    }

    Library {
        id: library
    }

    Settings {
        id: appSettings
        category: "slideshow"
        property int intervalMs: 4000
        property bool shuffle: false
        // Visit enabled folders in random order (photos within a folder stay
        // together); independent of the per-photo `shuffle` above.
        property bool shuffleFolders: false
        property bool fade: true
        property bool randomStart: false
        property bool loop: false
    }

    Settings {
        id: gallerySettings
        category: "gallery"
        // Index into win.thumbSizes; 2 == "md", the original thumbnail size.
        property int thumbIndex: 2
        // true: crop thumbnails to a square (original behavior). false: fit the
        // whole image, letterboxed to its true aspect ratio.
        property bool cropThumbs: true
        // true: group photos by containing folder before sorting by file name.
        // false (original): sort by file name across all folders.
        property bool folderFirst: false
        // How the flat / folder / album grids order photos (PhotoFilterModel.SortMode:
        // 0 name, 1 date, 2 tag count) and the direction. The timeline always sorts
        // by date, newest first.
        property int sortMode: PhotoFilterModel.SortByName
        property bool sortAscending: true
        // Central view mode: "ungrouped" (the flat grid), "timeline" (grouped by
        // capture month), or "folder" (navigable library folders). Timeline is the
        // first-launch default; a user's later choice is saved and restored.
        property string viewMode: "timeline"
        // When true, tag/album/favorite changes are written back to XMP sidecars
        // automatically. Off by default; on-demand export is always available.
        property bool writeSidecars: false
        // How long to keep a removed file's tags, in days (0 = forever).
        property int tagRetentionDays: 0
        // Show two sample photos beside a highlighted tag suggestion. Off by
        // default: it adds a lookup per highlight and widens the panel.
        property bool tagPopoverThumbs: false
    }

    // Keep the gallery sort order in step with the saved setting (also applies it
    // once the models exist at startup).
    Binding {
        target: library.filtered
        property: "folderFirst"
        value: gallerySettings.folderFirst
    }

    // Mirror the auto-write setting into the library so edits trigger a sidecar
    // flush (debounced) when it's on.
    Binding {
        target: library
        property: "autoWriteSidecars"
        value: gallerySettings.writeSidecars
    }

    // Apply the tag-retention policy to the library (used at the end of a rescan).
    Binding {
        target: library
        property: "tagRetentionDays"
        value: gallerySettings.tagRetentionDays
    }

    // Report the result of an on-demand "Export tags" (the debounced auto-write
    // path runs silently and emits nothing).
    Connections {
        target: library
        function onSidecarsExported(written, failed) {
            win.toast(failed > 0
                      ? qsTr("Exported %1, %2 failed").arg(written).arg(failed)
                      : qsTr("Exported tags to %n sidecar(s)", "", written))
        }
    }

    // Restore the saved view mode at startup, then persist any later change.
    Component.onCompleted: { win.viewMode = gallerySettings.viewMode; win.applyViewFilter() }
    Binding {
        target: gallerySettings
        property: "viewMode"
        value: win.viewMode
    }

    // Drive the filter model's mode from the current view in one batched call, so
    // a switch re-filters and re-sorts just once. Setting these one at a time made
    // the proxy re-sort per property — e.g. a wasted full name-sort when opening
    // the timeline, right before the date-sort redid it. timeline sorts by capture
    // date; folder view restricts to one directory level (currentFolder); only the
    // ungrouped (flat) view collapses duplicate files.
    function applyViewFilter() {
        const albums = win.viewMode === "albums"
        // Inside an album, the filter gates on its membership query (resolved by
        // the library from the id: a regular album's tag, or a smart album's OQL
        // tree). At the list level (currentAlbum <= 0) there is no album.
        // Timeline is inherently chronological (newest first); the other views use
        // the chosen sort mode and direction.
        const timeline = win.viewMode === "timeline"
        const sortMode = timeline ? PhotoFilterModel.SortByDate : gallerySettings.sortMode
        const ascending = timeline ? false : gallerySettings.sortAscending
        library.filtered.applyView(win.viewMode === "ungrouped",     // dedupe
                                   sortMode,                          // name / date / tag count
                                   ascending,                         // sort direction
                                   win.viewMode === "folder",         // folderMode
                                   win.currentFolder,                 // folderPath
                                   albums,                            // albumMode
                                   albums ? win.currentAlbum : 0)     // album id (0 = list level)
        // Scope the filter sidebar's tag chips to the current folder subtree while
        // browsing folders; the whole library otherwise (and at the folder root).
        library.setTagFolderScope(win.viewMode === "folder" ? win.currentFolder : "")
        // And to the open album's members while inside one; none at the album
        // list and in the other views.
        library.setTagAlbumScope(albums && win.currentAlbum > 0 ? win.currentAlbum : 0)
    }

    // The natural direction for a sort mode: names read A→Z (ascending); dates and
    // tag counts read high-to-low (newest / most-tagged first).
    function sortDefaultAscending(mode) {
        return mode === PhotoFilterModel.SortByName
    }
    // Pick a sort mode, resetting the direction to that mode's natural default, and
    // re-sort the grid.
    function setSortMode(mode) {
        gallerySettings.sortMode = mode
        gallerySettings.sortAscending = win.sortDefaultAscending(mode)
        win.applyViewFilter()
    }
    // Flip the current sort direction and re-sort.
    function toggleSortDirection() {
        gallerySettings.sortAscending = !gallerySettings.sortAscending
        win.applyViewFilter()
    }

    // The modal dialogs are lazy-loaded: their (sizable) content is only built
    // the first time each is opened, instead of instantiating and laying out at
    // startup where it dominated launch time. openX() activates the Loader (a
    // synchronous Loader instantiates immediately) and opens the dialog; the
    // built instance is kept for subsequent opens.
    Loader {
        id: settingsLoader
        // Fill the window so the dialog's `anchors.centerIn: parent` still centers
        // on the window (the Loader is this dialog's parent). Empty while inactive.
        anchors.fill: parent
        active: false
        // The startup re-apply that beats the gtk3 platform palette (see main.cpp)
        // runs once on the main window's first frame; a dialog built lazily after
        // that misses it and inherits the stale light palette. Re-apply on load.
        onLoaded: omarchyTheme.reapplyForced()
        // The dialog's bindings run inside its inline component, where a bare
        // name resolves to the dialog's own property before this document's ids
        // (Qt 6.12.1; 6.12.0 found the id). `library: library` there reads the
        // dialog's still-unset `library`, not the Library object, and the dialog
        // comes up empty. So the ids are handed over through properties of the
        // Loader, whose own bindings run in this document's scope.
        readonly property var libraryRef: library
        readonly property var gallerySettingsRef: gallerySettings
        readonly property var appSettingsRef: appSettings
        sourceComponent: SettingsDialog {
            library: settingsLoader.libraryRef
            accent: win.accent
            gallerySettings: settingsLoader.gallerySettingsRef
            appSettings: settingsLoader.appSettingsRef
        }
    }
    // tab: 0 = Library, 1 = Slideshow.
    function openSettings(tab) {
        settingsLoader.active = true
        settingsLoader.item.initialTab = tab
        settingsLoader.item.open()
    }

    // Folder picker for the header's Import button (the Library dialog has its
    // own, so this one lets you import without opening that dialog first).
    FolderDialog {
        id: importDialog
        title: qsTr("Choose a folder to add")
        currentFolder: StandardPaths.writableLocation(StandardPaths.HomeLocation)
        onAccepted: library.importDirectory(selectedFolder)
    }

    Loader {
        id: tagManagerLoader
        anchors.fill: parent
        active: false
        onLoaded: omarchyTheme.reapplyForced() // see settingsLoader
        readonly property var libraryRef: library // see settingsLoader
        sourceComponent: TagManager {
            library: tagManagerLoader.libraryRef
            accent: win.accent
            tagSampleFn: win.tagSampleFn
            // Renaming or deleting a tag refreshes the photo model, which would
            // drop the gallery's scroll; keep it in place across the mutation.
            galleryScrollGuard: win.withPreservedGalleryScroll
            // Opened from triage's "Manage Tags": hand the keyboard back to the
            // add-tag field once this modal dialog closes.
            onClosed: if (win.triageActive) Qt.callLater(function () { triageSidebar.focusTagInput() })
        }
    }
    function openTagManager() {
        tagManagerLoader.active = true
        tagManagerLoader.item.open()
    }

    // When the active photo set changes (folder enabled/disabled/removed, rescan,
    // orphan cleanup), drop selected photos that are no longer shown.
    Connections {
        target: library
        function onFoldersChanged() {
            win.pruneSelection()
            // The folder set or active photos changed; rebuild the folder-view
            // navigation (handles a now-removed currentFolder too — its photos and
            // subfolder tiles simply vanish, and Up still walks back by string).
            win.refreshFolderEntries()
            win.refreshAlbumEntries()
            // A single image delete/remove keeps its scroll position; only broader
            // changes (folders added/removed, rescan, orphan cleanup) re-anchor.
            // Triage trashes photos while the gallery is hidden; its scroll is
            // restored on exit, so leave it alone meanwhile.
            if (!win.preservingGalleryScroll && !win.triageActive)
                win.scrollGalleryToTop()
        }
        // Album membership/counts changed: rebuild the album tiles (only does work
        // while the album list is showing; refreshAlbumEntries is a cheap no-op
        // otherwise).
        function onAlbumsChanged() { win.refreshAlbumEntries() }
    }

    // When the tag/search filter changes, drop selected photos the new filter
    // hides. The filter setters invalidate the proxy before emitting these, so
    // containsId() already reflects the new result set here.
    Connections {
        target: library.filtered
        // The tag selection / match mode also decides which folders are shown in
        // folder view (only those holding the filtered photos), so rebuild the
        // tiles when either changes.
        function onSelectedTagIdsChanged() { win.pruneSelection(); win.refreshFolderEntries(); win.refreshAlbumEntries() }
        function onMatchAllChanged() { win.pruneSelection(); win.refreshFolderEntries(); win.refreshAlbumEntries() }
        // Search toggles folder/album views between navigation (tiles) and flat results.
        function onSearchTextChanged() { win.pruneSelection(); win.refreshFolderEntries(); win.refreshAlbumEntries() }
    }
    Connections {
        target: library
        // An applied advanced query narrows the folder and album tiles too.
        function onAdvancedQueryChanged() { win.pruneSelection(); win.refreshFolderEntries(); win.refreshAlbumEntries() }
    }

    // Changing the tag filter re-anchors the gallery to the top of the results.
    Connections {
        target: library.tags
        function onSelectionChanged() { win.scrollGalleryToTop() }
    }

    // Push the sidebar's tag selection and match mode into the gallery filter model.
    Binding {
        target: library.filtered
        property: "selectedTagIds"
        value: library.tags.selectedTagIds
    }
    Binding {
        target: library.filtered
        property: "matchAll"
        value: tagSidebar.matchAll
    }

    // Status bar: photo/selection count always, plus a progress bar for
    // non-blocking background jobs (bulk tagging). Blocking jobs use the overlay.
    // Keyed on the triage flag, the footer instead shows triage's thin progress bar.
    footer: StackLayout {
        currentIndex: win.triageActive ? 1 : 0

        ToolBar {
            id: statusBar

            // Keep the status bar slim: the ToolButton's default padding would
            // otherwise dictate a much taller bar.
            topPadding: 2
            bottomPadding: 2

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 12

                Label {
                    text: win.selectedIds.length > 0
                          ? qsTr("%1 photos · %2 selected").arg(library.filtered.count).arg(win.selectedIds.length)
                          : qsTr("%1 photos").arg(library.filtered.count)
                    color: palette.placeholderText
                }

                Item { Layout.fillWidth: true }

                Label {
                    visible: library.busy && !library.busyModal
                    text: library.statusText
                    elide: Text.ElideRight
                }
                ProgressBar {
                    visible: library.busy && !library.busyModal
                    // Compact fixed width so it reads as a status element rather than
                    // stretching across the bar.
                    Layout.preferredWidth: 100
                    indeterminate: library.progress < 0
                    from: 0; to: 1
                    value: library.progress < 0 ? 0 : library.progress
                }

                // Sort controls for the flat / folder / album grids: a mode picker and a
                // direction toggle, kept tight together (spacing 2) while the row's own
                // 12px gap separates them from the neighbors. Hidden in the timeline,
                // which is always chronological. The choice is persisted.
                RowLayout {
                    spacing: 2
                    visible: win.viewMode !== "timeline"

                    ToolButton {
                        id: sortButton
                        text: (gallerySettings.sortMode === PhotoFilterModel.SortByDate ? qsTr("Sort: Date")
                               : gallerySettings.sortMode === PhotoFilterModel.SortByTagCount ? qsTr("Sort: Tags")
                               : qsTr("Sort: Name")) + "  ▾"
                        font.pixelSize: 12
                        topPadding: 3
                        bottomPadding: 3
                        leftPadding: 10
                        rightPadding: 10
                        Layout.preferredHeight: 24
                        onClicked: sortMenu.open()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("How photos are ordered in this view")

                        Menu {
                            id: sortMenu
                            y: -height // open upward out of the status bar
                            ButtonGroup { id: sortGroup }
                            // Sync the radio state from the setting each time it opens, so
                            // nothing clobbers the checked binding on click.
                            onOpened: {
                                sortByName.checked = gallerySettings.sortMode === PhotoFilterModel.SortByName
                                sortByDateItem.checked = gallerySettings.sortMode === PhotoFilterModel.SortByDate
                                sortByTags.checked = gallerySettings.sortMode === PhotoFilterModel.SortByTagCount
                            }
                            MenuItem {
                                id: sortByName
                                text: qsTr("Name")
                                checkable: true
                                ButtonGroup.group: sortGroup
                                onTriggered: win.setSortMode(PhotoFilterModel.SortByName)
                            }
                            MenuItem {
                                id: sortByDateItem
                                text: qsTr("Date")
                                checkable: true
                                ButtonGroup.group: sortGroup
                                onTriggered: win.setSortMode(PhotoFilterModel.SortByDate)
                            }
                            MenuItem {
                                id: sortByTags
                                text: qsTr("Tag count")
                                checkable: true
                                ButtonGroup.group: sortGroup
                                onTriggered: win.setSortMode(PhotoFilterModel.SortByTagCount)
                            }
                        }
                    }

                    // Ascending / descending toggle for the sort above. The glyph points
                    // the way the values run (↑ ascending, ↓ descending); the tooltip
                    // spells out what that means for the current mode.
                    ToolButton {
                        id: sortDirButton
                        text: gallerySettings.sortAscending ? "↑" : "↓"
                        font.pixelSize: 13
                        topPadding: 3
                        bottomPadding: 3
                        leftPadding: 8
                        rightPadding: 8
                        Layout.preferredHeight: 24
                        onClicked: win.toggleSortDirection()
                        ToolTip.visible: hovered
                        ToolTip.text: {
                            const asc = gallerySettings.sortAscending
                            switch (gallerySettings.sortMode) {
                            case PhotoFilterModel.SortByDate:
                                return asc ? qsTr("Oldest first") : qsTr("Newest first")
                            case PhotoFilterModel.SortByTagCount:
                                return asc ? qsTr("Fewest tags first") : qsTr("Most tags first")
                            default:
                                return asc ? qsTr("A → Z") : qsTr("Z → A")
                            }
                        }
                    }
                }

                // Toggle thumbnails between cropped-to-square and whole-image (fit).
                ToolButton {
                    id: cropFitButton
                    readonly property string cropLabel: qsTr("◼ Crop")
                    readonly property string fitLabel: qsTr("▭  Fit")
                    text: gallerySettings.cropThumbs ? cropLabel : fitLabel
                    // Plain toggle: flip the mode on click. Not `checkable`, so it
                    // never sticks in a highlighted state — same look in both modes.
                    onClicked: gallerySettings.cropThumbs = !gallerySettings.cropThumbs
                    // Compact: trim the default padding so it doesn't inflate the bar.
                    font.pixelSize: 12
                    topPadding: 3
                    bottomPadding: 3
                    leftPadding: 10
                    rightPadding: 10
                    // Size to the wider of the two labels so the button width stays
                    // constant when the text swaps — measured by pixel width (not
                    // character count: the ◼/▭ glyphs render at different widths), so
                    // it never clips and tracks the font/theme, not a magic number.
                    TextMetrics {
                        id: cropMetrics
                        font: cropFitButton.font
                        text: cropFitButton.cropLabel
                    }
                    TextMetrics {
                        id: fitMetrics
                        font: cropFitButton.font
                        text: cropFitButton.fitLabel
                    }
                    Layout.preferredWidth: Math.ceil(Math.max(cropMetrics.advanceWidth,
                                                              fitMetrics.advanceWidth))
                                           + leftPadding + rightPadding
                    Layout.preferredHeight: 24
                    ToolTip.visible: hovered
                    ToolTip.text: gallerySettings.cropThumbs
                                  ? qsTr("Crop thumbnails to squares")
                                  : qsTr("Fit whole image in thumbnail")
                }

                // Thumbnail size control: drag to pick xs / sm / md / lg / xl. Flanked
                // by small and large glyphs so the direction reads at a glance.
                Label {
                    text: "▪"
                    color: palette.placeholderText
                    font.pixelSize: 11
                }
                Slider {
                    id: thumbSizeSlider
                    Layout.preferredWidth: 90
                    Layout.preferredHeight: 24
                    from: 0
                    to: win.thumbSizes.length - 1
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: gallerySettings.thumbIndex
                    onMoved: gallerySettings.thumbIndex = Math.round(value)

                    ToolTip.visible: hovered || pressed
                    ToolTip.text: ["Extra small", "Small", "Medium", "Large", "Extra large"][win.thumbIndex]
                }
                Label {
                    text: "◼"
                    color: palette.placeholderText
                    font.pixelSize: 16
                }
            }
        }

        // Triage: a thin bar across the footer — the share of the queue already
        // stepped past. Same height as the status bar, so the layout holds still.
        Item {
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                height: 6
                radius: 3
                color: palette.alternateBase
                Rectangle {
                    width: parent.width * triage.progress
                    height: parent.height
                    radius: 3
                    color: win.accent
                    Behavior on width { NumberAnimation { duration: 150 } }
                }
            }
        }
    }

    // Header, keyed on the triage flag: the gallery toolbar, or the triage title
    // bar ("Triage · what · N of M" + Exit).
    header: StackLayout {
        currentIndex: win.triageActive ? 1 : 0

        ToolBar {
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8

                ToolButton {
                    text: qsTr("Manage ▾")
                    onClicked: manageMenu.open()

                    Menu {
                        id: manageMenu
                        y: parent.height
                        MenuItem {
                            text: qsTr("Triage")
                            // Tag the view one photo at a time (or the selection,
                            // when two or more are selected). Also on Ctrl+T.
                            enabled: library.filtered.count > 0
                            onTriggered: win.enterTriage()
                        }
                        MenuSeparator {}
                        MenuItem {
                            text: qsTr("Settings…")
                            onTriggered: win.openSettings(0)
                        }
                        MenuItem {
                            text: qsTr("Tags…")
                            onTriggered: win.openTagManager()
                        }
                    }
                }

                ToolButton {
                    text: qsTr("Import…")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Add a folder of photos to the library")
                    onClicked: importDialog.open()
                }

                // Equal flex spacers on either side center the view-mode switch in the
                // gap between the Import button and the search box.
                Item { Layout.fillWidth: true }

                // View mode: switch the central area between the flat grid, a
                // capture-month timeline, a navigable folder tree, and albums. Exactly
                // one is active; the choice is persisted in gallerySettings. A plain
                // Row of segmented buttons when there's room; a single current-view
                // button that opens a vertical bar popup when the window is narrow.
                ButtonGroup { id: viewModeGroup; exclusive: true }
                Row {
                    id: viewModeRow
                    spacing: 0
                    visible: !win.compactViews
                    // Equal-width segments: every button takes the width of the widest
                    // label, so the bar reads as even segments regardless of text.
                    readonly property real btnW: Math.max(vbTimeline.implicitWidth, vbFolder.implicitWidth,
                                                          vbFlat.implicitWidth, vbAlbums.implicitWidth)
                    ToolButton {
                        id: vbTimeline
                        width: viewModeRow.btnW
                        text: qsTr("Timeline")
                        checkable: true
                        ButtonGroup.group: viewModeGroup
                        checked: win.viewMode === "timeline"
                        onClicked: win.viewMode = "timeline"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Grouped by the month each photo was taken")
                    }
                    ToolButton {
                        id: vbFolder
                        width: viewModeRow.btnW
                        text: qsTr("Folders")
                        checkable: true
                        ButtonGroup.group: viewModeGroup
                        checked: win.viewMode === "folder"
                        onClicked: win.viewMode = "folder"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Browse your library folders")
                    }
                    ToolButton {
                        id: vbFlat
                        width: viewModeRow.btnW
                        text: qsTr("Flat")
                        checkable: true
                        ButtonGroup.group: viewModeGroup
                        checked: win.viewMode === "ungrouped"
                        onClicked: win.viewMode = "ungrouped"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("All photos in one grid")
                    }
                    ToolButton {
                        id: vbAlbums
                        width: viewModeRow.btnW
                        text: qsTr("Albums")
                        checkable: true
                        ButtonGroup.group: viewModeGroup
                        checked: win.viewMode === "albums"
                        onClicked: win.viewMode = "albums"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Your albums and favorites")
                    }
                }

                // Narrow: the current view's name + caret, opening a vertical bar. Width
                // comes from the wide bar's widest segment (which keeps a valid implicit
                // width even while that Row is hidden) plus room for the caret — not from
                // the popup's own content, which has no size until it first opens. The
                // popup matches this width and the label is centered, so the current-view
                // label lines up with the centered dropdown labels below it.
                ToolButton {
                    id: compactViewButton
                    visible: win.compactViews
                    // Sized to the widest view label via TextMetrics — reliable
                    // regardless of layout/visibility. As a direct RowLayout child the
                    // width must come from Layout.preferredWidth (a plain `width` is
                    // overridden by the layout). The popup and its buttons share it.
                    Layout.preferredWidth: Math.max(tmViewA.width, tmViewB.width, tmViewC.width, tmViewD.width) + 48
                    onClicked: viewModePopup.open()

                    TextMetrics { id: tmViewA; font: compactViewButton.font; text: win.viewLabel("timeline") }
                    TextMetrics { id: tmViewB; font: compactViewButton.font; text: win.viewLabel("folder") }
                    TextMetrics { id: tmViewC; font: compactViewButton.font; text: win.viewLabel("ungrouped") }
                    TextMetrics { id: tmViewD; font: compactViewButton.font; text: win.viewLabel("albums") }

                    contentItem: Item {
                        implicitHeight: compactLabel.implicitHeight
                        Label {
                            id: compactLabel
                            anchors.centerIn: parent
                            text: win.viewLabel(win.viewMode)
                        }
                        Label {
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            text: "▾"
                        }
                    }

                    Popup {
                        id: viewModePopup
                        y: parent.height
                        x: 0
                        padding: 0
                        width: compactViewButton.width
                        // A vertical segmented bar: same four checkable buttons stacked,
                        // each filling the full width so the column is an even bar.
                        ButtonGroup { id: viewModePopupGroup; exclusive: true }
                        contentItem: Column {
                            spacing: 0
                            component VBtn: ToolButton {
                                required property string mode
                                width: viewModePopup.width
                                checkable: true
                                ButtonGroup.group: viewModePopupGroup
                                text: win.viewLabel(mode)
                                checked: win.viewMode === mode
                                onClicked: { win.viewMode = mode; viewModePopup.close() }
                            }
                            VBtn { mode: "timeline" }
                            VBtn { mode: "folder" }
                            VBtn { mode: "ungrouped" }
                            VBtn { mode: "albums" }
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                TextField {
                    id: gallerySearch
                    Layout.preferredWidth: 220
                    placeholderText: qsTr("Search name or tags…")
                    // Combines (AND) with the tag filter from the sidebar. Debounced so
                    // a burst of keystrokes re-filters the (possibly huge) model once,
                    // after a short pause, rather than on every key — keeping typing
                    // responsive on a large library.
                    onTextChanged: searchDebounce.restart()
                    Timer {
                        id: searchDebounce
                        interval: 180
                        onTriggered: {
                            library.filtered.searchText = gallerySearch.text
                            win.scrollGalleryToTop()
                        }
                    }
                    Keys.onEscapePressed: text = ""
                    // Tab cycle: main search → add-a-tag (wrap); Shift+Tab → gallery.
                    Keys.onTabPressed: (event) => { win.tabStepTo(0, true); event.accepted = true }
                    Keys.onBacktabPressed: (event) => { win.tabStepTo(2, false); event.accepted = true }
                    ClearButton { field: gallerySearch }
                }

                ToolButton {
                    // In folder/album view the selection may include tiles as well as photos.
                    readonly property int selCount: win.selectedIds.length
                        + (win.viewMode === "folder" ? win.selectedFolders.length : 0)
                        + (win.viewMode === "albums" ? win.selectedAlbums.length : 0)
                    text: selCount > 1 ? qsTr("▶  Slideshow (%1)").arg(selCount)
                                       : qsTr("▶  Slideshow")
                    enabled: library.filtered.count > 0
                             || (win.viewMode === "folder" && win.folderEntries.length > 0)
                             || (win.viewMode === "albums" && win.albumEntries.length > 0)
                    onClicked: win.slideshowFromFocus(true)
                }
                ToolButton {
                    text: qsTr("⚙")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Settings")
                    onClicked: win.openSettings(2) // Slideshow tab
                }
            }
        }

        ToolBar {
            // Anchored (not a RowLayout) so the triage text sits at the true bar
            // center regardless of the two buttons' widths. Manage Tags opens the
            // same tag manager as the gallery's "Manage ▸ Tags…".
            Item {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8

                ToolButton {
                    id: triageManageButton
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Manage Tags")
                    focusPolicy: Qt.NoFocus // the add-tag field keeps the keyboard
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Rename, recolor, and organize your tags")
                    onClicked: win.openTagManager()
                }

                Label {
                    anchors.centerIn: parent
                    // Clamp symmetrically so a long description elides instead of
                    // overlapping the buttons, while staying centered in the bar.
                    width: Math.min(implicitWidth,
                                    parent.width - 2 * (16 + Math.max(triageManageButton.width,
                                                                      triageExitButton.width)))
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    font.bold: true
                    text: qsTr("Triage · %1 · %2 of %3").arg(triage.description)
                                                      .arg(triage.position).arg(triage.total)
                }

                ToolButton {
                    id: triageExitButton
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Exit Triage")
                    focusPolicy: Qt.NoFocus // the add-tag field keeps the keyboard
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Back to the gallery  (Esc)")
                    onClicked: win.exitTriage()
                }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // The left column, keyed on the triage flag: the detail panel + tag filter,
        // or the triage sidebar.
        StackLayout {
            Layout.preferredWidth: 300
            Layout.fillWidth: false // a nested layout fills by default; keep the column fixed
            Layout.fillHeight: true
            currentIndex: win.triageActive ? 1 : 0

            SplitView {
                orientation: Qt.Vertical

                DetailPanel {
                    id: detailPanel
                    SplitView.preferredHeight: 340
                    SplitView.minimumHeight: 160
                    library: library
                    selectedIds: win.selectedIds
                    accent: win.accent
                    tagSampleFn: win.tagSampleFn
                    // Keep the gallery from jumping when a tag edit reloads the model.
                    tagScrollGuard: win.withPreservedGalleryScrollTagging
                    // Tab cycle: add-a-tag → tag filter; Shift+Tab → main search.
                    onTabForward: win.tabStepTo(1, true)
                    onTabBackward: win.tabStepTo(3, false)
                }

                TagSidebar {
                    id: tagSidebar
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 120
                    tagModel: library.tags
                    aliases: library.tagAliases // match a tag by its aliases in the filter
                    accent: win.accent
                    // Keep the library's filter mode in sync so the sidebar can
                    // narrow its tags to the current match set when this is on.
                    onMatchAllChanged: { library.setMatchAll(matchAll); win.scrollGalleryToTop() }
                    Component.onCompleted: library.setMatchAll(matchAll)
                    // The builder opens on the applied query, else on the selection
                    // as `a b` / `a | b`.
                    onAdvancedRequested: smartAlbumDialog.openAdvanced(
                        library.advancedQuery !== "" ? library.advancedQuery
                                                     : library.formatTagQuery(library.tags.selectedTagIds, matchAll))
                    // Tab cycle: tag filter → gallery; Shift+Tab → add-a-tag.
                    onTabForward: win.tabStepTo(2, true)
                    onTabBackward: win.tabStepTo(0, false)
                }
            }

            TriageSidebar {
                id: triageSidebar
                library: library
                session: triage
                accent: win.accent
                tagSampleFn: win.tagSampleFn
                photoId: triage.currentId
                onApplyTagRequested: (name) => win.triageApply(name)
                onRemoveTagRequested: (tagId, tagName) => win.triageRemoveTag(tagId, tagName)
                onFavoriteToggleRequested: win.triageToggleFavorite()
                onTrashRequested: win.triageTrash()
                onUndoRequested: win.triageUndo()
                onNextRequested: win.triageNext()
                onPreviousRequested: triage.previous()
                // Esc asks first (the "Exit Triage" button exits straight away),
                // unless the queue's already been worked through — then there's
                // nothing to confirm, matching the "done" screen's Esc hint.
                onExitRequested: triage.finished ? win.exitTriage() : triageExitConfirm.open()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: palette.base

            // The applied advanced query, as a strip above the views so the
            // narrowing is visible and can be edited or lifted from where it acts.
            Rectangle {
                id: queryBanner
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                visible: library.advancedQuery !== "" && !win.triageActive
                height: visible ? bannerRow.implicitHeight + 8 : 0
                color: Qt.alpha(win.accent, 0.14)

                RowLayout {
                    id: bannerRow
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 6
                    spacing: 8
                    Label {
                        text: qsTr("Query")
                        font.pixelSize: 12
                        color: palette.placeholderText
                    }
                    Label {
                        Layout.fillWidth: true
                        text: library.advancedQuery
                        elide: Text.ElideRight
                        font.pixelSize: 12
                        font.family: "monospace"
                    }
                    ToolButton {
                        text: qsTr("Edit…")
                        font.pixelSize: 12
                        focusPolicy: Qt.NoFocus
                        onClicked: smartAlbumDialog.openAdvanced(library.advancedQuery)
                    }
                    ToolButton {
                        text: "✕"
                        focusPolicy: Qt.NoFocus
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Clear the query")
                        onClicked: { library.clearAdvancedQuery(); win.scrollGalleryToTop() }
                    }
                }
            }

            // The central region, keyed on the triage flag: the gallery (its four
            // views stacked, exactly one shown) or the triage view. A hidden page
            // neither paints nor gets key events.
            StackLayout {
                anchors.fill: parent
                anchors.topMargin: queryBanner.height
                currentIndex: win.triageActive ? 1 : 0

                Item {
                    GridView {
                        id: grid
                        anchors.fill: parent
                        visible: win.viewMode === "ungrouped"
                        clip: true
                        cellWidth: win.cellSize
                        cellHeight: win.cellSize
                        model: library.filtered
                        boundsBehavior: Flickable.StopAtBounds

                        // Arrow-key navigation (our own, not GridView's currentIndex).
                        focus: true
                        keyNavigationEnabled: false
                        // Ctrl+A selects the whole gallery. Handled here (not window-wide)
                        // so text fields keep their own Ctrl+A for selecting text.
                        Keys.onPressed: (event) => {
                            if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                                win.selectAll()
                                event.accepted = true
                            }
                        }
                        Keys.onLeftPressed: (event) => { win.navigate("left", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
                        Keys.onRightPressed: (event) => { win.navigate("right", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
                        Keys.onUpPressed: (event) => { win.navigate("up", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
                        Keys.onDownPressed: (event) => { win.navigate("down", (event.modifiers & Qt.ShiftModifier) !== 0); event.accepted = true }
                        Keys.onSpacePressed: (event) => { win.slideshowFromFocus(true); event.accepted = true }
                        Keys.onReturnPressed: (event) => { win.openViewerFromFocus(); event.accepted = true }
                        Keys.onEnterPressed: (event) => { win.openViewerFromFocus(); event.accepted = true }
                        // Tab cycle: gallery → main search; Shift+Tab → tag filter.
                        Keys.onTabPressed: (event) => { win.tabStepTo(3, true); event.accepted = true }
                        Keys.onBacktabPressed: (event) => { win.tabStepTo(1, false); event.accepted = true }

                        // Keep delegates alive and recycle them so fast scrolling
                        // doesn't thrash delegate creation / image decoding.
                        reuseItems: true
                        cacheBuffer: 1200

                        // Longer glide for touch flicks.
                        flickDeceleration: 2500
                        maximumFlickVelocity: 6000

                        ScrollBar.vertical: ScrollBar {}

                        delegate: PhotoDelegate {
                            width: grid.cellWidth
                            height: grid.cellHeight
                            accent: win.accent
                            crop: gallerySettings.cropThumbs
                            filePath: model.filePath
                            isVideo: model.isVideo === true
                            tagCount: model.tags.length
                            orientation: model.orientation || ""
                            favorite: model.favorite === true
                            selected: win.selectedIds.indexOf(model.id) !== -1
                            onClicked: (modifiers) => win.handleClick(index, model.id, modifiers)
                            onDoubleClicked: win.openViewer(model.id)
                            onRightClicked: win.openPhotoMenu(index, model.id, model.fileName, model.isVideo === true)
                            onFavoriteToggled: library.toggleFavorite(model.id)
                        }
                    }

                    // Momentum/fast wheel + trackpad scrolling. Sits above the grid and
                    // consumes only wheel events; button clicks fall through to delegates.
                    // One row per mouse-wheel notch (step: cellHeight).
                    WheelScroller {
                        flickable: grid
                        step: grid.cellHeight
                        visible: grid.visible
                    }

                    // Clicking empty gallery space (the right remainder left by column
                    // wrapping, or below the last row) clears the selection. Sits above
                    // the grid and hit-tests each press: presses on a photo cell fall
                    // through to its delegate (so selection and drag-flicking still
                    // work), only empty-space presses are handled here.
                    MouseArea {
                        anchors.fill: parent
                        visible: grid.visible
                        enabled: grid.visible
                        acceptedButtons: Qt.LeftButton
                        onPressed: (mouse) => {
                            const idx = grid.indexAt(grid.contentX + mouse.x, grid.contentY + mouse.y)
                            // Keep the press only when it missed every photo; otherwise
                            // let it reach the GridView and the delegate beneath.
                            mouse.accepted = (idx === -1)
                        }
                        onClicked: win.clearSelection()
                    }

                    Label {
                        anchors.centerIn: parent
                        visible: grid.visible && grid.count === 0
                        text: (library.tags.selectedTagIds.length === 0 && gallerySearch.text.trim() === "")
                              ? qsTr("Import a folder to get started.")
                              : qsTr("No photos match the current filters.")
                        color: palette.placeholderText
                    }

                    // Folder browser: folders (2x2 cover mosaics) and the current folder's
                    // photos in one photo-style grid. Photos share library.filtered (the
                    // folderMode/folderPath bindings restrict it to the current folder), so
                    // selection/slideshow route through the same win helpers.
                    FolderView {
                        id: folderView
                        anchors.fill: parent
                        visible: win.viewMode === "folder"
                        library: library
                        entries: win.folderEntries
                        currentFolder: win.currentFolder
                        searching: library.filtered.searchText.length > 0
                        accent: win.accent
                        crop: gallerySettings.cropThumbs
                        cellSize: win.cellSize
                        selectedIds: win.selectedIds
                        selectedFolders: win.selectedFolders
                        onGoUp: win.fvGoUp()
                        onEnterFolder: (path) => win.fvEnterFolder(path)
                        onCellClicked: (gridIndex, modifiers) => win.fvClick(gridIndex, modifiers)
                        onCellDoubleClicked: (gridIndex) => win.fvDoubleClick(gridIndex)
                        onCellRightClicked: (gridIndex) => win.fvRightClick(gridIndex)
                        onSelectAllRequested: win.fvSelectAll()
                        onCursorMove: (dir, extend) => win.fvNavigate(dir, extend)
                        onSlideshowRequested: (play) => play ? win.slideshowFromFocus(true) : win.openViewerFromFocus()
                        // Tab cycle: gallery → main search; Shift+Tab → tag filter.
                        onTabForward: win.tabStepTo(3, true)
                        onTabBackward: win.tabStepTo(1, false)
                    }

                    // Capture-month timeline. Shares library.filtered (sorted by date in
                    // this mode) and routes selection/slideshow back through the same win
                    // helpers the grid uses, so selection is consistent across views.
                    TimelineView {
                        id: timelineView
                        anchors.fill: parent
                        visible: win.viewMode === "timeline"
                        library: library
                        accent: win.accent
                        crop: gallerySettings.cropThumbs
                        cellSize: win.cellSize
                        selectedIds: win.selectedIds
                        cursorIndex: win.cursorIndex
                        anchorIndex: win.anchorIndex
                        emptyFiltered: library.tags.selectedTagIds.length === 0
                                       && gallerySearch.text.trim() === ""
                        onPhotoClicked: (index, id, modifiers) => win.handleClick(index, id, modifiers)
                        onPhotoDoubleClicked: (id) => win.openViewer(id)
                        onPhotoRightClicked: (index, id, fileName, isVideo) => win.openPhotoMenu(index, id, fileName, isVideo)
                        onSelectAllRequested: win.selectAll()
                        onMoveCursorRequested: (target, extend) => win.moveCursorTo(target, extend)
                        onSlideshowFromFocusRequested: (play) => play ? win.slideshowFromFocus(true) : win.openViewerFromFocus()
                        // Tab cycle: gallery → main search; Shift+Tab → tag filter.
                        onTabForward: win.tabStepTo(3, true)
                        onTabBackward: win.tabStepTo(1, false)
                    }

                    // Albums: album tiles (2x2 cover mosaics) at the list level, then one
                    // album's photos when opened. Photos share library.filtered (restricted
                    // to the album tag) and route selection/slideshow through the same win
                    // helpers the grid uses, so behavior matches the other views.
                    AlbumView {
                        id: albumView
                        anchors.fill: parent
                        visible: win.viewMode === "albums"
                        library: library
                        entries: win.albumEntries
                        currentAlbum: win.currentAlbum
                        currentAlbumName: win.currentAlbumName
                        searching: library.filtered.searchText.length > 0
                        accent: win.accent
                        crop: gallerySettings.cropThumbs
                        cellSize: win.cellSize
                        selectedIds: win.selectedIds
                        selectedAlbums: win.selectedAlbums
                        onEnterAlbum: (id) => win.enterAlbum(id)
                        onGoUp: win.leaveAlbum()
                        onNewSmartAlbumRequested: { smartAlbumDialog.editId = 0; smartAlbumDialog.open() }
                        onCellClicked: (gridIndex, modifiers) => win.avClick(gridIndex, modifiers)
                        onCellDoubleClicked: (gridIndex) => win.avDoubleClick(gridIndex)
                        onCellRightClicked: (gridIndex) => win.avRightClick(gridIndex)
                        onPhotoFavoriteToggled: (id) => library.toggleFavorite(id)
                        onSelectAllRequested: win.avSelectAll()
                        onCursorMove: (dir, extend) => win.avNavigate(dir, extend)
                        onSlideshowRequested: (play) => play ? win.slideshowFromFocus(true) : win.openViewerFromFocus()
                        // Tab cycle: gallery → main search; Shift+Tab → tag filter.
                        onTabForward: win.tabStepTo(3, true)
                        onTabBackward: win.tabStepTo(1, false)
                    }
                }

                // Triage: the fifth central view — the current photo, fit to the
                // area, on the window background.
                TriageView {
                    id: triageView
                    library: library
                    photoId: triage.currentId
                    total: triage.total
                }
            }
        }
    }

    // Built lazily on first play — a full-screen Window with its own media
    // pipeline, none of which is needed at launch. The property bindings below
    // resolve against this same scope when the component is instantiated, so they
    // stay reactive (shuffle/loop/interval track their sources as before).
    property var slideshow: null
    function ensureSlideshow() {
        if (!win.slideshow)
            win.slideshow = slideshowComponent.createObject(win)
        return win.slideshow
    }
    Component {
        id: slideshowComponent
        SlideshowView {
            intervalMs: appSettings.intervalMs
            shuffle: win.slideshowShuffleActive
            transitionMs: appSettings.fade ? 280 : 0
            loop: appSettings.loop
            // Gate the slideshow's theme/wallpaper menu items the same way the
            // grid's photo menu is gated (SlideshowView has no Library reference).
            omarchyAvailable: library.omarchyAvailable
            aetherAvailable: library.aetherAvailable
            wallpaperAvailable: library.wallpaperAvailable
            onToggleShuffleRequested: win.toggleSlideshowShuffle()
            onToggleLoopRequested: appSettings.loop = !appSettings.loop

            // Theme actions from the slideshow's context menu. The Library lives
            // here, and feedback goes to the slideshow's own toast (on top).
            onAddWallpaperRequested: (source) => flashMessage(
                library.addToThemeWallpapersUrl(source)
                    ? qsTr("Added to theme wallpapers")
                    : qsTr("Couldn't add to theme wallpapers"))
            onEditInAetherRequested: (source) => {
                // Editing opens Aether's GUI to switch to, so leave the fullscreen
                // slideshow on success; stay and report if it couldn't launch.
                if (library.editThemeInAetherUrl(source))
                    stop()
                else
                    flashMessage(qsTr("Couldn't launch Aether"))
            }
            onSetAetherThemeRequested: (source) => {
                if (!library.setAetherThemeUrl(source))
                    flashMessage(qsTr("Couldn't launch Aether"))
            }
            onSetAsWallpaperRequested: (source) => flashMessage(
                library.setAsWallpaperUrl(source)
                    ? qsTr("Set as wallpaper")
                    : qsTr("Couldn't set the wallpaper"))
        }
    }

    // Single-item viewer (fit/pan/zoom), the Enter / double-click "view" action.
    // Full screen here so it reads like the slideshow it replaces; its own "start
    // slideshow" hands the current set to the SlideshowView above. Built lazily on
    // first open — it's a full-screen Window with a media backend, ~nothing of
    // which is needed at launch.
    property var photoViewer: null
    function ensurePhotoViewer() {
        if (!win.photoViewer)
            win.photoViewer = photoViewerComponent.createObject(win)
        return win.photoViewer
    }
    Component {
        id: photoViewerComponent
        PhotoViewer {
            preferredVisibility: Window.FullScreen
            onSlideshowRequested: {
                visibility = Window.Hidden
                win.playSlideshow(sources.slice(), currentSource, true, true)
            }
            onCloseRequested: {
                visibility = Window.Hidden
                win.focusGalleryView()
            }
        }
    }

    // Progress overlay for background jobs (startup hashing / folder import).
    // A Popup in the window overlay layer, modal so it stacks above any open
    // dialog (e.g. the library manager) and dims everything beneath it.
    Popup {
        id: busyPopup
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        dim: true
        closePolicy: Popup.NoAutoClose
        visible: library.busy && library.busyModal
        padding: 24
        width: Math.min(420, (Overlay.overlay ? Overlay.overlay.width : width) - 48)

        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }

        background: Rectangle {
            color: palette.window
            radius: 10
            border.color: palette.mid
        }

        contentItem: ColumnLayout {
            spacing: 14
            Label {
                Layout.fillWidth: true
                text: library.statusText
                font.pixelSize: 15
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
            }
            ProgressBar {
                Layout.fillWidth: true
                indeterminate: library.progress < 0
                from: 0; to: 1
                value: library.progress < 0 ? 0 : library.progress
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: library.progress >= 0
                text: Math.round(library.progress * 100) + "%"
                color: palette.placeholderText
                font.pixelSize: 12
            }
        }
    }

    // Blocking message shown when the library can't be opened — most importantly
    // when it was written by a newer Omapic. Nothing else loads behind it.
    Popup {
        id: fatalErrorPopup
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        dim: true
        closePolicy: Popup.NoAutoClose
        visible: library.fatalError !== ""
        padding: 24
        width: Math.min(440, (Overlay.overlay ? Overlay.overlay.width : width) - 48)

        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.6) }

        background: Rectangle {
            color: palette.window
            radius: 10
            border.color: palette.mid
        }

        contentItem: ColumnLayout {
            spacing: 14
            Label {
                Layout.fillWidth: true
                text: qsTr("Can't open your library")
                font.pixelSize: 16
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
            }
            Label {
                Layout.fillWidth: true
                text: library.fatalError
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
                color: palette.placeholderText
            }
        }
    }

    // "Add to album" submenu, shared by the single- and multi-photo menus. Acts on
    // win.selectedIds (openPhotoMenu normalizes it to the clicked photo or the
    // whole selection). "New album…" is pinned on top; the album list scrolls when
    // long (Fusion). allAlbums is unfiltered, so every album is offered regardless
    // of the current tag/search filter.
    component AddToAlbumMenu: Menu {
        title: qsTr("Add to album")
        MenuItem {
            text: qsTr("New album…")
            onTriggered: newAlbumDialog.open()
        }
        MenuSeparator {}
        Repeater {
            model: library.allAlbums
            delegate: MenuItem {
                required property var modelData
                // Whether the target photo(s) are already in this album, so the
                // user can see current membership: a check for a regular album, a
                // filled vs empty star for Favorites.
                readonly property bool member: win.menuAlbumIds.indexOf(modelData.id) !== -1
                text: (modelData.favorite ? (member ? "★  " : "☆  ")
                                          : (member ? "✓  " : "      ")) + modelData.name
                onTriggered: library.addPhotosToAlbum(win.selectedIds, modelData.id)
            }
        }
    }

    // Create-album dialog (opened from the "New album…" menu item). Creates the
    // album and adds the current selection to it; reuses an existing album of the
    // same name. Refuses a name already used by a non-album tag.
    Dialog {
        id: newAlbumDialog
        title: qsTr("New album")
        anchors.centerIn: parent
        modal: true
        width: 360
        standardButtons: Dialog.Ok | Dialog.Cancel
        onOpened: { albumNameField.text = ""; albumNameField.forceActiveFocus() }
        onAccepted: {
            const name = albumNameField.text.trim()
            if (name.length === 0)
                return
            const id = library.createAlbumWithPhotos(name, win.selectedIds)
            if (id < 0)
                win.toast(qsTr("A tag already uses that name"))
        }

        ColumnLayout {
            width: parent.width
            spacing: 8
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: win.selectedIds.length > 1
                      ? qsTr("Create an album with these %1 photos:").arg(win.selectedIds.length)
                      : qsTr("Create an album and add this photo to it:")
            }
            TextField {
                id: albumNameField
                Layout.fillWidth: true
                placeholderText: qsTr("Album name")
                // Name rules: no '|' (sidecar separator), no '"' (query quote),
                // no leading/doubled whitespace. See TagAutoField.
                validator: RegularExpressionValidator { regularExpression: /([^|"\s]+( [^|"\s]+)* ?)?/ }
                onAccepted: newAlbumDialog.accept()
                ClearButton { field: albumNameField }
            }
        }
    }

    // The query builder dialog, in two roles: "Advanced…" from the filter
    // sidebar (explore a query, see the live count, save it as a smart album),
    // and the smart-album editor (name + query). editId 0 = create, else the
    // smart album's UI id (prefilled from the library).
    Dialog {
        id: smartAlbumDialog
        property int editId: 0
        // "advanced": no name yet, a "Save as smart album…" button; "smart": the
        // name field and OK/Cancel.
        property string mode: "smart"
        title: mode === "advanced" ? qsTr("Advanced query")
             : editId > 0 ? qsTr("Edit smart album") : qsTr("New smart album")
        anchors.centerIn: parent
        modal: true
        width: Math.min(640, win.width - 48)
        // Height follows the content: the chip row grows as chips wrap, and the
        // footer sits right under it.
        standardButtons: mode === "advanced" ? Dialog.Close : (Dialog.Ok | Dialog.Cancel)

        // In "smart" mode the query is built either the basic way — a set of tag
        // chips with the all/any switch (the default for a new album, and for an
        // existing one whose query is a plain tag set) — or in the query builder
        // ("Advanced"). The sidebar's Advanced… always uses the builder.
        property bool basic: true
        // The query as OQL text, whichever editor is showing.
        readonly property string queryText: (mode === "smart" && basic)
            ? library.formatTagQuery(smartPicker.selectedIds, smartPicker.matchAll) : builder.text
        readonly property bool queryValid: (mode === "smart" && basic)
            ? smartPicker.selectedIds.length > 0 : builder.valid
        // What would stop the save (a duplicate name, a query that would make the
        // album refer to itself), checked live so OK stays disabled and the reason
        // shows under the name instead of the dialog closing and a toast appearing.
        readonly property string saveProblem:
            (mode === "smart" && queryValid && smartNameField.text.trim().length > 0)
                ? library.smartAlbumProblem(editId, smartNameField.text, queryText) : ""
        readonly property bool formValid: queryValid && smartNameField.text.trim().length > 0
                                          && saveProblem === ""
        function syncOk() {
            const b = standardButton(Dialog.Ok)
            if (b) b.enabled = formValid
        }
        onFormValidChanged: syncOk()
        // Basic ⇄ Advanced. Going to the builder seeds it with the picked set; coming
        // back is offered only while the built query is a plain tag set.
        // Allowed while the built query is empty or a plain tag set.
        readonly property bool canGoBasic: mode === "smart" && !basic
            && (builder.empty || (builder.valid && library.parseQuery(builder.text).simple === true))
        function setBasic(on) {
            if (on === basic)
                return
            if (on) {
                if (builder.empty) {
                    smartPicker.clear()
                    basic = true
                    return
                }
                const p = library.parseQuery(builder.text)
                if (!p.ok || !p.simple)
                    return
                smartPicker.setSelection(p.tags, p.matchAll)
                basic = true
            } else {
                builder.setQueryText(library.formatTagQuery(smartPicker.selectedIds, smartPicker.matchAll))
                basic = false
                builder.focusInput()
            }
        }
        function openAdvanced(text) {
            mode = "advanced"
            basic = false
            editId = 0
            open()
            builder.setQueryText(text)
            smartNameField.text = ""
            builder.focusInput()
        }
        // Apply the built query to the gallery (advanced mode) and close.
        function applyQuery() {
            if (!builder.valid)
                return
            const err = library.setAdvancedQuery(builder.text)
            if (err.length > 0) {
                win.toast(err)
                return
            }
            win.scrollGalleryToTop()
            close()
        }
        onOpened: {
            if (mode === "advanced")
                return
            if (editId > 0) {
                const sa = library.smartAlbum(editId)
                smartNameField.text = sa.name
                builder.setQueryText(sa.text)
                // A plain tag set opens in the basic editor; anything else needs the builder.
                if (sa.simple) {
                    smartPicker.setSelection(sa.tags, sa.matchAll)
                    basic = true
                } else {
                    smartPicker.clear()
                    basic = false
                }
            } else {
                smartNameField.text = ""
                smartPicker.clear()
                builder.clear()
                basic = true
            }
            syncOk()
            smartNameField.forceActiveFocus()
        }
        onClosed: { mode = "smart"; basic = true; builder.clear(); smartPicker.clear() }
        onAccepted: {
            if (mode !== "smart")
                return
            const name = smartNameField.text.trim()
            if (name.length === 0 || !queryValid)
                return
            // Library emits albumsChanged on success, which refreshes the tiles.
            const err = library.saveSmartAlbumQuery(editId, name, queryText)
            if (err.length > 0)
                win.toast(err)
        }

        contentItem: ColumnLayout {
            spacing: 8
            RowLayout {
                visible: smartAlbumDialog.mode === "smart"
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: smartNameField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Smart album name")
                    // Same name rules as tags and albums (see TagAutoField).
                    validator: RegularExpressionValidator { regularExpression: /([^|"\s]+( [^|"\s]+)* ?)?/ }
                    onAccepted: if (smartAlbumDialog.formValid) smartAlbumDialog.accept()
                    ClearButton { field: smartNameField }
                }
                Button {
                    text: smartAlbumDialog.basic ? qsTr("Advanced") : qsTr("Basic")
                    enabled: smartAlbumDialog.basic || smartAlbumDialog.canGoBasic
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: smartAlbumDialog.basic
                                  ? qsTr("Build the query with NOT, OR, groups and predicates")
                                  : (enabled ? qsTr("Back to picking tags")
                                             : qsTr("The basic editor can only show a plain set of tags"))
                    onClicked: smartAlbumDialog.setBasic(!smartAlbumDialog.basic)
                }
            }
            Label {
                visible: smartAlbumDialog.saveProblem !== ""
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 12
                color: "#e06c75"
                text: smartAlbumDialog.saveProblem
            }
            // Basic: the tag chips with the all/any switch.
            TagPicker {
                id: smartPicker
                visible: smartAlbumDialog.mode === "smart" && smartAlbumDialog.basic
                Layout.fillWidth: true
                Layout.preferredHeight: 340
                tagModel: library.tags
                aliases: library.tagAliases // match a tag by its aliases in the search
                accent: win.accent
            }
            QueryBuilder {
                id: builder
                visible: smartAlbumDialog.mode === "advanced" || !smartAlbumDialog.basic
                Layout.fillWidth: true
                library: library
                accent: win.accent
                tagSampleFn: win.tagSampleFn
                // tagSuggestions() is a call, not a property, so refresh it on the
                // library's tag signal rather than binding to it once.
                tags: library.tagSuggestions()
                Connections {
                    target: library
                    function onTagsChanged() { builder.tags = library.tagSuggestions() }
                }
                aliases: library.tagAliases
                implications: library.tagImplications
                // A bare like: offers the gallery's selected photos.
                similarCandidates: library.similarCandidates(win.selectedIds)
                // Enter on an empty field: save (smart mode) or apply (advanced).
                onSubmitted: {
                    if (smartAlbumDialog.mode === "smart" && smartAlbumDialog.formValid)
                        smartAlbumDialog.accept()
                    else if (smartAlbumDialog.mode === "advanced")
                        smartAlbumDialog.applyQuery()
                }
            }
            Label {
                visible: builder.visible
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 12
                color: appPalette.placeholderText
                text: qsTr("Tab or Enter commits a chip (Space doesn't — names can contain spaces). "
                         + "Type ( for a group, - for NOT, | for OR, is: / album: / cat: / like: for predicates. "
                         + "NOT binds tightest, then OR, then AND.")
            }
            RowLayout {
                visible: smartAlbumDialog.mode === "advanced"
                Layout.fillWidth: true
                Button {
                    text: qsTr("Save as smart album…")
                    enabled: builder.valid
                    onClicked: {
                        smartAlbumDialog.mode = "smart"
                        smartAlbumDialog.basic = false // keep the built query in the builder
                        smartAlbumDialog.syncOk()
                        smartNameField.forceActiveFocus()
                    }
                }
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Apply")
                    enabled: builder.valid
                    highlighted: true
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Show only the photos matching this query (Enter)")
                    onClicked: smartAlbumDialog.applyQuery()
                }
            }
        }
    }

    // Right-click menu for album tiles (regular and smart; single or multi
    // selection). Play slideshow always; Edit for a lone smart album; Delete for
    // any selected albums except the permanent Favorites.
    Menu {
        id: albumMenu
        property int selCount: 0
        property int singleId: -1
        property bool singleSmart: false
        property int deletableCount: 0

        MenuItem {
            text: qsTr("Play slideshow")
            onTriggered: win.startAlbumSlideshow(true)
        }
        // Edit / Delete act on a single album only; a multi-selection gets just
        // the slideshow (deleting several at once is too easy to do by accident).
        readonly property bool singleDeletable: selCount === 1 && deletableCount === 1
        MenuSeparator {
            visible: albumMenu.singleSmart || albumMenu.singleDeletable
            height: visible ? implicitHeight : 0
        }
        MenuItem {
            visible: albumMenu.singleSmart
            height: visible ? implicitHeight : 0
            text: qsTr("Edit smart album…")
            onTriggered: { smartAlbumDialog.editId = albumMenu.singleId; smartAlbumDialog.open() }
        }
        MenuItem {
            visible: albumMenu.singleDeletable
            height: visible ? implicitHeight : 0
            text: albumMenu.singleSmart ? qsTr("Delete smart album") : qsTr("Delete album")
            onTriggered: deleteAlbumsConfirm.open()
        }
    }

    // Confirm deleting the selected album(s). Deleting an album removes only the
    // album (its membership / saved query) — the photos and their tags stay.
    Dialog {
        id: deleteAlbumsConfirm
        title: qsTr("Delete album")
        anchors.centerIn: parent
        modal: true
        width: 420
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: {
            // If we're inside an album being deleted, step back to the list first.
            if (win.currentAlbum > 0 && win.selectedAlbums.indexOf(win.currentAlbum) !== -1)
                win.leaveAlbum()
            win.deleteSelectedAlbums()
        }
        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: albumMenu.singleSmart
                  ? qsTr("Delete this smart album?\n\nThis removes the saved filter only; your photos and tags are untouched.")
                  : qsTr("Delete this album?\n\nThis removes the album only — your photos and tags stay in the library.")
        }
    }

    // Right-click context menu for a single photo (win.menuPhotoId). A
    // multi-selection gets its own menu below.
    Menu {
        id: photoMenu

        // Slideshow first so the top item is the primary action.
        MenuItem {
            text: qsTr("Play slideshow")
            onTriggered: win.startSlideshow(win.menuPhotoId, true, true)
        }
        MenuItem {
            text: win.menuPhotoIsVideo ? qsTr("Play video") : qsTr("View photo")
            onTriggered: win.openViewer(win.menuPhotoId)
        }
        // Narrow the gallery to photos that look like this one: the like: term
        // at its default tier, applied as the Advanced query (the strip above
        // the grid shows it; Edit… opens the builder on it). No dialog.
        MenuItem {
            text: qsTr("Find similar…")
            onTriggered: {
                const err = library.findSimilar(win.menuPhotoId)
                if (err.length > 0) win.toast(err)
                else win.scrollGalleryToTop()
            }
        }
        // With exactly this photo selected, triage walks the whole view, opening
        // on this photo (the same rule as the Manage menu and Ctrl+T).
        MenuItem {
            text: qsTr("Triage…")
            onTriggered: win.enterTriage()
        }

        MenuSeparator {}
        AddToAlbumMenu {}

        // Theme/wallpaper actions apply to still images only, and only when the
        // matching integration is present (Omarchy for theme wallpapers, Aether
        // for the Aether items, any wallpaper backend for the generic setter).
        MenuSeparator {
            visible: !win.menuPhotoIsVideo
                     && (library.omarchyAvailable || library.aetherAvailable || library.wallpaperAvailable)
            height: visible ? implicitHeight : 0
        }
        MenuItem {
            visible: !win.menuPhotoIsVideo && library.omarchyAvailable
            height: visible ? implicitHeight : 0
            text: qsTr("Add to theme wallpapers")
            onTriggered: win.toast(library.addToThemeWallpapers(win.menuPhotoId)
                                   ? qsTr("Added to theme wallpapers")
                                   : qsTr("Couldn't add to theme wallpapers"))
        }
        MenuItem {
            visible: !win.menuPhotoIsVideo && library.aetherAvailable
            height: visible ? implicitHeight : 0
            text: qsTr("Edit theme in Aether")
            onTriggered: {
                if (!library.editThemeInAether(win.menuPhotoId))
                    win.toast(qsTr("Couldn't launch Aether"))
            }
        }
        MenuItem {
            visible: !win.menuPhotoIsVideo && library.aetherAvailable
            height: visible ? implicitHeight : 0
            text: qsTr("Set as Aether theme")
            onTriggered: {
                if (!library.setAetherTheme(win.menuPhotoId))
                    win.toast(qsTr("Couldn't launch Aether"))
            }
        }
        MenuItem {
            // Generic wallpaper setter for non-Aether desktops.
            visible: !win.menuPhotoIsVideo && !library.aetherAvailable && library.wallpaperAvailable
            height: visible ? implicitHeight : 0
            text: qsTr("Set as wallpaper")
            onTriggered: win.toast(library.setAsWallpaper(win.menuPhotoId)
                                   ? qsTr("Set as wallpaper")
                                   : qsTr("Couldn't set the wallpaper"))
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Show in file manager")
            onTriggered: {
                if (!library.showInFileManager(win.menuPhotoId))
                    win.toast(qsTr("Couldn't open the file manager"))
            }
        }
        MenuItem {
            text: qsTr("Write tags to sidecar")
            onTriggered: library.exportSidecars([win.menuPhotoId])
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Remove from library…")
            onTriggered: removeConfirm.open()
        }
    }

    // Right-click context menu for a multi-selection: only the actions that make
    // sense for many photos at once, each operating on the whole selection.
    Menu {
        id: multiPhotoMenu

        MenuItem {
            text: qsTr("Play slideshow")
            onTriggered: win.startSlideshow(win.menuPhotoId, true, true)
        }
        // Triage just the selected photos.
        MenuItem {
            text: qsTr("Triage…")
            onTriggered: win.enterTriage()
        }

        MenuSeparator {}
        AddToAlbumMenu {}
        MenuSeparator {}

        MenuItem {
            text: qsTr("Write tags to sidecars")
            onTriggered: library.exportSidecars(win.selectedIds)
        }

        MenuItem {
            text: qsTr("Remove from library…")
            onTriggered: removeConfirm.open()
        }
    }

    // Removing a photo: one prompt offering the two outcomes plus Cancel.
    // "Remove from library only" drops the entry but leaves the file on disk;
    // "Delete from disk" moves the file to the Trash, then drops the entry.
    Dialog {
        id: removeConfirm
        title: qsTr("Remove from library")
        anchors.centerIn: parent
        modal: true
        width: 460

        function removeOnly() {
            close()
            win.withPreservedGalleryScroll(function () {
                library.removeFromLibrary(win.selectedIds)
            })
        }
        function deleteFromDisk() {
            close()
            win.withPreservedGalleryScroll(function () {
                const failed = library.deleteFromDisk(win.selectedIds)
                if (failed === 1)
                    win.toast(qsTr("Couldn't delete the file"))
                else if (failed > 1)
                    win.toast(qsTr("Couldn't delete %1 files").arg(failed))
            })
        }

        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                text: qsTr("Remove from library only")
                DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
                onClicked: removeConfirm.removeOnly()
            }
            Button {
                text: qsTr("Delete from disk")
                DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
                onClicked: removeConfirm.deleteFromDisk()
            }
        }

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: win.selectedIds.length > 1
                  ? qsTr("Remove these %1 photos from the library?\n\n“Remove from library only” keeps the files on disk and removes just their library entries and tags. “Delete from disk” moves the files to the Trash.")
                        .arg(win.selectedIds.length)
                  : qsTr("Remove “%1” from the library?\n\n“Remove from library only” keeps the file on disk and removes just its library entry and tags. “Delete from disk” moves the file to the Trash.")
                        .arg(win.menuPhotoName)
        }
    }

    // Triage's first Trash of a session confirms once; the choice sticks for the
    // rest of the session (Ctrl+Z still brings the file back).
    Dialog {
        id: triageTrashConfirm
        title: qsTr("Move to Trash")
        anchors.centerIn: parent
        modal: true
        width: 440
        onAccepted: {
            triage.trashConfirmed = true
            win.triageDoTrash()
        }
        // Yes is focused on open so a second Enter (after Ctrl+Delete) confirms
        // without reaching for the mouse; Esc / No back out.
        onOpened: trashYes.forceActiveFocus()
        // The modal dialog took the keyboard; hand it back to the add-tag field.
        onClosed: Qt.callLater(function () { triageSidebar.focusTagInput() })
        footer: DialogButtonBox {
            Button {
                text: qsTr("No")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                id: trashYes
                text: qsTr("Yes")
                DialogButtonBox.buttonRole: DialogButtonBox.YesRole
                Keys.onReturnPressed: triageTrashConfirm.accept()
                Keys.onEnterPressed: triageTrashConfirm.accept()
            }
        }
        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Move this photo to the Trash and drop it from the library?\n\nYou won't be asked again this session. Ctrl+Z restores it.")
        }
    }

    // Esc in triage asks before leaving, so a reflexive keypress doesn't drop the
    // session. It's a one-key confirm straight from the keyboard: Enter leaves,
    // Esc (again) stays — no tabbing to a button. Enter is caught by the focused
    // content item (the DialogButtonBox doesn't reliably accept button focus), and
    // the buttons take no focus so they can't swallow it; they're there for the
    // mouse. The "Exit Triage" button bypasses this (an explicit click).
    Dialog {
        id: triageExitConfirm
        title: qsTr("Exit Triage")
        anchors.centerIn: parent
        modal: true
        width: 400
        onAccepted: win.exitTriage()
        onOpened: exitContent.forceActiveFocus()
        // On "Keep triaging" (still in triage) hand the keyboard back to the field;
        // on "Exit", exitTriage has already moved focus to the gallery.
        onClosed: if (win.triageActive) Qt.callLater(function () { triageSidebar.focusTagInput() })
        footer: DialogButtonBox {
            Button {
                text: qsTr("Keep triaging  (Esc)")
                focusPolicy: Qt.NoFocus
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                text: qsTr("Exit  (Enter)")
                focusPolicy: Qt.NoFocus
                DialogButtonBox.buttonRole: DialogButtonBox.YesRole
            }
        }
        contentItem: Item {
            id: exitContent
            focus: true
            implicitHeight: exitMsg.implicitHeight
            Keys.onReturnPressed: triageExitConfirm.accept()
            Keys.onEnterPressed: triageExitConfirm.accept()
            Label {
                id: exitMsg
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("Exit triage and return to the gallery?")
            }
        }
    }

    // Transient status toast (see win.toast). Floats near the bottom, fades out.
    Popup {
        id: toastPopup
        parent: Overlay.overlay
        x: Math.round(((parent ? parent.width : width) - width) / 2)
        y: (parent ? parent.height : height) - height - 48
        modal: false
        closePolicy: Popup.NoAutoClose
        padding: 12

        // Painted from the application palette: a popup in the overlay inherits
        // the window's stale (gtk3-stamped) palette, which left the text unreadable
        // on some themes.
        background: Rectangle {
            color: appPalette.window
            radius: 8
            border.color: appPalette.mid
        }

        Label {
            id: toastLabel
            color: appPalette.windowText
            font.pixelSize: 13
        }

        Timer {
            id: toastTimer
            interval: 2200
            onTriggered: toastPopup.close()
        }
    }
}
