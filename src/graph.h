// The moving graphs on the Performance page.
#pragma once
#include <QList>
#include <QWidget>
#include <functional>

class Graph : public QWidget
{
    Q_OBJECT
public:
    explicit Graph(const QColor &colour, bool mini = false, QWidget *parent = nullptr);
    void add(double main, double second = -1);           // second: a dashed line, such as "send"
    void setTop(double top) { m_top = top; }              // 0 follows the highest point
    void setLabels(const QString &left, const QString &right) { m_left = left; m_right = right; setProperty("label", left); update(); }
    void setTopText(std::function<QString(double)> f) { m_topText = std::move(f); }
    void clear() { m_a.clear(); m_b.clear(); update(); }
    double top() const;
    QColor colour;
    static constexpr int POINTS = 60;
Q_SIGNALS:
    void doubleClicked();
protected:
    void paintEvent(QPaintEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override { Q_EMIT doubleClicked(); }
private:
    QList<double> m_a, m_b;
    double m_top = 100; bool m_mini; int m_shift = 0;
    QString m_left, m_right; std::function<QString(double)> m_topText;
};

class Bar : public QWidget                               // memory, split into what it's used for
{
public:
    struct Part { QString name; double size; double strength; };
    using QWidget::QWidget;
    QColor colour; QList<Part> parts;
    void set(const QList<Part> &p) { parts = p; update(); }
protected:
    void paintEvent(QPaintEvent *) override;
    bool event(QEvent *e) override;
};

class Stats : public QWidget                             // the figures under a graph
{
public:
    explicit Stats(QWidget *parent = nullptr) : QWidget(parent) { setMinimumHeight(170); }
    struct Item { QString label, value; QColor mark = {}; };
    void set(const QList<Item> &big, const QList<Item> &small) { m_big = big; m_small = small; update(); }
    QString text() const;
protected:
    void paintEvent(QPaintEvent *) override;
private:
    QList<Item> m_big, m_small;
};
