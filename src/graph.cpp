#include "graph.h"
#include "table.h"
#include "theme.h"
#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>
#include <cmath>

Graph::Graph(const QColor &c, bool mini, QWidget *parent) : QWidget(parent), colour(c), m_mini(mini) { setMinimumSize(mini ? QSize(60, 40) : QSize(90, 46)); }
void Graph::add(double a, double b)
{
    m_a << a; if (m_a.size() > POINTS + 1) m_a.removeFirst();
    if (b >= 0 || !m_b.isEmpty()) { m_b << std::max(0.0, b); if (m_b.size() > POINTS + 1) m_b.removeFirst(); }
    ++m_shift;
    if (isVisible()) update();
}
double Graph::top() const
{
    if (m_top > 0) return m_top;
    double t = 0;
    for (double v : m_a) t = std::max(t, v);
    for (double v : m_b) t = std::max(t, v);
    if (t < 12500) return 12500;                         // 100 Kbps: a quiet line should look quiet
    const double p = std::pow(10, std::floor(std::log10(t * 8)));
    for (double k : {1.0, 2.0, 5.0, 10.0}) if (t * 8 <= k * p) return k * p / 8;
    return t;
}
void Graph::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QFontMetrics fm(font());
    QRectF r = rect();
    if (!m_mini && !m_left.isEmpty()) {
        p.setPen(th().dim);
        p.drawText(QRectF(0, 0, width(), fm.height()), Qt::AlignLeft, m_left);
        p.drawText(QRectF(0, 0, width(), fm.height()), Qt::AlignRight, m_topText ? m_topText(top()) : m_right);
        r.setTop(fm.height() + 4);
    }
    r.adjust(.5, .5, -.5, -.5);
    QColor soft = colour; soft.setAlpha(th().dark ? 22 : 16);
    p.fillRect(r, th().content); p.fillRect(r, soft);
    QColor grid = colour; grid.setAlpha(45);
    if (!m_mini) {
        p.setPen(grid);
        const int rows = r.height() > 120 ? 10 : 4;
        for (int i = 1; i < rows; ++i) p.drawLine(QPointF(r.left(), r.top() + r.height() * i / rows), QPointF(r.right(), r.top() + r.height() * i / rows));
        const double step = r.width() / (POINTS / 3);
        for (double x = r.right() - std::fmod(m_shift * r.width() / POINTS, step); x > r.left(); x -= step) p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    }
    p.setRenderHint(QPainter::Antialiasing);
    const double t = top();
    auto line = [&](const QList<double> &v) {
        QPolygonF l;
        for (int i = 0; i < v.size(); ++i) l << QPointF(r.right() - (v.size() - 1 - i) * r.width() / POINTS, r.bottom() - std::min(1.0, v[i] / t) * r.height());
        return l;
    };
    p.setClipRect(r);
    if (m_a.size() > 1) {
        const QPolygonF l = line(m_a);
        QPolygonF area = l; area << QPointF(l.last().x(), r.bottom()) << QPointF(l.first().x(), r.bottom());
        QColor fill = colour; fill.setAlpha(60);
        QPainterPath path; path.addPolygon(area); p.fillPath(path, fill);
        p.setPen(QPen(colour, 1.4)); p.drawPolyline(l);
    }
    if (m_b.size() > 1) { p.setPen(QPen(colour, 1.2, Qt::DashLine)); p.drawPolyline(line(m_b)); }
    p.setClipping(false); p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(colour); p.setBrush(Qt::NoBrush); p.drawRect(r);
}

void Bar::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    double all = 0, x = .5; for (auto &a : parts) all += a.size;
    if (all <= 0) return;
    for (auto &a : parts) {
        const double w = (width() - 1) * a.size / all;
        QColor c = colour; c.setAlphaF(float(a.strength));
        p.fillRect(QRectF(x, .5, w, height() - 1), c); p.setPen(colour); p.drawRect(QRectF(x, .5, w, height() - 1)); x += w;
    }
}
bool Bar::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        auto *h = static_cast<QHelpEvent *>(e); double all = 0, x = 0; for (auto &a : parts) all += a.size;
        for (auto &a : parts) { x += width() * a.size / std::max(1.0, all); if (h->pos().x() <= x) { QToolTip::showText(h->globalPos(), a.name + ": " + fmtBytes(a.size), this); break; } }
        return true;
    }
    return QWidget::event(e);
}

void Stats::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    QFont big = font(); big.setPointSizeF(big.pointSizeF() * 1.5);
    const QFontMetrics fs(font()), fb(big);
    const int line = fs.height() + fb.height() + 12, leftW = std::max(250, int(width() * 0.5));
    int x = 0, y = 0;
    for (const Item &i : m_big) {
        const int w = std::max({fs.horizontalAdvance(i.label), fb.horizontalAdvance(i.value), 70}) + 22;
        if (x + w > leftW && x > 0) { x = 0; y += line; }
        const int in = i.mark.isValid() ? 8 : 0;
        if (in) p.fillRect(x, y + 3, 2, line - 14, i.mark);
        p.setPen(th().dim); p.setFont(font()); p.drawText(x + in, y + fs.ascent(), i.label);
        p.setPen(th().text); p.setFont(big); p.drawText(x + in, y + fs.height() + fb.ascent(), i.value);
        x += w + in;
    }
    const int bigEnd = y + line;
    p.setFont(font()); int labelW = 0;
    for (const Item &i : m_small) labelW = std::max(labelW, fs.horizontalAdvance(i.label));
    y = 0; x = leftW + 16;
    for (const Item &i : m_small) {
        p.setPen(th().dim); p.drawText(x, y + fs.ascent(), i.label);
        p.setPen(th().text); const int vx = x + labelW + 14; p.drawText(vx, y + fs.ascent(), fs.elidedText(i.value, Qt::ElideRight, width() - vx));
        y += fs.height() + 4;
    }
    const int need = std::max(y, bigEnd); if (need > minimumHeight()) const_cast<Stats *>(this)->setMinimumHeight(need);
}
QString Stats::text() const { QString t; for (auto &l : {m_big, m_small}) for (const Item &i : l) t += i.label + '\t' + i.value + '\n'; return t; }
