// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Omapic // TextMatch singleton (accent-/case-insensitive folding)

// A tag chooser for defining a smart album: a search box + a flow of tag chips +
// an AND/OR switch, modeled on TagSidebar but with its OWN selection. It reads
// the shared TagModel read-only (never calls toggle()), so it never disturbs the
// live sidebar filter. Owns `selectedIds` (tag ids) and `matchAll`.
ColumnLayout {
    id: root

    property var tagModel
    property color accent: "#4a90d9"
    // The chosen tag ids (array of int) and the AND/OR mode. The dialog reads
    // these on accept and seeds them via setSelection() when editing.
    property var selectedIds: []
    property alias matchAll: matchSwitch.checked
    // Tag aliases ({aliasName, tagId, tagName, …}), so the search matches a tag by
    // its aliases too — typing an alias reveals its canonical chip. Bound by the host.
    property var aliases: []

    // True when `foldedQuery` matches any alias of the tag named `tagName`.
    function aliasMatches(tagName, foldedQuery) {
        const al = root.aliases
        const tn = TextMatch.fold(tagName)
        for (let i = 0; i < al.length; ++i) {
            if (TextMatch.fold(al[i].tagName) === tn
                    && TextMatch.fold(al[i].aliasName).indexOf(foldedQuery) !== -1)
                return true
        }
        return false
    }

    function isSelected(id) { return root.selectedIds.indexOf(id) !== -1 }
    function toggleId(id) {
        const next = root.selectedIds.slice()
        const i = next.indexOf(id)
        if (i === -1)
            next.push(id)
        else
            next.splice(i, 1)
        root.selectedIds = next
    }
    function setSelection(ids, all) {
        root.selectedIds = (ids || []).slice()
        matchSwitch.checked = all
    }
    function clear() { root.selectedIds = []; matchSwitch.checked = true }

    // Color for a tag's category palette slot; the accent for uncategorized tags.
    function categoryColor(slot) {
        const pal = omarchyTheme.categoryPalette
        if (slot < 0 || pal.length === 0)
            return root.accent
        return pal[slot % pal.length]
    }

    function nameMatches(name, foldedQuery) {
        return foldedQuery === "" || TextMatch.fold(name).indexOf(foldedQuery) !== -1
               || root.aliasMatches(name, foldedQuery)
    }

    // How many chips of one kind (automatic or the user's own) match the search
    // text (all of them when empty).
    function chipCount(q, automatic) {
        const s = TextMatch.fold(q.trim())
        let c = 0
        for (let i = 0; i < rep.count; ++i) {
            const it = rep.itemAt(i)
            if (it && it.automatic === automatic && root.nameMatches(it.name, s))
                ++c
        }
        return c
    }

    // One chip per TagModel row; each section's Repeater shows only its own kind.
    component TagChip: Rectangle {
        id: chip
        required property int index
        required property string name
        required property int count
        required property int colorSlot
        required property string categoryName
        required property bool automatic
        // The tag id for this row. The model's "id" role can't be read as
        // model.id (`id` is reserved in QML), so it comes via idAt(index) —
        // chips are hidden, not removed, so the delegate index maps straight
        // to the model row.
        property int tagId: root.tagModel ? root.tagModel.idAt(index) : -1

        // Which group this chip's Repeater shows.
        property bool showAutomatic: false

        // Re-evaluates whenever the owner's selection array changes.
        readonly property bool chosen: root.selectedIds.indexOf(chip.tagId) !== -1

        visible: chip.automatic === chip.showAutomatic
                 && root.nameMatches(chip.name, TextMatch.fold(searchField.text.trim()))

        // Automatic tags are uncategorized, so they get the neutral grey
        // treatment (and a grey fill when chosen) plus a leading icon.
        readonly property bool categorized: !chip.automatic && chip.colorSlot >= 0
        readonly property color tint: root.categoryColor(chip.colorSlot)
        readonly property color selFill: chip.categorized ? chip.tint : sys.mid
        readonly property color labelColor: chip.chosen ? omarchyTheme.textOn(chip.selFill) : palette.text

        implicitHeight: 26
        implicitWidth: chipRow.implicitWidth + 18
        radius: height / 2
        color: chip.chosen ? chip.selFill
             : chip.categorized ? Qt.alpha(chip.tint, 0.18)
             : sys.alternateBase
        border.width: 1
        border.color: chip.categorized ? chip.tint : sys.mid

        RowLayout {
            id: chipRow
            anchors.centerIn: parent
            spacing: 4

            AutoTagIcon {
                visible: chip.automatic
                name: chip.name
                color: chip.labelColor
            }
            Label {
                text: chip.name + "  " + chip.count
                font.pixelSize: 12
                color: chip.labelColor
            }
        }

        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.toggleId(chip.tagId)
            ToolTip.visible: containsMouse && chip.categorized
            ToolTip.delay: 500
            ToolTip.text: chip.categoryName
        }
    }

    SystemPalette { id: sys }
    spacing: 8

    TextField {
        id: searchField
        Layout.fillWidth: true
        placeholderText: qsTr("Search tags…")
        Keys.onEscapePressed: text = ""
        ClearButton { field: searchField }
    }

    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true

        ScrollView {
            id: scroll
            anchors.fill: parent
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                width: scroll.availableWidth
                spacing: 6

                Label {
                    Layout.leftMargin: 4
                    Layout.topMargin: 4
                    visible: root.chipCount(searchField.text, true) > 0
                    text: qsTr("Automatic")
                    font.pixelSize: 11
                    color: palette.placeholderText
                }

                Flow {
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    spacing: 4

                    Repeater {
                        model: root.tagModel
                        delegate: TagChip { showAutomatic: true }
                    }
                }

                Label {
                    Layout.leftMargin: 4
                    visible: root.chipCount(searchField.text, true) > 0
                             && (root.chipCount(searchField.text, false) > 0 || noUserTags.visible)
                    text: qsTr("Your tags")
                    font.pixelSize: 11
                    color: palette.placeholderText
                }

                // The "no tags yet" hint, kept clear of the automatic chips by
                // living where the user's chips would be.
                Label {
                    id: noUserTags
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    visible: searchField.text.trim() === ""
                             && root.chipCount("", true) > 0
                             && root.chipCount("", false) === 0
                    wrapMode: Text.WordWrap
                    text: qsTr("No tags yet.")
                    font.pixelSize: 12
                    color: palette.placeholderText
                }

                Flow {
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    Layout.bottomMargin: 4
                    spacing: 4

                    Repeater {
                        id: rep
                        model: root.tagModel
                        delegate: TagChip { showAutomatic: false }
                    }
                }
            }
        }

        Label {
            anchors.centerIn: parent
            width: parent.width - 24
            visible: rep.count === 0
                     || root.chipCount(searchField.text, true) + root.chipCount(searchField.text, false) === 0
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: rep.count === 0
                  ? qsTr("No tags yet.")
                  : qsTr("No tags match “%1”.").arg(searchField.text.trim())
            color: palette.placeholderText
        }

        WheelScroller { flickable: scroll.contentItem }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        Switch {
            id: matchSwitch
            text: qsTr("Match all tags")
            checked: true
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignRight
            text: matchSwitch.checked ? qsTr("A photo must have every selected tag")
                                      : qsTr("A photo may have any selected tag")
            font.pixelSize: 11
            color: palette.placeholderText
            elide: Text.ElideRight
        }
    }
}
