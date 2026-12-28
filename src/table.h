// The lists: a tree that's updated in place every second, keeping what's selected, open and scrolled to.
#pragma once
#include <QAbstractItemModel>
#include <QHeaderView>
#include <QIcon>
#include <QSortFilterProxyModel>
#include <QTreeView>
#include <memory>

struct Cell {
    QString text; double num = 0; double heat = -1;      // heat: 0 to 1 tints the cell
    bool isNum = false;
    Cell(const QString &t = {}) : text(t) {}
    Cell(const QString &t, double n, double h = -1) : text(t), num(n), heat(h), isNum(true) {}
};
struct Row {
    QString key; QIcon icon; QList<Cell> cells; QList<Row> kids;
    QVariant data;                                       // whatever the page needs to act on it
    int rank = -1;                                       // set on headings: they keep this order however the list is sorted
};
struct Column { QString id, title; int width = 90; bool shown = true; };

class TableModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    explicit TableModel(QList<Column> columns, QObject *parent) : QAbstractItemModel(parent), columns(std::move(columns)) {}
    enum { HeatRole = Qt::UserRole, DataRole, KeyRole, RankRole, TotalRole };
    void setRows(const QList<Row> &rows) { sync(&m_root, rows, {}); }
    QModelIndex index(int r, int c, const QModelIndex &p = {}) const override;
    QModelIndex parent(const QModelIndex &i) const override;
    int rowCount(const QModelIndex &p = {}) const override;
    int columnCount(const QModelIndex & = {}) const override { return columns.size(); }
    QVariant data(const QModelIndex &i, int role) const override;
    QVariant headerData(int s, Qt::Orientation o, int role) const override;
    const Cell &cell(const QModelIndex &i) const;
    void setTotals(const QStringList &t) { if (t != totals) { totals = t; Q_EMIT headerDataChanged(Qt::Horizontal, 0, columns.size() - 1); } }
    QList<Column> columns;
    QStringList totals;

private:
    struct Node { Row row; Node *up = nullptr; std::vector<std::unique_ptr<Node>> kids; int at = 0; };
    void sync(Node *n, const QList<Row> &rows, const QModelIndex &idx);
    Node *node(const QModelIndex &i) const { return i.isValid() ? static_cast<Node *>(i.internalPointer()) : const_cast<Node *>(&m_root); }
    Node m_root;
};

class TableFilter : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    QString text;
    void refilter() { beginFilterChange(); endFilterChange(); }
protected:
    bool lessThan(const QModelIndex &a, const QModelIndex &b) const override;
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;
};

class Table : public QTreeView
{
    Q_OBJECT
public:
    Table(const QString &name, QList<Column> columns, QWidget *parent = nullptr);
    ~Table() override;
    void setRows(const QList<Row> &rows);
    void setFilter(const QString &t);
    QList<QVariant> chosen() const;                       // the data of each selected row
    QVariant current() const;
    void choose(const QString &key);                      // selects the row with this key and scrolls to it
    void copyRows() const;
    TableModel *model;
    TableFilter *filter;
    bool headings = false;
    bool fits = false;                                   // the first column gives way, so the rest can be seen
    void fit();
Q_SIGNALS:
    void menuAsked(const QPoint &where);
    void sorted();                                       // a header was clicked
    void changed();                                      // the selection
protected:
    void keyPressEvent(QKeyEvent *e) override;
    void resizeEvent(QResizeEvent *e) override { QTreeView::resizeEvent(e); fit(); }
    void drawRow(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override;
    void drawBranches(QPainter *p, const QRect &r, const QModelIndex &i) const override;
private:
    QString m_name;
};

QString fmtBytes(double b);                              // "12.3 MB"
QString fmtRate(double b);                               // "1.2 MB/s"
QString fmtBits(double bytesPerSecond);                  // "3.4 Mbps"
QString fmtPct(double p);
QString fmtTime(double seconds);                         // "1:02:03"
