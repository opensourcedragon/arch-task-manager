#include "pages.h"
#include "theme.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <unistd.h>
#include <cmath>
#include <functional>
#include <QDateTime>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <pwd.h>
#include <sched.h>

static QString recorderUnit();

QAction *Page::button(const QString &text, const char *g, std::function<void()> f)
{
    auto *a = new QAction(glyph(g), text, this);
    connect(a, &QAction::triggered, this, std::move(f));
    buttons << a;
    return a;
}
void Page::fill(QWidget *w) { auto *v = new QVBoxLayout(this); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(0); v->addWidget(w); }

static QString userName(int uid)
{
    static QHash<int, QString> h;
    if (!h.contains(uid)) { const passwd *p = ::getpwuid(uid_t(uid)); h[uid] = p ? QString::fromLocal8Bit(p->pw_name) : QString::number(uid); }
    return h[uid];
}
QString Page::stateText(const Proc &p) const
{
    if (p.state == 'T' || p.state == 't') return "Suspended";
    if (p.state == 'Z') return "Ended";
    if (p.policy == SCHED_IDLE) return "Efficiency mode";
    return {};
}
QList<Cell> Page::useCells(double cpu, double mem, double disk, double net, double gpu, bool known) const
{
    const Snapshot &s = *c->snap;
    const double total = std::max(1.0, double(s.mem.value("MemTotal")));
    static const Snapshot *of = nullptr; static double at = -1, all = 0, active = 0; static bool memPc = false, diskPc = false;
    if (of != &s || at != s.uptime) {
        of = &s; at = s.uptime; all = active = 0; for (const Proc &p : s.procs) all += p.disk; for (const Disk &d : s.disks) active = std::max(active, d.active);
    }
    const QSettings set; memPc = set.value("memoryPercent").toBool(); diskPc = set.value("diskPercent").toBool();
    return {{fmtPct(cpu), cpu, cpu / 60}, {memPc ? fmtPct(100 * mem / total) : fmtBytes(mem), mem, mem / total * 4}, {!known ? QStringLiteral("–") : diskPc ? fmtPct(all > 0 ? active * disk / all : 0) : fmtRate(disk), disk, disk / 60e6}, {fmtBits(net), net, net / 8e6}, {fmtPct(gpu), gpu, gpu / 80}};
}
QList<Cell> Page::powerCells(const QString &key, double cpu, double gpu, double disk) const
{
    struct Past { double mean = 0, at = 0; }; static QHash<QString, Past> past;
    const double score = cpu + gpu + disk / 50e6, now = c->snap->uptime;
    if (past.size() > 6000) past.clear();
    Past &p = past[key];
    if (p.at == 0 || now < p.at) p = {score, now};
    else if (now > p.at) { p.mean += (score - p.mean) * (1 - std::exp((p.at - now) / 60)); p.at = now; }
    auto say = [](double x) { return x < 1 ? "Very low" : x < 5 ? "Low" : x < 15 ? "Moderate" : x < 40 ? "High" : "Very high"; };
    return {{say(score), score, score / 60}, {say(p.mean), p.mean, p.mean / 60}};
}
void Page::useMenu(QMenu &m)
{
    auto *v = m.addMenu("Resource values");
    for (const auto &[key, name] : std::initializer_list<std::pair<const char *, const char *>>{{"memoryPercent", "Memory"}, {"diskPercent", "Disk"}}) {
        auto *w = v->addMenu(name); const bool pc = QSettings().value(key).toBool();
        for (bool on : {true, false}) { auto *a = w->addAction(on ? "Percents" : "Values"); a->setCheckable(true); a->setChecked(on == pc); connect(a, &QAction::triggered, this, [this, k = QString(key), on] { QSettings().setValue(k, on); refresh(); }); }
    }
    connect(m.addAction("Expand all"), &QAction::triggered, this, [this] { table->expandAll(); });
    connect(m.addAction("Collapse all"), &QAction::triggered, this, [this] {
        std::function<void(const QModelIndex &)> shut = [&](const QModelIndex &up) { for (int i = 0; i < table->filter->rowCount(up); ++i) { const QModelIndex x = table->filter->index(i, 0, up); if (x.data(TableModel::RankRole).toInt() >= 0) shut(x); else table->collapse(x); } };
        shut({});
    });
}
static QString engineName(const QString &e)
{
    static const QHash<QString, QString> n = {{"gfx", "3D"}, {"render", "3D"}, {"compute", "Compute"}, {"dma", "Copy"}, {"copy", "Copy"}, {"dec", "Video decode"}, {"video", "Video"}, {"enc", "Video encode"}, {"enc_1", "Video encode"}, {"jpeg", "JPEG decode"}, {"vpe", "Video processing"}};
    return e.isEmpty() ? QString() : n.value(e, e);
}
Row Page::procRow(const Proc &p) const
{
    Row r; r.key = QStringLiteral("p%1.%2").arg(p.pid).arg(p.start);
    const QString n = programName(p);
    r.icon = p.kernel ? glyph("services") : appIcon(n);
    r.cells << Cell(friendlyName(p)) << Cell(stateText(p));
    r.cells << useCells(p.cpu, p.mem, p.disk, p.net, p.gpu, p.ioKnown);
    r.cells << Cell(engineName(p.engine)) << Cell(QString::number(p.pid), p.pid) << Cell(n) << Cell(p.cmd.join(' ').left(300)) << Cell(QString("Process"));
    r.cells << powerCells(r.key, p.cpu, p.gpu, p.disk);
    r.data = QVariant::fromValue(Ref{Ref::One, {p.pid}, p.pid, {}, n});
    return r;
}
static QList<Column> useColumns(const QString &first) { return {{"name", first, 330}, {"status", "Status", 120}, {"cpu", "CPU", 88}, {"memory", "Memory", 100}, {"disk", "Disk", 96}, {"net", "Network", 96}, {"gpu", "GPU", 78}, {"engine", "GPU engine", 100, false}, {"pid", "PID", 80, false}, {"program", "Process name", 170, false}, {"command", "Command line", 340, false}, {"type", "Type", 130, false}, {"power", "Power usage", 110, false}, {"trend", "Power usage trend", 140, false}}; }

QList<Target> Page::targets(const QList<Ref> &refs) const
{
    QList<Target> t; QSet<int> seen;
    for (const Ref &r : refs) for (int pid : r.pids) if (!seen.contains(pid)) if (const Proc *p = c->proc(pid); p && !p->kernel) { seen.insert(pid); t << Target{pid, p->start, programName(*p)}; }
    return t;
}
void Page::endChosen()
{
    QList<Ref> r = refs();
    for (const Ref &x : r) if (x.kind == Ref::Window) c->windows->close(x.window);
    r.removeIf([](const Ref &x) { return x.kind == Ref::Window; });
    const QList<Target> t = targets(r);
    if (!t.isEmpty() && act::confirmEnd(this, t, r.size() == 1 ? r[0].name : QStringLiteral("%1 tasks").arg(r.size()))) act::end(this, t);
}
void Page::efficiencyChosen()
{
    const auto t = targets(refs());
    if (t.isEmpty()) return;
    const Proc *p = c->proc(t[0].pid);
    act::setEfficiency(this, t, p && p->policy != SCHED_IDLE);
}
static QList<int> withChildren(const Snapshot &s, int pid)
{
    QList<int> all{pid};
    for (int i = 0; i < all.size(); ++i) for (const Proc &p : s.procs) if (p.ppid == all[i] && !all.contains(p.pid)) all << p.pid;
    return all;
}

void Page::processMenu(QMenu &m, const QList<Ref> &r, bool details)
{
    if (r.isEmpty()) return;
    const Ref one = r[0];
    const Proc *p = c->proc(one.main);
    if (one.kind == Ref::Window) {
        connect(m.addAction("Switch to"), &QAction::triggered, this, [this, one] { c->windows->activate(one.window); if (c->used) c->used(); });
        connect(m.addAction(glyph("close"), "Close window"), &QAction::triggered, this, [this, one] { c->windows->close(one.window); });
        return;
    }
    const QList<Target> t = targets(r);
    const bool single = r.size() == 1 && p;
    if (!details && single && one.kind == Ref::Group) {
        const QModelIndex i = table->currentIndex().siblingAtColumn(0);
        if (table->filter->hasChildren(i)) { connect(m.addAction(table->isExpanded(i) ? "Collapse" : "Expand"), &QAction::triggered, this, [this, i = QPersistentModelIndex(i)] { table->setExpanded(i, !table->isExpanded(i)); }); m.addSeparator(); }
        for (const App &a : std::as_const(c->apps)) if (a.main == one.main && a.wins.size() == 1) connect(m.addAction("Switch to"), &QAction::triggered, this, [this, id = a.wins[0].id] { c->windows->activate(id); if (c->used) c->used(); });
    }
    auto *end = m.addAction(glyph("end"), "End task"); end->setEnabled(!t.isEmpty());
    connect(end, &QAction::triggered, this, [this] { endChosen(); });
    if (single && !p->kernel) {
        if (programName(*p) == "plasmashell") connect(m.addAction(glyph("refresh"), "Restart"), &QAction::triggered, this, [this] { act::command(this, "systemctl", {"--user", "restart", "plasma-plasmashell.service"}); });
        if (details) connect(m.addAction("End process tree"), &QAction::triggered, this, [this, one] {
            Ref all = one; all.pids = withChildren(*c->snap, one.main); const auto t = targets({all});
            if (QMessageBox::question(this, "End process tree?", QStringLiteral("End “%1” and the %2 processes it started?").arg(one.name).arg(t.size() - 1)) == QMessageBox::Yes && act::confirmEnd(this, t, one.name)) act::end(this, t);
        });
    }
    auto *kill = m.addAction("End now, without saving"); kill->setEnabled(!t.isEmpty());
    connect(kill, &QAction::triggered, this, [this, t, one] { if (act::confirmEnd(this, t, one.name)) act::end(this, t, true); });
    m.addSeparator();
    const bool stopped = p && (p->state == 'T' || p->state == 't'), eff = p && p->policy == SCHED_IDLE;
    auto *sus = m.addAction(stopped ? "Resume" : "Suspend"); sus->setEnabled(!t.isEmpty());
    connect(sus, &QAction::triggered, this, [this, t, stopped] { if (stopped || act::confirmEnd(this, t, "(suspend) " + t[0].name)) act::suspend(this, t, !stopped); });
    auto *e = m.addAction(glyph("leaf"), "Efficiency mode"); e->setCheckable(true); e->setChecked(eff); e->setEnabled(!t.isEmpty());
    connect(e, &QAction::triggered, this, [this, t, eff] { act::setEfficiency(this, t, !eff); });
    auto *prio = m.addMenu("Set priority"); prio->setEnabled(!t.isEmpty());
    for (const auto &[n, v] : std::initializer_list<std::pair<const char *, int>>{{"Realtime (needs your password)", -20}, {"High", -10}, {"Above normal", -5}, {"Normal", 0}, {"Below normal", 5}, {"Low", 15}}) {
        auto *a = prio->addAction(n); a->setCheckable(true); a->setChecked(p && p->nice == v);
        connect(a, &QAction::triggered, this, [this, t, v] {
            if (v == -20 && QMessageBox::warning(this, "Realtime priority", "At this priority a busy program can make the whole computer stop responding.\n\nCarry on?", QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
            act::setNice(this, t, v);
        });
    }
    if (single && !p->kernel) {
        const Target x{p->pid, p->start, programName(*p)}; const Proc copy = *p;
        connect(m.addAction("Set affinity…"), &QAction::triggered, this, [this, x] { act::affinity(this, x); });
        m.addSeparator();
        connect(m.addAction("See what it's waiting for"), &QAction::triggered, this, [this, x] { act::waits(this, x); });
        connect(m.addAction("Create memory dump file…"), &QAction::triggered, this, [this, x] { act::dump(this, x); });
        m.addSeparator();
        if (!details) connect(m.addAction(glyph("details"), "Go to details"), &QAction::triggered, this, [this, x] { c->go("details", QStringLiteral("p%1.%2").arg(x.pid).arg(x.start)); });
        if (const QString u = unitOf(copy.cgroup); u.endsWith(".service")) connect(m.addAction(glyph("services"), "Go to service"), &QAction::triggered, this, [this, u, copy] { c->go("services", (copy.cgroup.startsWith("/user.slice") && !u.startsWith("user@") ? "u:" : "s:") + u); });
        auto *loc = m.addAction(glyph("open"), "Open file location"); loc->setEnabled(!copy.exe.isEmpty());
        connect(loc, &QAction::triggered, this, [copy] { act::openLocation(copy); });
        connect(m.addAction(glyph("search"), "Search online"), &QAction::triggered, this, [copy] { act::searchOnline(programName(copy)); });
        connect(m.addAction(glyph("properties"), "Properties"), &QAction::triggered, this, [this, copy] { act::properties(this, copy); });
    }
    m.addSeparator();
    if (!details) useMenu(m);
    connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { table->copyRows(); });
}

// ---- Processes

static void enableFor(Table *t, QAction *end, QAction *eff)
{
    auto f = [=] {
        bool any = false, window = false;
        for (auto &v : t->chosen()) { const auto k = v.value<Ref>().kind; any |= k != Ref::None; window |= k == Ref::Window; }
        end->setEnabled(any); if (eff) eff->setEnabled(any && !window);
    };
    QObject::connect(t, &Table::changed, end, f); f();
}

static QStringList totals(const Snapshot &s)             // over the columns
{
    double disk = 0, net = 0, gpu = 0;
    for (const Disk &d : s.disks) disk = std::max(disk, d.active);
    for (const Net &n : s.nets) net += n.rx + n.tx;
    for (const Gpu &g : s.gpus) gpu = std::max(gpu, g.busy);
    const auto pc = [](double v) { return QStringLiteral("%1%").arg(qRound(v)); };
    return {{}, {}, pc(s.cpu), pc(100 * s.memUsed() / std::max(1.0, double(s.mem.value("MemTotal")))), pc(disk), fmtBits(net), pc(gpu)};
}

ProcessesPage::ProcessesPage(Context *c) : Page("processes", "Processes", "processes", c)
{
    table = new Table("processes", useColumns("Name")); table->headings = true; table->fits = true; table->setAccessibleName("Processes");
    fill(table);
    button("Run new task", "new", [this] { act::runDialog(this); });
    auto *end = button("End task", "end", [this] { endChosen(); });
    auto *eff = button("Efficiency mode", "leaf", [this] { efficiencyChosen(); });
    enableFor(table, end, eff);
    connect(table, &Table::sorted, this, [this] {        // the rows move in or out of their groups, so choose the same one again
        const QString was = table->chosen().isEmpty() ? QString() : table->currentIndex().siblingAtColumn(0).data(TableModel::KeyRole).toString();
        refresh();
        if (!was.isEmpty()) table->choose(was);
    });
    connect(table, &Table::menuAsked, this, [this](const QPoint &at) { QMenu m; processMenu(m, refs(), false); if (!m.isEmpty()) m.exec(at); });
    connect(table, &QTreeView::doubleClicked, this, [this](const QModelIndex &i) { if (const Ref r = i.data(TableModel::DataRole).value<Ref>(); r.kind == Ref::Window) { this->c->windows->activate(r.window); if (this->c->used) this->c->used(); } });
}
void ProcessesPage::refresh()
{
    const Snapshot &s = *c->snap;
    Row heads[3]; const char *names[3] = {"Apps", "Background processes", "System processes"};
    for (int k = 0; k < 3; ++k) { heads[k].key = names[k]; heads[k].rank = k; }
    for (const App &a : std::as_const(c->apps)) {
        double cpu = 0, mem = 0, d = 0, n = 0, g = 0; bool known = false; QString engine, state; int asleep = 0, saving = 0;
        Row r; r.key = a.key;
        Ref ref{Ref::Group, {}, a.main, {}, a.name};
        const Proc *top = nullptr;
        for (int i : a.procs) {
            const Proc &p = s.procs[i];
            cpu += p.cpu; mem += p.mem; d += p.disk; n += p.net; known |= p.ioKnown;
            if (p.gpu > 0 && (!top || p.gpu > top->gpu)) { top = &p; engine = p.engine; }
            g += p.gpu; ref.pids << p.pid;
            asleep += p.state == 'T' || p.state == 't'; saving += p.policy == SCHED_IDLE;
        }
        g = std::min(100.0, g);
        if (asleep == a.procs.size()) state = "Suspended"; else if (saving == a.procs.size()) state = "Efficiency mode";
        for (const Win &w : a.wins) if (w.stuck) state = "Not responding";
        const bool one = a.procs.size() == 1;
        r.icon = a.kind == App::System && !one ? glyph("services") : appIcon(a.icon);
        r.cells << Cell(one ? a.name : QStringLiteral("%1 (%2)").arg(a.name).arg(a.procs.size())) << Cell(state) << useCells(cpu, mem, d, n, g, known) << Cell(engineName(engine)) << Cell(QString::number(a.main), a.main);
        const Proc *mp = c->proc(a.main);
        r.cells << Cell(mp ? programName(*mp) : QString()) << Cell(mp ? mp->cmd.join(' ').left(300) : QString()) << Cell(QString(a.kind == App::Apps ? "App" : a.kind == App::System ? "System process" : "Background process"));
        r.cells << powerCells(r.key, cpu, g, d);
        r.data = QVariant::fromValue(ref);
        for (const Win &w : a.wins) {
            Row x; x.key = "win" + w.id; x.icon = glyph("tab"); x.cells << Cell(w.title.isEmpty() ? a.name : w.title) << Cell(w.stuck ? QStringLiteral("Not responding") : QString());
            x.data = QVariant::fromValue(Ref{Ref::Window, {a.main}, a.main, w.id, w.title}); r.kids << x;
        }
        if (!one) for (int i : a.procs) r.kids << procRow(s.procs[i]);
        heads[a.kind].kids << r;
    }
    QList<Row> rows;
    // By name: in groups. By anything else: one list, so whatever is using the most is at the top, as in Windows.
    if (table->header()->sortIndicatorSection() != 0 || !QSettings().value("group", true).toBool()) for (Row &h : heads) rows += h.kids;
    else for (Row &h : heads) if (!h.kids.isEmpty()) { h.cells << Cell(QStringLiteral("%1 (%2)").arg(h.key).arg(h.kids.size())); rows << h; }
    table->model->setTotals(totals(s));
    table->setRows(rows);
}

// ---- Users

UsersPage::UsersPage(Context *c) : Page("users", "Users", "users", c)
{
    table = new Table("users", useColumns("User")); table->fits = true; fill(table);
    button("Run new task", "new", [this] { act::runDialog(this); });
    auto *end = button("End task", "end", [this] { endChosen(); });
    enableFor(table, end, nullptr);
    auto session = [this](const QString &verb, const QString &ask) {
        const QString key = table->currentIndex().data(TableModel::KeyRole).toString();
        if (!key.startsWith("u")) { QMessageBox::information(this, "Users", "Choose a user in the list first."); return; }
        const QString u = userName(key.mid(1).toInt());
        if (!m_sessions.contains(u)) { QMessageBox::information(this, "Users", u + " isn't signed in."); return; }
        if (QMessageBox::warning(this, "Users", ask.arg(u), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        if (verb == "lock") act::command(this, "loginctl", QStringList{"lock-session"} + m_sessions[u]); else act::command(this, "loginctl", {"terminate-user", u});
    };
    button("Lock", "lock", [session] { session("lock", "Lock %1's screen?"); });
    button("Sign out", "users", [session] { session("out", "Sign %1 out? Everything they have open closes, and unsaved work is lost."); });
    connect(table, &Table::menuAsked, this, [this](const QPoint &at) { QMenu m; if (refs().isEmpty()) {     // a person, not a process
        for (auto *a : std::as_const(buttons)) if (a->text() == "Lock" || a->text() == "Sign out") m.addAction(a);
        connect(m.addAction(glyph("settings"), "Manage user accounts"), &QAction::triggered, this, [this] { if (!QProcess::startDetached("systemsettings", {"kcm_users"})) QMessageBox::information(this, "Users", "System Settings isn't installed."); });
        m.addSeparator(); useMenu(m);
        connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { table->copyRows(); });
    } else processMenu(m, refs(), false); m.exec(at); });
}
void UsersPage::refresh()
{
    if (!m_age.isValid() || m_age.elapsed() > 10000) {
        m_age.start(); m_sessions.clear();
        QProcess p; p.start("loginctl", {"list-sessions", "--json=short", "--no-pager"}); p.waitForFinished(1500);
        for (const QJsonValue &v : QJsonDocument::fromJson(p.readAllStandardOutput()).array()) if (v["class"].toString().startsWith("user")) m_sessions[v["user"].toString()] << v["session"].toString();
    }
    const Snapshot &s = *c->snap;
    QMap<int, Row> by; struct Sum { double c = 0, m = 0, d = 0, n = 0, g = 0; bool k = false; }; QMap<int, Sum> sum;
    for (const Proc &p : s.procs) {
        Sum &u = sum[p.uid]; u.c += p.cpu; u.m += p.mem; u.d += p.disk; u.n += p.net; u.g += p.gpu; u.k |= p.ioKnown;
        Row r = procRow(p); r.data = QVariant::fromValue(Ref{Ref::One, {p.pid}, p.pid, {}, programName(p)}); by[p.uid].kids << r;
    }
    QList<Row> rows;
    for (auto i = by.begin(); i != by.end(); ++i) {
        Row &r = *i; const Sum &u = sum[i.key()]; const QString n = userName(i.key());
        r.key = QStringLiteral("u%1").arg(i.key()); r.icon = glyph("users");
        r.cells << Cell(QStringLiteral("%1 (%2)").arg(n).arg(r.kids.size())) << Cell(m_sessions.contains(n) ? "Signed in" : "System account") << useCells(u.c, u.m, u.d, u.n, std::min(100.0, u.g), u.k);
        rows << r;
    }
    table->model->setTotals(totals(s));
    table->setRows(rows);
}

// ---- Details

DetailsPage::DetailsPage(Context *c) : Page("details", "Details", "details", c)
{
    table = new Table("details", {{"name", "Name", 230}, {"pid", "PID", 80}, {"status", "Status", 110}, {"user", "User name", 100}, {"cpu", "CPU", 70}, {"time", "CPU time", 90}, {"memory", "Memory", 100}, {"disk", "Disk", 90, false}, {"net", "Network", 90, false}, {"gpu", "GPU", 70},
        {"vram", "GPU memory", 100, false}, {"engine", "GPU engine", 100, false}, {"threads", "Threads", 75}, {"handles", "Handles", 80, false}, {"priority", "Priority", 110}, {"ppid", "Parent PID", 90, false}, {"service", "Service", 200, false}, {"path", "Program", 260, false}, {"command", "Command line", 420},
        {"about", "Description", 200, false}, {"started", "Started", 150, false}, {"rss", "Memory with shared", 150, false}, {"peak", "Peak memory", 110, false}, {"swap", "Swapped out", 110, false}, {"faults", "Page faults", 110, false}, {"read", "Total read", 100, false}, {"written", "Total written", 110, false}});
    table->setRootIsDecorated(false); fill(table);
    button("Run new task", "new", [this] { act::runDialog(this); });
    auto *end = button("End task", "end", [this] { endChosen(); });
    auto *eff = button("Efficiency mode", "leaf", [this] { efficiencyChosen(); });
    enableFor(table, end, eff);
    connect(table, &Table::menuAsked, this, [this](const QPoint &at) { QMenu m; processMenu(m, refs(), true); if (!m.isEmpty()) m.exec(at); });
}
static QString priorityName(const Proc &p)
{
    if (p.policy == SCHED_FIFO || p.policy == SCHED_RR) return "Realtime";
    if (p.policy == SCHED_IDLE) return "Efficiency";
    return p.nice <= -16 ? "Realtime" : p.nice <= -8 ? "High" : p.nice < 0 ? "Above normal" : p.nice == 0 ? "Normal" : p.nice < 10 ? "Below normal" : "Low";
}
void DetailsPage::refresh()
{
    QList<Row> rows;
    static const QHash<QChar, QString> states = {{'R', "Running"}, {'S', "Sleeping"}, {'D', "Waiting for disk"}, {'T', "Suspended"}, {'t', "Being debugged"}, {'Z', "Ended"}, {'I', "Idle"}};
    // These take an extra look at every process, so only when their columns are showing.
    const int extra = table->model->columns.size() - 8; auto shown = [&](int i) { return !table->isColumnHidden(extra + i); };
    const bool status = shown(2) || shown(3) || shown(4), faults = shown(5), io = shown(6) || shown(7);
    const double now = double(QDateTime::currentMSecsSinceEpoch()) / 1000 - c->snap->uptime, hz = double(::sysconf(_SC_CLK_TCK));
    auto field = [](const QByteArray &t, const char *k) { const int i = t.indexOf(k); return i < 0 ? -1.0 : t.mid(i + qstrlen(k), 40).simplified().split(' ').value(0).toDouble(); };
    auto bytes = [](double b) { return Cell(b < 0 ? QStringLiteral("–") : fmtBytes(b), b); };
    for (const Proc &p : c->snap->procs) {
        Row r; r.key = QStringLiteral("p%1.%2").arg(p.pid).arg(p.start);
        const QString n = programName(p);
        r.icon = p.kernel ? glyph("services") : appIcon(n);
        r.cells = {Cell(n), Cell(QString::number(p.pid), p.pid), Cell(states.value(QLatin1Char(p.state), "Running")), Cell(userName(p.uid)), Cell(fmtPct(p.cpu), p.cpu), Cell(fmtTime(p.cpuTime), p.cpuTime), Cell(fmtBytes(p.mem), p.mem),
                   Cell(p.ioKnown ? fmtRate(p.disk) : "–", p.disk), Cell(fmtBits(p.net), p.net), Cell(fmtPct(p.gpu), p.gpu), Cell(p.vram ? fmtBytes(p.vram) : "–", p.vram), Cell(engineName(p.engine)), Cell(QString::number(p.threads), p.threads),
                   Cell(p.handles ? QString::number(p.handles) : "–", p.handles), Cell(priorityName(p)), Cell(QString::number(p.ppid), p.ppid), Cell(unitOf(p.cgroup)), Cell(p.exe), Cell(p.cmd.join(' ').left(300))};
        const QString base = QStringLiteral("/proc/%1/").arg(p.pid); const double began = now + double(p.start) / hz;
        r.cells << Cell(friendlyName(p)) << Cell(QLocale().toString(QDateTime::fromSecsSinceEpoch(qint64(began)), QLocale::ShortFormat), double(p.start));
        const QByteArray st = status && !p.kernel ? slurp(base + "status") : QByteArray(), rw = io ? slurp(base + "io") : QByteArray();
        for (const char *k : {"VmRSS:", "VmHWM:", "VmSwap:"}) { const double kb = field(st, k); r.cells << bytes(kb < 0 ? -1 : kb * 1024); }
        double pf = 0; if (faults) { const QByteArray t = slurp(base + "stat"); const auto f = t.mid(t.lastIndexOf(')') + 2).split(' '); pf = f.value(7).toDouble() + f.value(9).toDouble(); }
        r.cells << Cell(QLocale().toString(pf, 'f', 0), pf) << bytes(field(rw, "\nread_bytes:")) << bytes(field(rw, "\nwrite_bytes:"));
        r.data = QVariant::fromValue(Ref{Ref::One, {p.pid}, p.pid, {}, n});
        rows << r;
    }
    table->setRows(rows);
}

// ---- App history

HistoryPage::HistoryPage(Context *c) : Page("history", "App history", "history", c)
{
    auto *w = new QWidget; auto *v = new QVBoxLayout(w); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(0);
    m_since = new QLabel; m_since->setWordWrap(true); m_since->setContentsMargins(16, 4, 16, 10); m_since->setObjectName("dim"); v->addWidget(m_since);
    table = new Table("history", {{"name", "Name", 320}, {"cpu", "CPU time", 120}, {"net", "Network", 120}, {"disk", "Disk", 120}, {"gpu", "GPU time", 120}, {"program", "Process name", 200, false}}); table->setRootIsDecorated(false); v->addWidget(table);
    fill(w);
    connect(table, &Table::menuAsked, this, [this](const QPoint &at) {
        QMenu m; const QString prog = table->currentIndex().siblingAtColumn(0).data(TableModel::KeyRole).toString();
        connect(m.addAction(glyph("processes"), "Find it in Processes"), &QAction::triggered, this, [this, prog] { this->c->go("processes", "?" + prog); });
        connect(m.addAction(glyph("search"), "Search online"), &QAction::triggered, this, [prog] { act::searchOnline(prog); });
        connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { table->copyRows(); });
        m.exec(at);
    });
    button("Delete usage history", "delete", [this] {
        if (!this->c->history->writing()) { QMessageBox::information(this, "App history", "The background recorder is keeping this history. Turn it off in Settings first."); return; }
        if (QMessageBox::question(this, "App history", "Delete the usage history for every app?") == QMessageBox::Yes) { this->c->history->clear(); refresh(); }
    });
}
void HistoryPage::refresh()
{
    const bool always = QFileInfo::exists(recorderUnit());
    m_since->setText(QStringLiteral("What each app has used since %1, for up to 30 days. %2").arg(QLocale().toString(c->history->since(), QLocale::LongFormat),
        always ? "The background recorder is keeping this up to date." : "It counts only while Task Manager is open, unless you turn on background recording in Settings."));
    const auto t = c->history->total();
    double mc = 1, mn = 1, md = 1, mg = 1; for (auto &u : t) { mc = std::max(mc, u.cpu); mn = std::max(mn, u.net); md = std::max(md, u.disk); mg = std::max(mg, u.gpu); }
    QList<Row> rows;
    for (auto i = t.cbegin(); i != t.cend(); ++i) {
        if (i->cpu < 0.5 && i->net <= 0 && i->disk <= 0) continue;
        const Desktop *d = findDesktop(i.key());
        Row r; r.key = i.key(); r.icon = appIcon(i.key());
        r.cells = {Cell(d ? d->name : i.key()), Cell(fmtTime(i->cpu), i->cpu, i->cpu / mc), Cell(fmtBytes(i->net), i->net, i->net / mn), Cell(fmtBytes(i->disk), i->disk, i->disk / md), Cell(fmtTime(i->gpu), i->gpu, i->gpu / mg), Cell(i.key())};
        rows << r;
    }
    table->setRows(rows);
}

// ---- Startup apps

StartupPage::StartupPage(Context *c) : Page("startup", "Startup apps", "startup", c)
{
    auto *w = new QWidget; auto *v = new QVBoxLayout(w); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(0);
    m_bios = new QLabel; m_bios->setContentsMargins(16, 4, 16, 10); m_bios->setObjectName("dim"); v->addWidget(m_bios);
    table = new Table("startup", {{"name", "Name", 300}, {"status", "Status", 100}, {"running", "Running now", 120}, {"kind", "Type", 180}, {"command", "Command", 460}}); table->setRootIsDecorated(false); v->addWidget(table);
    fill(w);
    auto *on = button("Enable", "check", [this] { change(true); }), *off = button("Disable", "end", [this] { change(false); });
    auto f = [this, on, off] { bool a = false, b = false; for (auto &v : table->chosen()) (v.value<Startup>().enabled ? b : a) = true; on->setEnabled(a); off->setEnabled(b); };
    connect(table, &Table::changed, this, f); f();
    connect(table, &Table::menuAsked, this, [this, on, off](const QPoint &at) {
        QMenu m; m.addAction(on); m.addAction(off); m.addSeparator();
        const Startup s = table->current().value<Startup>();
        if (!s.path.isEmpty()) connect(m.addAction(glyph("open"), "Open file location"), &QAction::triggered, this, [s] { Proc p; p.exe = s.path; act::openLocation(p); });
        connect(m.addAction(glyph("search"), "Search online"), &QAction::triggered, this, [s] { act::searchOnline(s.name); });
        connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { table->copyRows(); });
        m.exec(at);
    });
}
static QString serviceName(const QString &id);
void StartupPage::load()
{
    m_age.start();
    QSet<QString> exes; for (const Proc &p : c->snap->procs) if (p.uid == int(::getuid())) { exes << p.exe.section('/', -1); if (!p.cmd.isEmpty()) exes << p.cmd[0].section('/', -1); }     // some hide their file, but not their command
    static const QSet<QString> shells{"sh", "bash", "env", "python", "python3", "perl"};      // these say nothing about which program it is
    auto program = [&](const Startup &s) { const QString n = QProcess::splitCommand(s.command).value(0).section('/', -1); return s.desktop && !n.isEmpty() && !shells.contains(n) && exes.contains(n); };
    QSet<QString> units; for (const Proc &p : c->snap->procs) if (const QString u = unitOf(p.cgroup); !u.isEmpty()) units << serviceName(u);
    QList<Row> rows;
    for (const Startup &s : startupEntries()) {
        Row r; r.key = (s.desktop ? "d:" : "s:") + s.id; r.icon = s.icon.startsWith('/') ? QIcon(s.icon) : QIcon::fromTheme(s.icon, QIcon::fromTheme("application-x-executable"));
        r.cells = {Cell(s.name), Cell(s.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled")),
                   Cell(QString(s.id.endsWith(".timer") ? "" : units.contains(s.desktop ? "app-" + s.id.chopped(8) + "@autostart" : serviceName(s.id)) || program(s) ? "Running" : "")), Cell(s.kind), Cell(s.command)}; r.data = QVariant::fromValue(s); rows << r;
    }
    table->setRows(rows);
    Q_EMIT table->changed();
    QProcess p; p.start("systemctl", {"show", "-p", "FirmwareTimestampMonotonic,LoaderTimestampMonotonic,FinishTimestampMonotonic"}); p.waitForFinished(2000);
    QHash<QString, double> t; for (const QByteArray &l : p.readAllStandardOutput().split('\n')) t[QString::fromLatin1(l).section('=', 0, 0)] = l.mid(l.indexOf('=') + 1).toDouble() / 1e6;
    const double bios = t["FirmwareTimestampMonotonic"] - t["LoaderTimestampMonotonic"], up = t["FinishTimestampMonotonic"];
    m_bios->setText((bios > 0 ? QStringLiteral("Last BIOS time: %1 seconds.   ").arg(bios, 0, 'f', 1) : QString()) + (up > 0 ? QStringLiteral("Linux took %1 seconds to start.").arg(up, 0, 'f', 1) : QString()));
}
void StartupPage::change(bool on)
{
    QList<Startup> l; QStringList own;
    for (auto &v : table->chosen()) if (const auto s = v.value<Startup>(); s.enabled != on) { l << s; if (s.kind.startsWith("Part of")) own << s.name; }
    if (!on && !own.isEmpty() && QMessageBox::warning(this, "Startup apps", own.join(", ") + (own.size() > 1 ? " are" : " is") + " part of the system. Turning it off can stop things working, such as the desktop or password boxes.\n\nTurn it off anyway?", QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    for (const Startup &s : l)
        if (s.desktop) { if (!setStartup(s, on)) QMessageBox::warning(this, "Startup apps", "“" + s.name + "” couldn't be changed."); }
        else act::command(this, "systemctl", {"--user", on ? "enable" : "disable", s.id}, [this] { load(); });
    load();
}

// ---- Services

static QString serviceName(const QString &id)             // "app-steam@0496811c...": the long number means nothing to anyone
{
    static const QRegularExpression esc(QStringLiteral("\\\\x([0-9a-f]{2})")), hash(QStringLiteral("@[0-9a-f]{32}$"));
    QString n = id.endsWith(".service") ? id.chopped(8) : id;
    for (auto m = esc.match(n); m.hasMatch(); m = esc.match(n)) n.replace(m.capturedStart(), 4, QChar(m.captured(1).toInt(nullptr, 16)));
    return n.remove(hash);
}

ServicesPage::ServicesPage(Context *c) : Page("services", "Services", "services", c)
{
    table = new Table("services", {{"name", "Name", 270}, {"pid", "PID", 80}, {"description", "Description", 340}, {"status", "Status", 110}, {"startup", "Startup type", 120}, {"whose", "Belongs to", 110}}); table->setRootIsDecorated(false); fill(table);
    auto *start = button("Start", "play", [this] { act("start"); }), *stop = button("Stop", "stop", [this] { act("stop"); }), *again = button("Restart", "refresh", [this] { act("restart"); });
    auto *log = button("Open logs", "logs", [this] { logs(); });
    auto f = [=, this] { const auto s = table->current().value<Service>(); const bool on = s.active == "active" || s.active == "activating"; start->setEnabled(!s.id.isEmpty() && !on); stop->setEnabled(on); again->setEnabled(on); log->setEnabled(!s.id.isEmpty()); };
    connect(table, &Table::changed, this, f); f();
    connect(table, &Table::menuAsked, this, [=, this](const QPoint &at) {
        const auto s = table->current().value<Service>();
        QMenu m; m.addAction(start); m.addAction(stop); m.addAction(again); m.addSeparator();
        auto *on = m.addAction("Start automatically"); on->setCheckable(true); on->setChecked(s.startup.startsWith("enabled")); on->setEnabled(s.startup.startsWith("enabled") || s.startup == "disabled");
        connect(on, &QAction::triggered, this, [this, s] { act(s.startup.startsWith("enabled") ? "disable" : "enable"); });
        m.addAction(log);
        if (s.pid) if (const Proc *p = this->c->proc(s.pid)) connect(m.addAction(glyph("details"), "Go to details"), &QAction::triggered, this, [this, k = QStringLiteral("p%1.%2").arg(p->pid).arg(p->start)] { this->c->go("details", k); });
        connect(m.addAction(glyph("search"), "Search online"), &QAction::triggered, this, [s] { act::searchOnline(s.id); });
        connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { table->copyRows(); });
        m.exec(at);
    });
}
void ServicesPage::refresh() { if (!m_age.isValid() || m_age.elapsed() > 5000) load(); }
void ServicesPage::load()
{
    if (m_busy) return;
    m_busy = true; m_age.start();
    auto *t = new QObject; auto *all = new QList<Service>;      // systemd can take a moment, so not on the window's thread
    auto *th = QThread::create([all] { *all = services(false) + services(true); });
    t->setParent(th);
    connect(th, &QThread::finished, this, [this, all, th] {
        QList<Row> rows;
        for (const Service &s : std::as_const(*all)) {
            Row r; r.key = (s.user ? "u:" : "s:") + s.id; r.icon = glyph("services");
            const QString st = s.active == "active" ? (s.sub == "exited" ? "Finished" : "Running") : s.active == "failed" ? "Failed" : s.active == "activating" ? "Starting" : "Stopped";
            const QString su = s.startup.startsWith("enabled") ? "Automatic" : s.startup == "disabled" ? "Manual" : s.startup == "static" || s.startup == "indirect" ? "When needed" : s.startup == "generated" ? "At sign-in" : s.startup == "transient" ? "Just this once" : s.startup.isEmpty() ? "–" : s.startup;
            r.cells = {Cell(serviceName(s.id)), Cell(s.pid ? QString::number(s.pid) : QString(), s.pid), Cell(s.description), Cell(st), Cell(su), Cell(s.user ? "You" : "The system")}; r.data = QVariant::fromValue(s); rows << r;
        }
        delete all; th->deleteLater(); m_busy = false;
        table->setRows(rows); Q_EMIT table->changed();
        if (const QString k = property("find").toString(); !k.isEmpty()) { setProperty("find", {}); table->choose(k); }
    });
    th->start();
}
void ServicesPage::act(const QString &verb)
{
    for (auto &v : table->chosen()) {
        const auto s = v.value<Service>();
        static const QStringList vital = {"dbus-broker", "systemd-logind", "NetworkManager", "plasmalogin", "sddm", "plasma-kwin_wayland", "polkit", "systemd-udevd", "user@"};
        for (const QString &x : vital) if ((verb == "stop" || verb == "restart" || verb == "disable") && s.id.startsWith(x) && QMessageBox::warning(this, "Services", s.id + " keeps the desktop, sign-in or network working. You could be signed out or cut off.\n\nCarry on?", QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        act::command(this, "systemctl", (s.user ? QStringList{"--user"} : QStringList{}) + QStringList{verb, s.id}, [this] { load(); });    // systemd asks for the password itself
    }
}
void ServicesPage::logs()
{
    const auto s = table->current().value<Service>();
    if (s.id.isEmpty()) return;
    QProcess p; p.setProcessChannelMode(QProcess::MergedChannels); p.start("journalctl", {s.user ? "--user-unit" : "--unit", s.id, "-n", "500", "--no-pager", "-o", "short-iso"}); p.waitForFinished(6000);
    QDialog d(this); d.setWindowTitle(s.id + " logs"); d.resize(960, 560); auto *v = new QVBoxLayout(&d);
    auto *e = new QPlainTextEdit(QString::fromUtf8(p.readAll())); e->setReadOnly(true); e->setFont(QFont("monospace", 9)); e->setLineWrapMode(QPlainTextEdit::NoWrap); v->addWidget(e);
    e->moveCursor(QTextCursor::End); d.exec();
}

// ---- Settings

static QString recorderUnit() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/systemd/user/task-manager-history.service"; }
SettingsPage::SettingsPage(Context *c) : Page("settings", "Settings", "settings", c)
{
    auto *in = new QWidget; in->setObjectName("settings"); auto *v = new QVBoxLayout(in); v->setContentsMargins(24, 8, 24, 24); v->setSpacing(10);
    auto *form = new QFormLayout; form->setHorizontalSpacing(40); form->setVerticalSpacing(12); v->addLayout(form);
    auto choice = [&](const QString &key, const QString &label, const QList<QPair<QString, QString>> &o, const QString &def) {
        auto *b = new QComboBox; for (auto &[val, name] : o) b->addItem(name, val);
        b->setCurrentIndex(std::max(0, b->findData(QSettings().value(key, def)))); b->setFixedWidth(230); form->addRow(label, b);
        connect(b, &QComboBox::activated, this, [this, b, key] { QSettings().setValue(key, b->currentData()); Q_EMIT changed(key); });
    };
    choice("page", "Open on this page", {{"processes", "Processes"}, {"performance", "Performance"}, {"history", "App history"}, {"startup", "Startup apps"}, {"users", "Users"}, {"details", "Details"}, {"services", "Services"}}, "processes");
    choice("speed", "Update speed", {{"500", "High (twice a second)"}, {"1000", "Normal (every second)"}, {"4000", "Low (every 4 seconds)"}, {"0", "Paused"}}, "1000");
    choice("theme", "Colours", {{"system", "Same as the desktop"}, {"light", "Light"}, {"dark", "Dark"}}, "system");
    auto tick = [&](const QString &key, const QString &text, bool def) {
        auto *b = new QCheckBox(text); b->setChecked(QSettings().value(key, def).toBool()); v->addWidget(b);
        connect(b, &QCheckBox::clicked, this, [this, key](bool on) { QSettings().setValue(key, on); Q_EMIT changed(key); });
        return b;
    };
    auto note = [&](const QString &t) { auto *l = new QLabel(t); l->setObjectName("dim"); l->setWordWrap(true); l->setContentsMargins(26, 0, 0, 6); v->addWidget(l); };
    v->addSpacing(6);
    tick("above", "Always on top", false);
    tick("minimise", "Minimise when I switch to an app from here", false);
    tick("tray", "Show processor use in the system tray", false);
    tick("group", "Group Processes by type when they're sorted by name", true);
    tick("hidemin", "Hide when minimised (it stays in the tray)", false);
    tick("hide", "Keep running in the tray when I close the window", false);
    v->addSpacing(6);
    tick("fullstart", "Ask for my password at start, to show everything", false);
    note("Linux only tells the administrator what other users' processes read and write, how much each app sends and receives in full, and how much power the processor uses. Without it, network use counts only your own apps' TCP connections, which misses most games, calls and some web video.");
    m_background = new QCheckBox("Record app history in the background"); v->addWidget(m_background);
    note("Runs a small program all the time, so App history also counts when Task Manager is closed.");
    connect(m_background, &QCheckBox::clicked, this, [this](bool on) {
        if (on) {
            QDir().mkpath(QFileInfo(recorderUnit()).path()); QFile f(recorderUnit());
            if (f.open(QIODevice::WriteOnly)) f.write(QStringLiteral("[Unit]\nDescription=Task Manager app history\n\n[Service]\nExecStart=\"%1\" --record\nNice=10\nRestart=on-failure\n\n[Install]\nWantedBy=default.target\n").arg(QCoreApplication::applicationFilePath()).toUtf8());
            f.close(); this->c->history->save();
            act::command(this, "sh", {"-c", "systemctl --user daemon-reload && systemctl --user enable --now task-manager-history.service"});
        } else act::command(this, "sh", {"-c", "systemctl --user disable --now task-manager-history.service; rm -f \"$1\"; systemctl --user daemon-reload", "_", recorderUnit()});
    });
    v->addStretch();
    auto *sc = new QScrollArea; sc->setWidgetResizable(true); sc->setWidget(in); fill(sc);
}
void SettingsPage::showEvent(QShowEvent *) { m_background->setChecked(QFileInfo::exists(recorderUnit())); }
