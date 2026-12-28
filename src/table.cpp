#include "table.h"
#include <functional>
#include "theme.h"
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QScrollBar>
#include <QStyledItemDelegate>

QString fmtBytes(double b)
{
    if (b < 1024 * 1024) return QStringLiteral("%1 KB").arg(b / 1024, 0, 'f', 0);
    if (b < 1024.0 * 1024 * 1024) return QStringLiteral("%1 MB").arg(b / 1048576, 0, 'f', 1);
    if (b < 1099511627776.0) return QStringLiteral("%1 GB").arg(b / 1073741824, 0, 'f', 1);
    return QStringLiteral("%1 TB").arg(b / 1099511627776.0, 0, 'f', 2);
}
QString fmtRate(double b)
{
    if (b <= 0) return QStringLiteral("0 MB/s");
    return b < 104857.6 ? QStringLiteral("%1 KB/s").arg(b / 1024, 0, 'f', b < 10240 ? 1 : 0) : QStringLiteral("%1 MB/s").arg(b / 1048576, 0, 'f', 1);
}
QString fmtBits(double b)
{
    const double k = b * 8 / 1000;
    if (k <= 0) return QStringLiteral("0 Mbps");
    return k < 100 ? QStringLiteral("%1 Kbps").arg(k, 0, 'f', k < 10 ? 1 : 0) : k < 1e6 ? QStringLiteral("%1 Mbps").arg(k / 1000, 0, 'f', 1) : QStringLiteral("%1 Gbps").arg(k / 1e6, 0, 'f', 2);
}
QString fmtPct(double p) { return p < 0.05 ? QStringLiteral("0%") : QStringLiteral("%1%").arg(p, 0, 'f', 1); }
QString fmtTime(double s) { const qint64 t = qint64(s); return QStringLiteral("%1:%2:%3").arg(t / 3600).arg(t / 60 % 60, 2, 10, QLatin1Char('0')).arg(t % 60, 2, 10, QLatin1Char('0')); }

QModelIndex TableModel::index(int r, int c, const QModelIndex &p) const
{
    const Node *n = node(p);
    return r >= 0 && c >= 0 && c < columns.size() && size_t(r) < n->kids.size() ? createIndex(r, c, n->kids[r].get()) : QModelIndex();
}
QModelIndex TableModel::parent(const QModelIndex &i) const
{
    Node *up = i.isValid() ? node(i)->up : nullptr;
    return !up || up == &m_root ? QModelIndex() : createIndex(up->at, 0, up);
}
int TableModel::rowCount(const QModelIndex &p) const { return p.column() > 0 ? 0 : int(node(p)->kids.size()); }
const Cell &TableModel::cell(const QModelIndex &i) const
{
    static const Cell none;
    const auto &c = node(i)->row.cells;
    return i.isValid() && i.column() < c.size() ? c[i.column()] : none;
}
QVariant TableModel::data(const QModelIndex &i, int role) const
{
    if (!i.isValid()) return {};
    const Row &r = node(i)->row;
    switch (role) {
    case Qt::DisplayRole: return cell(i).text;
    case Qt::ToolTipRole: return i.column() == 0 || !cell(i).isNum ? cell(i).text : QVariant();
    case Qt::DecorationRole: return i.column() == 0 && !r.icon.isNull() ? r.icon : QVariant();
    case Qt::TextAlignmentRole: return int((cell(i).isNum ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    case HeatRole: return cell(i).heat;
    case DataRole: return r.data;
    case KeyRole: return r.key;
    case RankRole: return r.rank;
    }
    return {};
}
QVariant TableModel::headerData(int s, Qt::Orientation, int role) const
{
    if (s < 0 || s >= columns.size()) return {};
    if (role == Qt::DisplayRole) return columns[s].title;
    if (role == TotalRole) return totals.value(s);
    return {};
}
void TableModel::sync(Node *n, const QList<Row> &rows, const QModelIndex &idx)
{
    QHash<QString, int> want;
    for (int i = 0; i < rows.size(); ++i) want.insert(rows[i].key, i);
    for (int i = int(n->kids.size()) - 1; i >= 0; --i) {
        if (want.contains(n->kids[i]->row.key)) continue;
        int first = i;
        while (first > 0 && !want.contains(n->kids[first - 1]->row.key)) --first;
        beginRemoveRows(idx, first, i);
        n->kids.erase(n->kids.begin() + first, n->kids.begin() + i + 1);
        for (size_t k = first; k < n->kids.size(); ++k) n->kids[k]->at = int(k);
        endRemoveRows();
        i = first;
    }
    QHash<QString, Node *> have;
    for (auto &k : n->kids) have.insert(k->row.key, k.get());
    QList<const Row *> fresh;
    auto put = [](Node *k, const Row &r) { k->row.icon = r.icon; k->row.cells = r.cells; k->row.data = r.data; k->row.rank = r.rank; k->row.key = r.key; };
    for (const Row &r : rows) {
        Node *k = have.value(r.key);
        if (!k) { if (want.value(r.key) == &r - rows.constData()) fresh << &r; continue; }
        put(k, r);
        sync(k, r.kids, createIndex(k->at, 0, k));
    }
    if (!n->kids.empty()) Q_EMIT dataChanged(index(0, 0, idx), index(int(n->kids.size()) - 1, columns.size() - 1, idx));
    if (fresh.isEmpty()) return;
    const int first = int(n->kids.size());
    beginInsertRows(idx, first, first + fresh.size() - 1);
    for (const Row *r : std::as_const(fresh)) {
        auto k = std::make_unique<Node>(); put(k.get(), *r); k->up = n; k->at = int(n->kids.size());
        n->kids.push_back(std::move(k));
    }
    endInsertRows();
    for (int i = 0; i < fresh.size(); ++i) if (!fresh[i]->kids.isEmpty()) { Node *k = n->kids[first + i].get(); sync(k, fresh[i]->kids, createIndex(k->at, 0, k)); }
}

bool TableFilter::lessThan(const QModelIndex &a, const QModelIndex &b) const
{
    auto *m = static_cast<TableModel *>(sourceModel());
    const int ra = a.data(TableModel::RankRole).toInt(), rb = b.data(TableModel::RankRole).toInt();
    if (ra >= 0 || rb >= 0) return sortOrder() == Qt::AscendingOrder ? ra < rb : ra > rb;
    const Cell &x = m->cell(a), &y = m->cell(b);
    if (x.isNum || y.isNum) { if (x.num != y.num) return x.num < y.num; }
    else if (const int c = QString::localeAwareCompare(x.text.toLower(), y.text.toLower())) return c < 0;
    // Equal: keep names in order whichever way it's sorted
    const int c = QString::localeAwareCompare(a.siblingAtColumn(0).data().toString().toLower(), b.siblingAtColumn(0).data().toString().toLower());
    if (c) return sortOrder() == Qt::AscendingOrder ? c < 0 : c > 0;
    return a.data(TableModel::KeyRole).toString() < b.data(TableModel::KeyRole).toString();
}
bool TableFilter::filterAcceptsRow(int row, const QModelIndex &parent) const
{
    if (text.isEmpty()) return true;
    auto *m = static_cast<TableModel *>(sourceModel());
    if (m->index(row, 0, parent).data(TableModel::RankRole).toInt() >= 0) return false;      // a heading shows only if something in it does
    for (int c = 0; c < m->columns.size(); ++c) {
        const Cell &x = m->cell(m->index(row, c, parent));
        if (m->columns[c].id == "pid" ? x.text == text : !x.isNum && x.text.contains(text, Qt::CaseInsensitive)) return true;
    }
    return false;
}

namespace {
class Paint : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &i) const override { return {QStyledItemDelegate::sizeHint(o, i).width(), 28}; }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &i) const override
    {
        p->save();
        const bool sel = opt.state & QStyle::State_Selected;
        const double heat = i.data(TableModel::HeatRole).toDouble();
        if (heat >= 0 && !sel) {
            QColor c = th().accent; c.setAlphaF(float((th().dark ? 0.05 : 0.07) + 0.45 * std::min(1.0, heat)));
            p->fillRect(opt.rect, c);
        }
        QRect r = opt.rect.adjusted(8, 0, -8, 0);
        const QVariant icon = i.data(Qt::DecorationRole);
        if (icon.isValid()) { icon.value<QIcon>().paint(p, QRect(r.left(), r.center().y() - 7, 16, 16)); r.setLeft(r.left() + 24); }
        QFont f = opt.font;
        if (i.data(TableModel::RankRole).toInt() >= 0) f.setBold(true);
        p->setFont(f);
        p->setPen(th().text);
        p->drawText(r, i.data(Qt::TextAlignmentRole).toInt() | Qt::TextSingleLine, QFontMetrics(f).elidedText(i.data().toString(), Qt::ElideRight, r.width()));
        p->restore();
    }
};
// The column titles, with the total for the whole computer above.
class Head : public QHeaderView
{
public:
    explicit Head(QWidget *p) : QHeaderView(Qt::Horizontal, p) { setSectionsClickable(true); setSectionsMovable(true); setHighlightSections(false); setStretchLastSection(false); setMinimumSectionSize(40); }
    QSize sizeHint() const override { return {QHeaderView::sizeHint().width(), tall() ? 50 : 30}; }
protected:
    bool tall() const { auto *f = qobject_cast<QSortFilterProxyModel *>(model()); return f && !static_cast<TableModel *>(f->sourceModel())->totals.isEmpty(); }
    void paintSection(QPainter *p, const QRect &r, int s) const override
    {
        p->save();
        const bool over = rect().contains(mapFromGlobal(QCursor::pos())) && logicalIndexAt(mapFromGlobal(QCursor::pos())) == s;
        p->fillRect(r, over ? th().hover : th().content);
        p->setPen(th().border); p->drawLine(r.topRight(), r.bottomRight()); p->drawLine(r.bottomLeft(), r.bottomRight());
        const QString total = model()->headerData(s, orientation(), TableModel::TotalRole).toString(), title = model()->headerData(s, orientation()).toString();
        QRect t = r.adjusted(8, 4, -8, -5);
        const bool right = !total.isEmpty();
        if (right) { QFont f = font(); f.setPointSizeF(f.pointSizeF() * 1.25); p->setFont(f); p->setPen(th().text); p->drawText(t, Qt::AlignRight | Qt::AlignTop, total); p->setFont(font()); }
        p->setPen(right ? th().dim : th().text);
        p->drawText(t, (right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignBottom, p->fontMetrics().elidedText(title, Qt::ElideRight, t.width()));
        if (isSortIndicatorShown() && sortIndicatorSection() == s) glyph(sortIndicatorOrder() == Qt::DescendingOrder ? "down" : "rise").paint(p, QRect(right ? r.left() + 5 : r.right() - 17, r.bottom() - 18, 11, 11));
        p->restore();
    }
};
}

Table::Table(const QString &name, QList<Column> columns, QWidget *parent) : QTreeView(parent), m_name(name)
{
    model = new TableModel(std::move(columns), this);
    filter = new TableFilter(this);
    filter->setSourceModel(model);
    filter->setRecursiveFilteringEnabled(true);
    filter->setAutoAcceptChildRows(true);
    filter->setDynamicSortFilter(false);
    setModel(filter);
    auto *h = new Head(this);
    setHeader(h);
    h->setSortIndicatorShown(true);
    h->setContextMenuPolicy(Qt::CustomContextMenu);
    setItemDelegate(new Paint(this));
    setUniformRowHeights(true);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setAllColumnsShowFocus(false);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setIndentation(20);
    QSettings s;
    for (int i = 0; i < model->columns.size(); ++i) { setColumnWidth(i, model->columns[i].width); setColumnHidden(i, !model->columns[i].shown); }
    h->setSortIndicator(s.value("sort/" + m_name).toInt(), s.value("sortDown/" + m_name).toBool() ? Qt::DescendingOrder : Qt::AscendingOrder);
    if (s.value("columns/" + m_name + "/count").toInt() == model->columns.size()) h->restoreState(s.value("columns/" + m_name + "/state").toByteArray());
    h->setSectionsClickable(true); h->setSectionsMovable(true); h->setSortIndicatorShown(true);      // last: setHeader() and restoreState() can both turn these off
    connect(h, &QHeaderView::sortIndicatorChanged, this, [this](int c, Qt::SortOrder o) { filter->sort(c, o); });
    // First click on a number shows the biggest at the top, as in Windows; clicking again turns it round.
    connect(h, &QHeaderView::sectionClicked, this, [this, h, last = h->sortIndicatorSection(), order = h->sortIndicatorOrder()](int c) mutable {
        std::function<bool(const QModelIndex &)> number = [&](const QModelIndex &up) {
            for (int i = 0; i < model->rowCount(up); ++i) { const QModelIndex x = model->index(i, 0, up); if (model->cell(x.siblingAtColumn(c)).isNum || number(x)) return true; }
            return false;
        };
        if (c == last) order = order == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
        else order = number({}) ? Qt::DescendingOrder : Qt::AscendingOrder;
        last = c;
        h->setSortIndicator(c, order);
        Q_EMIT sorted();
        verticalScrollBar()->setValue(0);
    });
    connect(h, &QWidget::customContextMenuRequested, this, [this, h](const QPoint &at) {
        QMenu m;
        for (int i = 1; i < model->columns.size(); ++i) {
            auto *a = m.addAction(model->columns[i].title); a->setCheckable(true); a->setChecked(!isColumnHidden(i));
            connect(a, &QAction::toggled, this, [this, i](bool on) { setColumnHidden(i, !on); if (on && columnWidth(i) < 20) setColumnWidth(i, model->columns[i].width); fit(); });
        }
        m.exec(h->mapToGlobal(at));
    });
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) { if (indexAt(at).isValid()) Q_EMIT menuAsked(viewport()->mapToGlobal(at)); });
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, &Table::changed);
    auto shut = [this](const QModelIndex &i, bool on) { if (i.data(TableModel::RankRole).toInt() >= 0) setProperty(("shut/" + i.data(TableModel::KeyRole).toString()).toUtf8(), on); };
    connect(this, &QTreeView::collapsed, this, [shut](const QModelIndex &i) { shut(i, true); });
    connect(this, &QTreeView::expanded, this, [shut](const QModelIndex &i) { shut(i, false); });
}
Table::~Table()
{
    QSettings s;
    s.setValue("columns/" + m_name + "/state", header()->saveState());
    s.setValue("columns/" + m_name + "/count", model->columns.size());
    s.setValue("sort/" + m_name, header()->sortIndicatorSection());
    s.setValue("sortDown/" + m_name, header()->sortIndicatorOrder() == Qt::DescendingOrder);
}
void Table::setRows(const QList<Row> &rows)
{
    const int y = verticalScrollBar()->value();
    model->setRows(rows);
    filter->sort(header()->sortIndicatorSection(), header()->sortIndicatorOrder());
    if (headings || !filter->text.isEmpty())
        for (int i = 0; i < filter->rowCount(); ++i) {
            const QModelIndex x = filter->index(i, 0);
            if (headings && x.data(TableModel::RankRole).toInt() < 0) continue;      // one mixed list
            if (headings) setFirstColumnSpanned(i, {}, true);
            if (headings && !x.data(TableModel::KeyRole).toString().isEmpty() && !property(("shut/" + x.data(TableModel::KeyRole).toString()).toUtf8()).toBool()) setExpanded(x, true);
        }
    verticalScrollBar()->setValue(y);
}
void Table::fit()
{
    if (!fits) return;
    const int full = model->columns[1].width; if (!isColumnHidden(1) && columnWidth(1) < full) setColumnWidth(1, full);
    int rest = 0; for (int i = 1; i < model->columns.size(); ++i) if (!isColumnHidden(i)) rest += columnWidth(i);
    if (const int over = rest + 180 - viewport()->width(); over > 0 && !isColumnHidden(1)) { const int was = columnWidth(1), now = std::max(60, was - over); setColumnWidth(1, now); rest -= was - now; }     // then Status
    setColumnWidth(0, std::max(180, viewport()->width() - rest));
}
void Table::setFilter(const QString &t)
{
    filter->text = t.trimmed();
    filter->refilter();
    filter->sort(header()->sortIndicatorSection(), header()->sortIndicatorOrder());
    if (headings) for (int i = 0; i < filter->rowCount(); ++i) if (filter->index(i, 0).data(TableModel::RankRole).toInt() >= 0) { setFirstColumnSpanned(i, {}, true); setExpanded(filter->index(i, 0), true); }
}
QList<QVariant> Table::chosen() const
{
    QList<QVariant> l;
    for (const QModelIndex &i : selectionModel()->selectedRows()) l << i.data(TableModel::DataRole);
    return l;
}
QVariant Table::current() const { const auto l = chosen(); return l.isEmpty() ? QVariant() : l.first(); }
void Table::choose(const QString &key)
{
    const auto l = filter->match(filter->index(0, 0), TableModel::KeyRole, key, 1, Qt::MatchExactly | Qt::MatchRecursive);
    if (l.isEmpty()) return;
    selectionModel()->setCurrentIndex(l[0], QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    scrollTo(l[0], QAbstractItemView::PositionAtCenter);
    setFocus();
}
void Table::copyRows() const
{
    QStringList out;
    for (const QModelIndex &i : selectionModel()->selectedRows()) {
        QStringList c;
        for (int v = 0; v < header()->count(); ++v) if (const int s = header()->logicalIndex(v); !isColumnHidden(s)) c << i.siblingAtColumn(s).data().toString();
        out << c.join('\t');
    }
    if (!out.isEmpty()) QApplication::clipboard()->setText(out.join('\n'));
}
void Table::keyPressEvent(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Copy)) return copyRows();
    if (e->key() == Qt::Key_Menu && currentIndex().isValid()) { Q_EMIT menuAsked(viewport()->mapToGlobal(visualRect(currentIndex()).center())); return; }
    QTreeView::keyPressEvent(e);
}
void Table::drawRow(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const
{
    if (selectionModel()->isRowSelected(i.row(), i.parent())) p->fillRect(o.rect, hasFocus() ? th().selected : th().selectedIdle);
    else if (viewport()->underMouse() && o.rect.contains(viewport()->mapFromGlobal(QCursor::pos()))) p->fillRect(o.rect, th().hover);
    QTreeView::drawRow(p, o, i);
}
void Table::drawBranches(QPainter *p, const QRect &r, const QModelIndex &i) const
{
    if (!i.model()->hasChildren(i)) return;
    const QRect box(r.right() - 16, r.center().y() - 6, 13, 13);
    glyph(isExpanded(i) ? "down" : "chevron").paint(p, box);
}
