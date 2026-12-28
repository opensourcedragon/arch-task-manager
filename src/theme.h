// Colours and icons. Icons are small SVGs drawn at whatever size is needed; line icons use the text colour.
#pragma once
#include <QColor>
#include <QIcon>
#include <QString>

struct Theme {
    bool dark = true;
    QColor window, bar, content, text, dim, hover, selected, selectedIdle, border, accent, field, menu;
};
const Theme &th();
void applyTheme();              // follows the desktop's light/dark setting

QIcon glyph(const char *name);  // line icon: "back", "copy", ...
