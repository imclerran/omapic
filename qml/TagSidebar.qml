// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Omapic // TextMatch singleton (accent-/case-insensitive folding)

Rectangle {
    id: root

    property var tagModel
    property color accent: "#4a90d9"
    // Tag aliases ({aliasName, tagId, tagName, …}), so the filter matches a tag by
    // its aliases too — typing an alias reveals its canonical chip. Bound from Main.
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
    // Exposed so Main can drive the filter / faceting from these controls.
    property alias matchAll: matchAllSwitch.checked

    // Tab focus cycle (routed by Main): forward from / back to the filter field.
    signal tabForward()
    signal tabBackward()
    // "Advanced…": open the query builder, pre-filled from the current selection.
    signal advancedRequested()
    // Focus the tag-filter field. Returns false when it's hidden (no tags), so
    // the cycle can skip this stop.
    function focusSearch() {
        if (!searchField.visible)
            return false
        searchField.forceActiveFocus()
        return true
    }

    // Color for a tag's category palette slot; the accent for uncategorized tags.
    // Reads the palette property (not just the invokable) so chips re-color when
    // the Omarchy theme changes.
    function categoryColor(slot) {
        const pal = omarchyTheme.categoryPalette
        if (slot < 0 || pal.length === 0)
            return root.accent
        return pal[slot % pal.length]
    }

    // True when a chip named `name` matches the (already folded) search text.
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

    // How many user tag chips match the search text; automatic chips don't count
    // toward the empty state.
    function matchCount(q) {
        return root.chipCount(q, false)
    }

    component TagChip: Rectangle {
        id: chip
        required property int index
        required property string name
        required property int count
        required property bool selected
        required property int colorSlot
        required property string categoryName
        required property bool automatic

        // Which group this chip's Repeater shows.
        property bool showAutomatic: false

        // Hide (and drop from the flow) chips of the other group and chips that
        // don't match the search text.
        visible: chip.automatic === chip.showAutomatic
                 && root.nameMatches(chip.name, TextMatch.fold(searchField.text.trim()))

        // Categorized tags take their category's color on the
        // border, a light tint when idle and a solid fill when
        // selected. Uncategorized tags keep a neutral grey border
        // and, when selected, a matching grey fill — so selection
        // never borrows one of the category palette colors. Automatic
        // tags are uncategorized, so they get that same grey treatment.
        readonly property bool categorized: chip.colorSlot >= 0
        readonly property color tint: root.categoryColor(chip.colorSlot)
        readonly property color selFill: chip.categorized ? chip.tint : sys.mid
        readonly property color labelColor: chip.selected ? omarchyTheme.textOn(chip.selFill) : palette.text

        implicitHeight: 24
        implicitWidth: chipRow.implicitWidth + 16
        radius: height / 2
        color: chip.selected ? chip.selFill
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
            onClicked: root.tagModel.toggle(chip.index)
            // Color alone shouldn't carry the meaning; name the
            // category on hover.
            ToolTip.visible: containsMouse && chip.categorized
            ToolTip.delay: 500
            ToolTip.text: chip.categoryName
        }
    }

    SystemPalette { id: sys }

    color: sys.window

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12

            Label {
                text: qsTr("Filter by tags")
                font.bold: true
                font.pixelSize: 15
                Layout.fillWidth: true
            }
            ToolButton {
                text: qsTr("Clear")
                enabled: root.tagModel.selectedTagIds.length > 0
                onClicked: root.tagModel.clearSelection()
            }
        }

        TextField {
            id: searchField
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: 8
            visible: rep.count > 0
            placeholderText: qsTr("Search tags…")
            Keys.onEscapePressed: text = ""
            Keys.onTabPressed: (event) => { root.tabForward(); event.accepted = true }
            Keys.onBacktabPressed: (event) => { root.tabBackward(); event.accepted = true }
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
                        Layout.leftMargin: 12
                        Layout.topMargin: 12
                        visible: root.chipCount(searchField.text, true) > 0
                        text: qsTr("Automatic")
                        font.pixelSize: 11
                        color: palette.placeholderText
                    }

                    Flow {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        spacing: 4

                        Repeater {
                            model: root.tagModel
                            delegate: TagChip { showAutomatic: true }
                        }
                    }

                    Label {
                        Layout.leftMargin: 12
                        visible: root.chipCount(searchField.text, true) > 0
                                 && (root.chipCount(searchField.text, false) > 0 || noUserTags.visible)
                        text: qsTr("Your tags")
                        font.pixelSize: 11
                        color: palette.placeholderText
                    }

                    // The "no tags yet" hint, kept clear of the automatic chips
                    // by living where the user's chips would be.
                    Label {
                        id: noUserTags
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        visible: searchField.text.trim() === ""
                                 && root.chipCount("", true) > 0
                                 && root.chipCount("", false) === 0
                        wrapMode: Text.WordWrap
                        text: qsTr("No tags yet. Select a photo and add some above.")
                        font.pixelSize: 12
                        color: palette.placeholderText
                    }

                    Flow {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        Layout.bottomMargin: 12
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
                      ? qsTr("No tags yet. Select a photo and add some above.")
                      : qsTr("No tags match “%1”.").arg(searchField.text.trim())
                color: palette.placeholderText
            }

            WheelScroller { flickable: scroll.contentItem }
        }

        MenuSeparator { Layout.fillWidth: true }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 12
            Layout.bottomMargin: 4
            spacing: 8

            Switch {
                id: matchAllSwitch
                text: qsTr("Match all tags")
                checked: true
            }
            Item { Layout.fillWidth: true }
            ToolButton {
                text: qsTr("Advanced…")
                font.pixelSize: 12
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Build a query with NOT, OR, groups and predicates")
                onClicked: root.advancedRequested()
            }
        }
    }
}
