#pragma once
#include "actions.h"
#include "apps.h"
#include "graph.h"
#include "table.h"
#include <QAction>
#include <QPointer>
#include <QWidget>

class QButtonGroup; class QCheckBox; class QLabel; class QMenu; class QScrollArea; class QStackedWidget; class QVBoxLayout; class QGridLayout;

struct Context {                                         // what every page can see
    Snap snap; QList<App> apps; Windows *windows = nullptr; History *history = nullptr;
    std::function<void(const QString &page, const QString &key)> go;
    std::function<void()> used;                          // a window was switched to
    const Proc *proc(int pid) const { for (const Proc &p : snap->procs) if (p.pid == pid) return &p; return nullptr; }
};
struct Ref { enum Kind { None, Group, One, Window } kind = None; QList<int> pids; int main = 0; QString window, name; };
Q_DECLARE_METATYPE(Ref)
Q_DECLARE_METATYPE(Service)
Q_DECLARE_METATYPE(Startup)

class Page : public QWidget
{
    Q_OBJECT
public:
    Page(const QString &id, const QString &title, const char *icon, Context *c) : id(id), title(title), icon(icon), c(c) { setObjectName("page"); }
    virtual void tick() {}                               // every reading, seen or not
    virtual void refresh() {}                            // every reading while it's on screen, and when it's opened
    virtual void search(const QString &) {}
    QAction *button(const QString &text, const char *glyph, std::function<void()> f);
    QString id, title; const char *icon; Context *c;
    QList<QAction *> buttons;
    Table *table = nullptr;
protected:
    void fill(QWidget *w);
    void processMenu(QMenu &m, const QList<Ref> &r, bool details);
    QList<Target> targets(const QList<Ref> &r) const;
    void endChosen();
    void efficiencyChosen();
    QList<Ref> refs() const { QList<Ref> l; for (auto &v : table->chosen()) if (auto r = v.value<Ref>(); r.kind) l << r; return l; }
    Row procRow(const Proc &p) const;                    // as on the Processes page
    QList<Cell> useCells(double cpu, double mem, double disk, double net, double gpu, bool diskKnown = true) const;
    QString stateText(const Proc &p) const;
    QList<Cell> powerCells(const QString &key, double cpu, double gpu, double disk) const;     // an estimate, now and over the last few minutes
    void useMenu(QMenu &m);                              // values or percentages, open and close all
};

class ProcessesPage : public Page { Q_OBJECT public: explicit ProcessesPage(Context *c); void refresh() override; void search(const QString &t) override { table->setFilter(t); } };
class UsersPage : public Page { Q_OBJECT public: explicit UsersPage(Context *c); void refresh() override; void search(const QString &t) override { table->setFilter(t); } private: QHash<QString, QStringList> m_sessions; QElapsedTimer m_age; };
class DetailsPage : public Page { Q_OBJECT public: explicit DetailsPage(Context *c); void refresh() override; void search(const QString &t) override { table->setFilter(t); } };
class HistoryPage : public Page { Q_OBJECT public: explicit HistoryPage(Context *c); void refresh() override; void search(const QString &t) override { table->setFilter(t); } private: QLabel *m_since; };
class StartupPage : public Page { Q_OBJECT public: explicit StartupPage(Context *c); void showEvent(QShowEvent *) override { load(); } void refresh() override { if (!m_age.isValid() || m_age.elapsed() > 10000) load(); } void load(); void search(const QString &t) override { table->setFilter(t); } private: void change(bool on); QLabel *m_bios; QElapsedTimer m_age; };
class ServicesPage : public Page {
    Q_OBJECT
public:
    explicit ServicesPage(Context *c); void showEvent(QShowEvent *) override { load(); } void refresh() override; void load(); void search(const QString &t) override { table->setFilter(t); }
private:
    void act(const QString &verb); void logs(); QElapsedTimer m_age; bool m_busy = false;
};
class PerformancePage : public Page {
    Q_OBJECT
public:
    explicit PerformancePage(Context *c);
    void tick() override; void refresh() override;
    void open(const QString &what);                      // "cpu", "memory", "disk-nvme0n1", ...
    void copy() const;
Q_SIGNALS:
    void smallAsked();                                   // double click: just the graph
public:
    void setSmall(bool on);
private:
    struct View;
    View *view(const QString &key, const QString &title, const QColor &colour);
    void cpuMode(int m);
    QHash<QString, View *> m_views; QStringList m_order; QString m_now;
    QWidget *m_side; QVBoxLayout *m_list; QStackedWidget *m_stack; QScrollArea *m_scroll;
    QStackedWidget *m_cpuStack = nullptr; QList<Graph *> m_cores; int m_kernelTimes = 0;
    QHash<QString, QString> m_fixed; QElapsedTimer m_slow; QHash<QString, QStringList> m_net;
    void slowFacts();
    void netDetails();
};
class SettingsPage : public Page { Q_OBJECT public: explicit SettingsPage(Context *c); Q_SIGNALS: void changed(const QString &key); private: void showEvent(QShowEvent *) override; QCheckBox *m_background = nullptr; };
