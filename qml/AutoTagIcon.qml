// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// A small line icon for an automatic tag: photo, video, portrait, landscape or
// square. Stroked in `color` so it follows the chip label's color.
Canvas {
    id: root

    property string name
    property color color: "black"

    implicitWidth: 12
    implicitHeight: 12

    onColorChanged: requestPaint()
    onNameChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    function roundRect(ctx, x, y, w, h, r) {
        ctx.beginPath()
        ctx.moveTo(x + r, y)
        ctx.lineTo(x + w - r, y)
        ctx.arcTo(x + w, y, x + w, y + r, r)
        ctx.lineTo(x + w, y + h - r)
        ctx.arcTo(x + w, y + h, x + w - r, y + h, r)
        ctx.lineTo(x + r, y + h)
        ctx.arcTo(x, y + h, x, y + h - r, r)
        ctx.lineTo(x, y + r)
        ctx.arcTo(x, y, x + r, y, r)
        ctx.closePath()
        ctx.stroke()
    }

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        ctx.strokeStyle = root.color
        ctx.lineWidth = 1.5
        ctx.lineJoin = "round"
        ctx.lineCap = "round"
        const w = width
        const h = height
        switch (root.name) {
        case "photo":
            roundRect(ctx, 1, 2, w - 2, h - 4, 1.5)
            ctx.beginPath()
            ctx.moveTo(2.5, h - 3.5)
            ctx.lineTo(5, 6)
            ctx.lineTo(7, 8.5)
            ctx.lineTo(8.5, 6.5)
            ctx.lineTo(w - 2.5, h - 3.5)
            ctx.stroke()
            break
        case "video":
            roundRect(ctx, 1, 2, w - 2, h - 4, 1.5)
            ctx.beginPath()
            ctx.moveTo(5, 4.5)
            ctx.lineTo(8, h / 2)
            ctx.lineTo(5, h - 4.5)
            ctx.closePath()
            ctx.stroke()
            break
        case "portrait":
            roundRect(ctx, 3, 1, w - 6, h - 2, 1.5)
            break
        case "landscape":
            roundRect(ctx, 1, 3, w - 2, h - 6, 1.5)
            break
        case "square":
            roundRect(ctx, 2, 2, w - 4, h - 4, 1.5)
            break
        }
    }
}
