// SPDX-License-Identifier: GPL-3.0-only
// Icons for the markup tools, drawn here rather than shipped as files: they follow the theme's
// text color, so they suit light and dark modes.
#pragma once

#include "Markup.hpp"

#include <QCursor>
#include <QIcon>

class QPalette;

QIcon toolIcon(MarkupTool tool, const QPalette& palette);
QIcon selectToolIcon(const QPalette& palette);  // an arrow pointer
QIcon handToolIcon(const QPalette& palette);    // an open hand
QIcon signIcon(const QPalette& palette);        // a pen over a signature
QIcon stampIcon(const QPalette& palette);       // a rubber stamp
QIcon editPdfIcon(const QPalette& palette);     // a page of text with a pencil
QIcon addTextIcon(const QPalette& palette);     // a "T" in a dotted box
QIcon addImageIcon(const QPalette& palette);    // a picture: hills and the sun
// A square of `color` with a frame, for color buttons and menus; crossed out if `color` is
// invalid (no fill).
QIcon colorIcon(const QColor& color);
// The style buttons: a stroke (an outlined square), a fill (a filled one), text color (an "A"
// over a bar of it). Grayed out without a color.
QIcon strokeColorIcon(const QColor& color, const QPalette& palette);
QIcon fillColorIcon(const QColor& color, const QPalette& palette);
QIcon textColorIcon(const QColor& color, const QPalette& palette);
QIcon alignIcon(int align, const QPalette& palette);  // 0 left, 1 center, 2 right, 3 justified
// Rotate and delete are SVG files (src/icon, in the resources), shown in the palette's text color.
QIcon rotateIcon(bool clockwise, const QPalette& palette);
QIcon trashIcon(const QPalette& palette);          // a waste bin
QIcon organizePagesIcon(const QPalette& palette);  // four pages in a grid
QIcon flipIcon(bool horizontal, const QPalette& palette);  // left to right, or top to bottom
QIcon sizeIcon(bool larger, const QPalette& palette);
QIcon fitWidthIcon(const QPalette& palette);
QIcon actualSizeIcon(const QPalette& palette);  // "1:1" in a frame
// The side panel's buttons: page thumbnails, bookmarks, attachments, layers.
QIcon panelIcon(int which, const QPalette& palette);  // a two-headed arrow between two edges: |<->|      // a big "A" and an up arrow, or small and down

// A thin crosshair with a light edge, drawn for the screen's scale `dpr` (the system's
// crosshair is a small bitmap, blurry when scaled up).
QCursor crosshairCursor(qreal dpr);
