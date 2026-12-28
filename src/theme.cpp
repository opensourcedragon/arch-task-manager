#include "theme.h"
#include <QSettings>
#include <QApplication>
#include <QHash>
#include <QIconEngine>
#include <QEvent>
#include <QMenu>
#include <QPainter>
#include <QPalette>
#include <QStyleHints>
#include <QSvgRenderer>

static Theme g;

// Menus need a see-through window for their rounded corners.
class RoundMenus : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Polish)
            if (auto *m = qobject_cast<QMenu *>(o)) m->setAttribute(Qt::WA_TranslucentBackground);
        return false;
    }
};
const Theme &th() { return g; }

void applyTheme()
{
    static bool once = (qApp->installEventFilter(new RoundMenus(qApp)), true);
    Q_UNUSED(once)
    const QString want = QSettings().value("theme").toString();     // the desktop doesn't always honour setColorScheme
    g.dark = want == "dark" || (want != "light" && qApp->styleHints()->colorScheme() != Qt::ColorScheme::Light);
    if (g.dark) {
        g.window = "#1f1f1f"; g.bar = "#2b2b2b"; g.content = "#191919"; g.text = "#ffffff"; g.dim = "#a8a8a8";
        g.hover = "#2d2d2d"; g.selected = "#3d3d3d"; g.selectedIdle = "#333333"; g.border = "#3a3a3a";
        g.accent = "#4cc2ff"; g.field = "#363636"; g.menu = "#2c2c2c";
    } else {
        g.window = "#e9eef6"; g.bar = "#f9fbfd"; g.content = "#ffffff"; g.text = "#1b1b1b"; g.dim = "#5f5f5f";
        g.hover = "#e9f3fb"; g.selected = "#cce8ff"; g.selectedIdle = "#e0e0e0"; g.border = "#dcdfe4";
        g.accent = "#0067c0"; g.field = "#ffffff"; g.menu = "#f9f9f9";
    }
    QPalette p;
    p.setColor(QPalette::Window, g.menu);
    p.setColor(QPalette::WindowText, g.text);
    p.setColor(QPalette::Base, g.content);
    p.setColor(QPalette::AlternateBase, g.bar);
    p.setColor(QPalette::Text, g.text);
    p.setColor(QPalette::Button, g.field);
    p.setColor(QPalette::ButtonText, g.text);
    p.setColor(QPalette::ToolTipBase, g.menu);
    p.setColor(QPalette::ToolTipText, g.text);
    p.setColor(QPalette::PlaceholderText, g.dim);
    p.setColor(QPalette::Highlight, g.accent);
    p.setColor(QPalette::HighlightedText, g.dark ? Qt::black : Qt::white);
    p.setColor(QPalette::Accent, g.accent);
    p.setColor(QPalette::Link, g.accent);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, g.dark ? QColor("#6d6d6d") : QColor("#a0a0a0"));
    qApp->setPalette(p);

    QString css = QStringLiteral(R"(
QToolTip { background: @menu; color: @text; border: 1px solid @border; padding: 4px 6px; }
QMenu { background: @menu; color: @text; border: 1px solid @border; border-radius: 8px; padding: 4px; }
QMenu::item { padding: 6px 28px 6px 10px; border-radius: 4px; margin: 1px 0; }
QMenu::icon { padding-left: 10px; }
QMenu::item:selected { background: @hoverMenu; }
QMenu::item:disabled { color: @dim; }
QMenu::separator { height: 1px; background: @border; margin: 4px 0; }
#nav { background: @window; }
#nav QToolButton { text-align: left; padding: 8px 10px; border-radius: 5px; }
#nav QToolButton:checked { background: @selected; border-left: 3px solid @accent; }
#top, #page, #settings { background: @content; }
#title { font-size: 15pt; font-weight: 600; color: @text; }
#problem { color: @danger; }
#notice { background: @bar; border: 1px solid @border; border-radius: 6px; }
QLineEdit, QComboBox { background: @field; color: @text; border: 1px solid @border; border-radius: 4px; padding: 5px 8px; min-height: 18px; }
QLineEdit:focus { border-bottom: 2px solid @accent; }
QComboBox::drop-down { border: none; width: 26px; }
QComboBox::down-arrow { image: url(:/data/down.svg); width: 14px; height: 14px; }
QCheckBox { spacing: 9px; color: @text; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid @dim; border-radius: 4px; background: @field; }
QCheckBox::indicator:hover { border-color: @accent; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; image: url(:/data/tick-@tickOn.svg); }
QMenu::indicator { width: 14px; height: 14px; padding-left: 8px; }
QMenu::indicator:checked { image: url(:/data/tick-@tickMenu.svg); }
QTreeView::item, QTreeView::item:hover, QTreeView::item:selected, QTreeView::item:focus { background: transparent; border: none; }
QComboBox QAbstractItemView { background: @menu; color: @text; border: 1px solid @border; selection-background-color: @hoverMenu; selection-color: @text; }
QPushButton { background: @field; color: @text; border: 1px solid @border; border-radius: 4px; padding: 6px 14px; }
QPushButton:hover { background: @hoverBar; }
QPushButton:disabled { color: @dim; }
QPushButton:default { background: @accent; color: @onAccent; border: none; }
QDialog { background: @menu; }
#bar, #commandBar { background: @bar; }
#commandBar { border-bottom: 1px solid @border; }
#content, #homePage, #pcPage, #details { background: @content; }
#navPane { background: @content; border: none; border-right: 1px solid @border; outline: 0; padding: 6px 4px; selection-background-color: transparent; show-decoration-selected: 0; }
#navPane::item { height: 32px; border-radius: 4px; border: none; color: @text; }
#navPane::item:hover, #navPane::item:selected { background: transparent; color: @text; }
#navPane::branch { background: transparent; }
#details { border-left: 1px solid @border; }
#status { background: @content; color: @text; }
#status QLabel { color: @text; }
#dim { color: @dim; }
QToolButton { background: transparent; color: @text; border: none; border-radius: 4px; padding: 5px; }
QToolButton:hover { background: @hoverBar; }
QToolButton:pressed, QToolButton:checked { background: @selected; }
QToolButton:disabled { color: @dim; }
QToolButton::menu-indicator { image: none; }
#caption { border-radius: 0; padding: 0; }
#captionClose { border-radius: 0; padding: 0; }
#captionClose:hover { background: #c42b1c; }
#crumb { padding: 4px 6px; }
#address, #search { background: @field; border: 1px solid @border; border-radius: 4px; }
#address QLineEdit, #search { color: @text; padding: 0 8px; }
#address QLineEdit { border: none; background: transparent; }
#search:focus { border-bottom: 2px solid @accent; }
QTreeView, QListView { background: @content; color: @text; border: none; outline: 0; }
QHeaderView { background: @content; border: none; }
QHeaderView::section { background: @content; color: @text; border: none; border-right: 1px solid @border; padding: 5px 8px; }
QHeaderView::section:hover { background: @hover; }
QScrollArea { background: @content; border: none; }
QScrollBar:vertical { background: transparent; width: 12px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 12px; margin: 0; }
QScrollBar::handle { background: @scroll; border-radius: 3px; margin: 3px; }
QScrollBar::handle:vertical { min-height: 32px; }
QScrollBar::handle:horizontal { min-width: 32px; }
QScrollBar::handle:hover { background: @dim; }
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page { background: none; border: none; width: 0; height: 0; }
QSplitter::handle { background: @content; }
)");
    // Longest names first, so @hoverMenu isn't read as @hover + "Menu".
    const QList<QPair<QString, QColor>> vars = {
        {"@onAccent", g.dark ? QColor("#000000") : QColor("#ffffff")}, {"@danger", g.dark ? QColor("#ff99a4") : QColor("#c42b1c")}, {"@window", g.window}, {"@hoverMenu", g.dark ? QColor("#3a3a3a") : QColor("#ececec")}, {"@hoverBar", g.dark ? QColor("#3a3a3a") : QColor("#e8ebef")},
        {"@hover", g.hover}, {"@menu", g.menu}, {"@text", g.text}, {"@border", g.border}, {"@dim", g.dim}, {"@bar", g.bar},
        {"@content", g.content}, {"@selected", g.selected}, {"@accent", g.accent}, {"@field", g.field},
        {"@scroll", g.dark ? QColor("#5a5a5a") : QColor("#b5b5b5")}};
    for (const auto &[k, v] : vars)
        css.replace(k, v.name());
    css.replace("@tickOn", g.dark ? "black" : "white").replace("@tickMenu", g.dark ? "white" : "black");
    qApp->setStyleSheet(css);
}

namespace {
class SvgEngine : public QIconEngine
{
public:
    explicit SvgEngine(QByteArray svg) : m_svg(std::move(svg)) {}
    void paint(QPainter *p, const QRect &r, QIcon::Mode mode, QIcon::State) override
    {
        QByteArray svg = m_svg;
        svg.replace("currentColor", g.text.name().toLatin1());
        svg.replace("accentColor", g.accent.name().toLatin1());
        QSvgRenderer render(svg);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (mode == QIcon::Disabled)
            p->setOpacity(p->opacity() * 0.35);
        render.setAspectRatioMode(Qt::KeepAspectRatio);
        render.render(p, r);
        p->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), size), mode, state);
        return pm;
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal) override { return pixmap(size, mode, state); }
    QIconEngine *clone() const override { return new SvgEngine(m_svg); }

private:
    QByteArray m_svg;
};

const QHash<QByteArray, QByteArray> &glyphs()
{
    // 16x16, stroked
    static const QHash<QByteArray, QByteArray> h = {
        {"processes", "M2.500 2.500h4.500V7H2.500ZM9 2.500h4.500V7H9ZM2.500 9H7v4.500H2.500ZM9 9h4.500v4.500H9Z"},
        {"performance", "M1.800 8.500h2.700L6.500 3l3 10 2-4.500h2.700"},
        {"history", "M2.300 8a5.700 5.700 0 1 0 1.700-4.100L2.300 5.600M2.300 2.600v3h3M8 5v3.300l2.300 1.400"},
        {"startup", "M8 13.500V6M4.800 9 8 5.800 11.200 9M3 2.500h10"},
        {"users", "M8 8a2.700 2.700 0 1 0 0-5.400A2.700 2.700 0 0 0 8 8ZM3 13.800a5 4.300 0 0 1 10 0"},
        {"services", "M8 5.800a2.200 2.200 0 1 0 0 4.400 2.200 2.200 0 0 0 0-4.400ZM8 1.800v2M8 12.200v2M1.800 8h2M12.200 8h2M3.600 3.600 5 5M11 11l1.400 1.400M3.600 12.400 5 11M11 5l1.400-1.400"},
        {"settings", "M2 4.500h6M11.500 4.500H14M9.800 2.800v3.400M2 11.500h2.500M8 11.500h6M6.200 9.800v3.400"},
        {"menu", "M2.500 4h11M2.500 8h11M2.500 12h11"},
        {"program", "M3 3h10a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1ZM2 6h12"},
        {"end", "M8 1.900a6.100 6.100 0 1 0 0 12.200A6.100 6.100 0 0 0 8 1.900ZM3.800 3.800l8.400 8.400"},
        {"leaf", "M3 13.500C3 6 7 2.500 13.500 2.500 13.500 9.500 10.500 12.500 5.500 11.500M3 13.500C4.500 10 6.500 8 9.500 6.500"},
        {"play", "M4.500 2.800v10.400L13 8Z"},
        {"stop", "M3.500 3.500h9v9h-9Z"},
        {"suspend", "M5 3v10M11 3v10"},
        {"lock", "M4 7.500h8v6H4ZM5.500 7.500V5a2.500 2.500 0 0 1 5 0v2.500"},
        {"shield", "M8 1.800 13 3.700V8c0 3-2.200 5.200-5 6.200C5.200 13.200 3 11 3 8V3.700Z"},
        {"logs", "M3.500 2h9v12h-9ZM6 5.500h4M6 8h4M6 10.500h2.500"},
        {"back", "M13.5 8h-11M7 3.5 2.5 8 7 12.5"},
        {"forward", "M2.5 8h11M9 3.5 13.5 8 9 12.5"},
        {"up", "M8 13.5v-11M3.5 7 8 2.5 12.5 7"},
        {"refresh", "M13 8a5 5 0 1 1-1.6-3.7L13 5.8M13 2.5v3.3H9.7"},
        {"chevron", "M6 3.5 10.5 8 6 12.5"},
        {"rise", "M4 9.8 8 5.8 12 9.8"},
        {"down", "M4 6.2 8 10.2 12 6.2"},
        {"search", "M10.3 10.3 14 14M11.5 6.75a4.75 4.75 0 1 1-9.5 0 4.75 4.75 0 0 1 9.5 0Z"},
        {"new", "M8 1.8a6.2 6.2 0 1 0 0 12.4A6.2 6.2 0 0 0 8 1.8ZM8 5v6M5 8h6"},
        {"plus", "M8 3v10M3 8h10"},
        {"close", "M3.8 3.8l8.4 8.4M12.2 3.8l-8.4 8.4"},
        {"minimise", "M3 8.5h10"},
        {"maximise", "M4.5 3.5h7a1 1 0 0 1 1 1v7a1 1 0 0 1-1 1h-7a1 1 0 0 1-1-1v-7a1 1 0 0 1 1-1Z"},
        {"restore", "M3.5 6.5a1 1 0 0 1 1-1h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1ZM6 3.5h4.5a2 2 0 0 1 2 2V10"},
        {"cut", "M4.5 2l5.6 8.3M11.5 2 5.9 10.3M6.4 11.9a1.9 1.9 0 1 1-3.8 0 1.9 1.9 0 0 1 3.8 0ZM13.4 11.9a1.9 1.9 0 1 1-3.8 0 1.9 1.9 0 0 1 3.8 0Z"},
        {"copy", "M6.5 1.8h5a1.3 1.3 0 0 1 1.3 1.3v7a1.3 1.3 0 0 1-1.3 1.3h-5a1.3 1.3 0 0 1-1.3-1.3v-7a1.3 1.3 0 0 1 1.3-1.3ZM3.2 4.6v7.6a2 2 0 0 0 2 2h5.2"},
        {"paste", "M5.5 3H4a1 1 0 0 0-1 1v9a1 1 0 0 0 1 1h8a1 1 0 0 0 1-1V4a1 1 0 0 0-1-1h-1.500M6.300 1.800h3.400a.8.8 0 0 1 .8.8v.8a.8.8 0 0 1-.8.8H6.300a.8.8 0 0 1-.8-.8v-.8a.8.8 0 0 1 .8-.8Z"},
        {"rename", "M9 4.500H2.800a1.300 1.300 0 0 0-1.300 1.300v4.400a1.300 1.300 0 0 0 1.300 1.300H9M13 4.500h.2a1.300 1.300 0 0 1 1.300 1.300v4.400a1.300 1.300 0 0 1-1.300 1.300H13M11 2.200v11.600M9.500 2.200h3M9.500 13.800h3M4 8h3"},
        {"delete", "M2.500 4h11M6 4V2.800a.8.8 0 0 1 .8-.8h2.400a.8.8 0 0 1 .8.8V4M3.800 4l.7 9a1 1 0 0 0 1 .9h5a1 1 0 0 0 1-.9l.7-9M6.700 6.800v4.200M9.300 6.800v4.200"},
        {"sort", "M5 2.500v11M2.500 11 5 13.500 7.500 11M11 13.500v-11M8.500 5 11 2.500 13.500 5"},
        {"view", "M2 3.500h12M2 8h12M2 12.500h12"},
        {"more", "M3.500 8h.01M8 8h.01M12.500 8h.01"},
        {"pane", "M3 3h10a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1ZM10 3v10"},
        {"open", "M7 3H4a1 1 0 0 0-1 1v8a1 1 0 0 0 1 1h8a1 1 0 0 0 1-1V9M9.500 2.500h4v4M13.300 2.700 7.500 8.500"},
        {"tab", "M2 12.500v-8a1 1 0 0 1 1-1h4.500l1 2.500H13a1 1 0 0 1 1 1v5.500a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1Z"},
        {"pin", "M9.800 1.800l4.400 4.400-1.200.6-2.400 2.400-.4 2.900L3.900 5.800l2.900-.4 2.400-2.400ZM6.900 9.100 2 14"},
        {"properties", "M10.800 1.900a3.500 3.500 0 0 0-3.300 4.800L2.300 11.900a1.300 1.300 0 0 0 1.800 1.800l5.200-5.200a3.500 3.500 0 0 0 4.600-4.300l-2 2-2-.2-.2-2 2-2a3.500 3.500 0 0 0-.9-.1Z"},
        {"path", "M3 3h10a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1ZM5 10.500l1.500-5M8 10.500h3"},
        {"zip", "M2 12.500v-9a1 1 0 0 1 1-1h3.500l1.500 2h5a1 1 0 0 1 1 1v7a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1ZM10 4.500v2M10 8v1M10 10.500v1"},
        {"terminal", "M3 3h10a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1ZM4.700 6l2 2-2 2M8.500 10.500H11"},
        {"undo", "M3 6h6.500a3.500 3.500 0 0 1 0 7H6M5.800 3 2.800 6l3 3"},
        {"restoreItem", "M8 13V6M5 8.500 8 5.500l3 3M3 3h10"},
        {"details", "M2.500 4h1M2.500 8h1M2.500 12h1M6 4h7.500M6 8h7.500M6 12h7.500"},
        {"icons", "M3 2.500h3.500V6H3ZM9.500 2.500H13V6H9.500ZM3 10h3.500v3.500H3ZM9.500 10H13v3.500H9.500Z"},
        {"check", "M3 8.500 6.500 12 13 4.500"},
        {"eject", "M3 10h10L8 4ZM3 12.500h10"},
        {"newFolder", "M8 12.500H3a1 1 0 0 1-1-1v-8a1 1 0 0 1 1-1h3.500l1.500 2h5a1 1 0 0 1 1 1V7M11.500 9v5M9 11.500h5"},
    };
    return h;
}

}

QIcon glyph(const char *name)
{
    static QHash<QByteArray, QIcon> cache;
    QIcon &i = cache[name];
    if (i.isNull()) {
        const QByteArray width = qstrcmp(name, "more") == 0 ? "2.2" : "1.1";
        i = QIcon(new SvgEngine("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><path fill='none' stroke='currentColor' stroke-width='" + width
                                + "' stroke-linecap='round' stroke-linejoin='round' d='" + glyphs().value(name) + "'/></svg>"));
    }
    return i;
}

