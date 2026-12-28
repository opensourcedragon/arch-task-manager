// Runs the real window on the real /proc, and tries every action on throwaway programs it starts itself.
#include "../src/theme.h"
#include "../src/window.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusReply>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>
#include <sched.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

class Tests : public QObject
{
    Q_OBJECT
    QList<QProcess *> made;
    QProcess *run(const QString &prog, const QStringList &args) { auto *p = new QProcess(this); p->start(prog, args); [&] { QVERIFY(p->waitForStarted()); }(); made << p; return p; }
    static const Proc *find(const Snap &s, qint64 pid) { for (auto &p : s->procs) if (p.pid == pid) return &p; return nullptr; }
    Target target(QProcess *p) { Sampler s; auto x = s.take(); auto *q = find(x, p->processId()); return q ? Target{q->pid, q->start, programName(*q)} : Target{}; }
    static QChar state(qint64 pid) { const QByteArray s = slurp(QStringLiteral("/proc/%1/stat").arg(pid)); return s.isEmpty() ? QChar('-') : QChar(s[s.lastIndexOf(')') + 2]); }
    static QStringList names(Table *t, const QModelIndex &p = {}) { QStringList l; for (int i = 0; i < t->filter->rowCount(p); ++i) l << t->filter->index(i, 0, p).data().toString(); return l; }

private Q_SLOTS:
    void init() { QSettings().clear(); applyTheme(); }
    void cleanup() { for (auto *p : made) { ::kill(pid_t(p->processId()), SIGCONT); p->kill(); p->waitForFinished(2000); delete p; } made.clear(); }

    void readings()
    {
        Sampler s; s.take(); QTest::qWait(600); const Snap x = s.take();
        QVERIFY(x->procs.size() > 20); QVERIFY(x->cpu >= 0 && x->cpu <= 100); QCOMPARE(x->cores.size(), qsizetype(QThread::idealThreadCount()));
        const Proc *me = find(x, ::getpid()); QVERIFY(me); QCOMPARE(me->uid, int(::getuid())); QCOMPARE(me->ppid, int(::getppid())); QVERIFY(me->mem > 1 << 20); QVERIFY(me->handles > 3); QVERIFY(me->ioKnown);
        double sum = 0; for (auto &p : x->procs) sum += p.cpu; QVERIFY2(sum < 115, qPrintable(QString::number(sum)));
        QVERIFY(x->mem.value("MemTotal") > 0); QVERIFY(x->memUsed() > 0); QVERIFY(!x->disks.isEmpty()); QVERIFY(!x->nets.isEmpty());
    }
    void busyLoop()                                      // one core flat out is 100 / cores %, and matches ps
    {
        auto *p = run("sh", {"-c", "while :; do :; done"});
        Sampler s; s.take(); QTest::qWait(1500); const Snap x = s.take(); const Proc *q = find(x, p->processId()); QVERIFY(q);
        const double want = 100.0 / QThread::idealThreadCount(); QVERIFY2(q->cpu > want * 0.5 && q->cpu < want * 1.15, qPrintable(QStringLiteral("%1, wanted %2").arg(q->cpu).arg(want)));
    }
    void diskWrites()
    {
        const QString f = QDir::homePath() + "/.cache/task-manager-test"; auto *p = run("sh", {"-c", "sleep 0.5; dd if=/dev/zero of='" + f + "' bs=1M count=64 conv=fsync 2>/dev/null; exec sleep 9"});
        Sampler s; s.take(); double total = 0; for (int i = 0; i < 12; ++i) { QTest::qWait(250); const Snap x = s.take(); for (auto &q : x->procs) if (q.pid == p->processId() || q.ppid == p->processId()) total += q.dDisk; } QFile::remove(f);
        QVERIFY2(total > 30 << 20, qPrintable(QString::number(total)));      // dd may leave between two readings, taking its last figures with it
    }
    void names_()
    {
        Proc p; p.comm = "hollow_knight.e"; p.exe = "/x/wine64-preloader"; p.cmd = {"Z:\\games\\Hollow Knight\\hollow_knight.exe"}; QCOMPARE(programName(p), "hollow_knight.exe");
        p.exe = "/usr/bin/python3.14"; p.cmd = {"python", "-u", "/home/x/night_mode.py", "--a"}; QCOMPARE(programName(p), "night_mode.py");
        p.cmd = {"python", "-m", "http.server"}; QCOMPARE(programName(p), "http.server"); p.cmd = {"bash", "-c", "x.y"}; p.exe = "/usr/bin/bash"; QCOMPARE(programName(p), "bash");
        p.exe = "/usr/lib/firefox/firefox"; p.comm = "Isolated Web Co"; QCOMPARE(programName(p), "firefox");
        QCOMPARE(prettyUnit("app-limine\\x2dthing@autostart.service"), "limine-thing");
    }
    void grouping()
    {
        Snapshot s; auto add = [&](int pid, int ppid, const char *name, const char *cg, bool k = false) { Proc p; p.pid = pid; p.ppid = ppid; p.comm = name; p.exe = QStringLiteral("/bin/") + name; p.cgroup = cg; p.start = pid; p.kernel = k; s.procs << p; };
        add(1, 0, "systemd", "/init.scope"); add(2, 0, "kthreadd", "/", true); add(3, 2, "kworker", "/", true);
        const char *t = "/user.slice/u/app.slice/app-zzterm@1.service"; add(10, 1, "zzterm", t); add(11, 10, "bash", "/user.slice/u/app.slice/app-zzterm@1.service/tab(11).scope"); add(12, 11, "vim", t);
        add(20, 10, "zzgame", "/user.slice/u/app.slice/app-zzgame-20.scope"); add(30, 1, "helperd", "/user.slice/u/app.slice/helper.service"); add(31, 30, "kid", "/user.slice/u/app.slice/helper.service"); add(40, 1, "sshd", "/system.slice/sshd.service");
        const auto g = groupApps(s, {{10, "a", "Title", "zzterm", false}}); QHash<QString, App> h; for (auto &a : g) h[a.name] = a;
        QCOMPARE(h["zzterm"].kind, App::Apps); QCOMPARE(h["zzterm"].procs.size(), 3); QCOMPARE(h["helper"].procs.size(), 2); QCOMPARE(h["helper"].kind, App::Background);
        QCOMPARE(h["Linux kernel"].procs.size(), 2); QCOMPARE(h["sshd"].kind, App::System); QVERIFY(h.contains("zzgame"));
        int n = 0; for (auto &a : g) n += a.procs.size(); QCOMPARE(n, s.procs.size());
    }
    void colours()                                       // the setting wins over the desktop, and is really drawn
    {
        for (const char *t : {"light", "dark"}) {
            QSettings().setValue("theme", t); applyTheme(); Window w("settings", false); w.show(); QTest::qWait(100); const QImage i = w.grab().toImage();
            QCOMPARE(i.pixelColor(i.width() - 40, i.height() - 40).lightness() > 128, QByteArray(t) == "light");
        }
    }
    void namesInSteam()
    {
        QTemporaryDir d; QDir().mkpath(d.path() + "/steamapps"); QDir().mkpath(d.path() + "/other/steamapps"); auto put = [&](const QString &f, const QByteArray &b) { QFile x(d.path() + f); QVERIFY(x.open(QIODevice::WriteOnly)); x.write(b); };
        put("/steamapps/libraryfolders.vdf", "\"libraryfolders\"\n{\n\"1\"\n{\n\t\"path\"\t\t\"" + d.path().toUtf8() + "/other\"\n}\n}"); put("/other/steamapps/appmanifest_77.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"77\"\n\t\"name\"\t\t\"Zed's Game\"\n}");
        QCOMPARE(steamGame("77", d.path()), "Zed's Game"); QCOMPARE(steamGame("78", d.path()), QString());
    }
    void terminalTabs()                                  // are part of the terminal, with or without its window
    {
        Snapshot s; auto add = [&](int pid, int ppid, const char *name, const QString &cg) { Proc p; p.pid = pid; p.ppid = ppid; p.comm = name; p.exe = QStringLiteral("/bin/") + name; p.cgroup = cg; p.start = pid; s.procs << p; };
        const QString c = "/user.slice/u/app.slice/app-zzterm.slice/app-zzterm-10.scope"; add(10, 1, "zzterm", c + "/main.scope"); add(11, 10, "fish", c + "/tab(11).scope"); add(12, 11, "vim", c + "/tab(11).scope");
        for (const QList<Win> &w : {QList<Win>{}, QList<Win>{{10, "a", "T", "zzterm", false}}}) { const auto g = groupApps(s, w); QCOMPARE(g.size(), 1); QCOMPARE(g[0].name, "zzterm"); QCOMPARE(g[0].procs.size(), 3); }
        QCOMPARE(prettyUnit("plasma-zzthing.service"), "zzthing");
    }
    void endPolitely() { auto *p = run("sleep", {"60"}); act::end(nullptr, {target(p)}); QVERIFY(p->waitForFinished(1500)); QCOMPARE(p->exitCode(), int(SIGTERM)); }
    void endStubborn()                                   // ignores being asked: forced after 3 seconds
    {
        auto *p = run("sh", {"-c", "trap '' TERM; while :; do sleep 0.2; done"}); QTest::qWait(200); act::end(nullptr, {target(p)});
        QTest::qWait(1500); QCOMPARE(p->state(), QProcess::Running); QTRY_COMPARE_WITH_TIMEOUT(p->state(), QProcess::NotRunning, 3500); QCOMPARE(p->exitCode(), int(SIGKILL));
    }
    void neverTheWrongOne() { auto *p = run("sleep", {"60"}); Target t = target(p); t.start -= 1; QVERIFY(!stillThere(t)); act::end(nullptr, {t}, true); QTest::qWait(300); QCOMPARE(p->state(), QProcess::Running); QVERIFY(!stillThere({1, 1, "x"})); }
    void suspendResume() { auto *p = run("sleep", {"60"}); const Target t = target(p); act::suspend(nullptr, {t}, true); QTRY_COMPARE(state(t.pid), QChar('T')); act::suspend(nullptr, {t}, false); QTRY_COMPARE(state(t.pid), QChar('S')); }
    void priority()                                      // every thread, not just the first
    {
        auto *p = run("python3", {"-c", "import threading,time\nthreading.Thread(target=time.sleep,args=(60,)).start()\ntime.sleep(60)"}); const Target t = target(p);
        QTRY_COMPARE(QDir(QStringLiteral("/proc/%1/task").arg(t.pid)).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 2);
        act::setNice(nullptr, {t}, 5); for (const QString &id : QDir(QStringLiteral("/proc/%1/task").arg(t.pid)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) QCOMPARE(::getpriority(PRIO_PROCESS, id.toUInt()), 5);
        act::setEfficiency(nullptr, {t}, true); QCOMPARE(::sched_getscheduler(t.pid), SCHED_IDLE); act::setEfficiency(nullptr, {t}, false); QCOMPARE(::sched_getscheduler(t.pid), SCHED_OTHER);
        QVERIFY(act::setAffinity(t.pid, {0, 2})); QCOMPARE(act::getAffinity(t.pid), (QList<int>{0, 2}));
    }
    void startup()
    {
        const QString dir = qEnvironmentVariable("XDG_CONFIG_HOME") + "/autostart"; QDir().mkpath(dir); const QString f = dir + "/zz.desktop"; { QFile x(f); QVERIFY(x.open(QIODevice::WriteOnly)); x.write("[Desktop Entry]\nName=Zed\nExec=true\n[Other]\nHidden=true\n"); }
        auto get = [](const QString &id) { for (auto &s : startupEntries()) if (s.id == id) return s; return Startup(); };
        QVERIFY(get("zz.desktop").enabled); QVERIFY(setStartup(get("zz.desktop"), false)); QVERIFY(!get("zz.desktop").enabled); QVERIFY(setStartup(get("zz.desktop"), true)); QVERIFY(get("zz.desktop").enabled);
        QCOMPARE(slurp(f), QByteArray("[Desktop Entry]\nName=Zed\nExec=true\n[Other]\nHidden=true\n"));     // back exactly as it was
        for (auto &s : startupEntries()) if (s.path.startsWith("/etc/xdg")) { const QByteArray was = slurp(s.path); QVERIFY(setStartup(s, false)); QVERIFY(!get(s.id).enabled); QCOMPARE(slurp(s.path), was); break; }
    }
    void serviceList() { const auto l = services(false); QVERIFY(l.size() > 40); bool ok = false; for (auto &s : l) ok |= s.id.startsWith("systemd-journald") && s.active == "active" && s.pid > 0; QVERIFY(ok); }
    void runTask()
    {
        const QString f = QDir::tempPath() + "/tm-run-" + QString::number(::getpid()); QVERIFY(!act::launch("no-such-program-zz", false).isEmpty()); QVERIFY(!act::launch("  ", false).isEmpty());
        QCOMPARE(act::launch("touch '" + f + "'", false), QString()); QTRY_VERIFY(QFile::exists(f)); QFile::remove(f);
    }
    void historyKept()
    {
        QDir().mkpath(qEnvironmentVariable("XDG_DATA_HOME")); const QString f = qEnvironmentVariable("XDG_DATA_HOME") + "/h.json"; Snapshot s; Proc p; p.comm = "zz"; p.exe = "/bin/zz"; p.dCpu = 2; p.dNet = 1000; s.procs << p;
        { History h(f); QVERIFY(h.writing()); h.add(s); h.add(s); History second(f); QVERIFY(!second.writing()); } History h(f); QCOMPARE(h.total()["zz"].cpu, 4.0); QCOMPARE(h.total()["zz"].net, 2000.0);
    }
    void selectionStays()                                // while the list is updated, and sorted, under it
    {
        auto *p = run("sleep", {"60"}); Window w("details", false); w.show(); Sampler s; w.feed(s.take()); Table *t = w.page("details")->table; const Target x = target(p); const QString key = QStringLiteral("p%1.%2").arg(x.pid).arg(x.start);
        t->choose(key); QCOMPARE(t->currentIndex().data(TableModel::KeyRole).toString(), key); t->header()->setSortIndicator(4, Qt::DescendingOrder);
        for (int i = 0; i < 4; ++i) { QTest::qWait(150); w.feed(s.take()); QCOMPARE(t->selectionModel()->selectedRows().size(), 1); QCOMPARE(t->currentIndex().data(TableModel::KeyRole).toString(), key); }
        double last = 1e9; for (int i = 0; i < t->filter->rowCount(); ++i) { const double v = t->model->cell(t->filter->mapToSource(t->filter->index(i, 4))).num; QVERIFY(v <= last); last = v; }
        for (auto *a : w.page("details")->buttons) if (a->text() == "End task") { QVERIFY(a->isEnabled()); a->trigger(); } QVERIFY(p->waitForFinished(1500));
        QTest::qWait(100); w.feed(s.take()); QVERIFY(!names(t).contains(key));
    }
    void headerClicks()                                  // with the mouse, on every usage column
    {
        {                                                // a column layout saved while clicking was broken must not break it again
            Window old("processes", false); for (const char *id : {"processes", "details"}) old.page(id)->table->header()->setSectionsClickable(false);
        }
        auto *p = run("sh", {"-c", "while :; do :; done"}); Window w("processes", false); w.resize(1300, 700); w.show(); Sampler s; s.take(); QTest::qWait(500); w.feed(s.take());
        Table *t = w.page("processes")->table; auto *h = t->header(); auto click = [&](int c) { QTest::mouseClick(h->viewport(), Qt::LeftButton, {}, QPoint(h->sectionViewportPosition(c) + h->sectionSize(c) / 2, h->height() / 2)); };
        auto num = [&](int row, int c) { return t->model->cell(t->filter->mapToSource(t->filter->index(row, c))).num; };
        const auto grouped = names(t); QVERIFY(grouped[0].startsWith("Background") || grouped[0].startsWith("Apps")); const int groups = grouped.size();
        for (int c = 2; c <= 6; ++c) {                   // processor, memory, disk, network, graphics
            click(c); const int n = t->filter->rowCount(); QVERIFY2(n > 10, qPrintable(QStringLiteral("column %1: %2 rows, model %3, sorted by %4: %5").arg(c).arg(n).arg(t->model->rowCount()).arg(h->sortIndicatorSection()).arg(names(t).join("; ")))); QCOMPARE(h->sortIndicatorOrder(), Qt::DescendingOrder);
            for (int i = 1; i < n; ++i) QVERIFY2(num(i - 1, c) >= num(i, c), qPrintable(QStringLiteral("column %1 row %2").arg(c).arg(i)));
            QTest::qWait(150); w.feed(s.take()); for (int i = 1; i < t->filter->rowCount(); ++i) QVERIFY(num(i - 1, c) >= num(i, c));      // and stays so
            click(c); QCOMPARE(h->sortIndicatorOrder(), Qt::AscendingOrder); for (int i = 1; i < n; ++i) QVERIFY(num(i - 1, c) <= num(i, c));
        }
        click(2); QVERIFY(num(0, 2) > 2); t->selectionModel()->setCurrentIndex(t->filter->index(3, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows); const QString key = t->currentIndex().data(TableModel::KeyRole).toString();
        click(3); QCOMPARE(t->currentIndex().data(TableModel::KeyRole).toString(), key); QCOMPARE(t->selectionModel()->selectedRows().size(), 1);
        click(0); QCOMPARE(names(t).size(), groups); QCOMPARE(t->currentIndex().data(TableModel::KeyRole).toString(), key); QVERIFY(t->isExpanded(t->filter->index(0, 0)));
        w.open("details"); t = w.page("details")->table; h = t->header(); click(4); double top = num(0, 4); for (int i = 1; i < t->filter->rowCount(); ++i) QVERIFY(num(i, 4) <= top); Q_UNUSED(p);
    }
    // Right-clicks a row with a real event and returns what the menu offers, choosing PATH ("Resource values>Memory>Percents") if given.
    static QStringList menu(Table *t, const QModelIndex &row, const QString &path = {})
    {
        QStringList all; bool chosen = path.isEmpty(); t->scrollTo(row); const QPoint at = t->visualRect(row).center();
        QTimer::singleShot(150, [&] {
            auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget()); if (!m) return;
            for (auto *a : m->actions()) if (!a->isSeparator()) all << a->text();
            QMenu *in = m; const QStringList steps = path.split('>', Qt::SkipEmptyParts);
            for (int i = 0; i < steps.size() && in; ++i) { QMenu *next = nullptr; for (auto *a : in->actions()) if (a->text() == steps[i]) { if (i == steps.size() - 1) { a->trigger(); chosen = true; } else next = a->menu(); break; } in = next; }
            m->close();
        });
        QTest::mouseClick(t->viewport(), Qt::LeftButton, {}, at); QContextMenuEvent e(QContextMenuEvent::Mouse, at, t->viewport()->mapToGlobal(at)); QApplication::sendEvent(t->viewport(), &e);
        [&] { QVERIFY2(chosen, qPrintable(path + " not in " + all.join('|'))); }(); return all;
    }
    static QModelIndex rowOf(Table *t, const QString &key) { const auto l = t->filter->match(t->filter->index(0, 0), TableModel::KeyRole, key, 1, Qt::MatchExactly | Qt::MatchRecursive); return l.value(0); }
    void menus()
    {
        auto *p = run("sleep", {"60"}); Window w("processes", false); w.resize(1300, 700); w.show(); Sampler s; s.take(); QTest::qWait(300); w.feed(s.take()); Table *t = w.page("processes")->table;
        const QModelIndex first = t->filter->index(0, 0, t->filter->index(0, 0)); QVERIFY(first.siblingAtColumn(3).data().toString().endsWith('B'));
        const auto offered = menu(t, first, "Resource values>Memory>Percents"); for (const char *x : {"End task", "Efficiency mode", "Set priority", "Expand all", "Collapse all", "Copy", "Properties"}) QVERIFY2(offered.contains(x), x);
        QVERIFY(t->filter->index(0, 0, t->filter->index(0, 0)).siblingAtColumn(3).data().toString().endsWith('%')); menu(t, t->filter->index(0, 0, t->filter->index(0, 0)), "Resource values>Memory>Values"); QVERIFY(t->filter->index(0, 0, t->filter->index(0, 0)).siblingAtColumn(3).data().toString().endsWith('B'));
        QPersistentModelIndex parent; for (int i = 0; i < t->filter->rowCount(t->filter->index(0, 0)); ++i) if (const auto x = t->filter->index(i, 0, t->filter->index(0, 0)); t->filter->hasChildren(x)) { parent = x; break; }
        QVERIFY(parent.isValid()); QVERIFY(!t->isExpanded(parent)); menu(t, t->filter->index(0, 0, t->filter->index(0, 0)), "Expand all"); QVERIFY(t->isExpanded(parent)); menu(t, t->filter->index(0, 0, t->filter->index(0, 0)), "Collapse all"); QVERIFY(!t->isExpanded(parent)); QVERIFY(t->isExpanded(t->filter->index(0, 0)));
        const int before = t->filter->rowCount(); QSettings().setValue("group", false); w.page("processes")->refresh(); QVERIFY(t->filter->rowCount() > before + 5); QSettings().setValue("group", true); w.page("processes")->refresh(); QCOMPARE(t->filter->rowCount(), before);
        w.open("users"); t = w.page("users")->table; const auto person = menu(t, rowOf(t, QStringLiteral("u%1").arg(::getuid()))); for (const char *x : {"Lock", "Sign out", "Manage user accounts", "Copy"}) QVERIFY2(person.contains(x), x); QVERIFY(!t->model->totals.isEmpty());
        { QProcess q; q.start("loginctl", {"show-user", QString::number(::getuid()), "-p", "Display", "--value"}); q.waitForFinished(); if (!q.readAll().trimmed().isEmpty()) QCOMPARE(rowOf(t, QStringLiteral("u%1").arg(::getuid())).siblingAtColumn(1).data().toString(), "Signed in"); }
        w.open("startup"); if (QProcess::execute("pgrep", {"-f", "^/usr/lib/polkit-kde-authentication-agent-1"}) == 0) { auto *st = w.page("startup")->table; bool on = false; for (int i = 0; i < st->filter->rowCount(); ++i) on |= st->filter->index(i, 0).data().toString().startsWith("PolicyKit") && st->filter->index(i, 2).data().toString() == "Running"; QVERIFY(on); }
        QVERIFY(menu(w.page("startup")->table, w.page("startup")->table->filter->index(0, 0)).contains("Search online"));
        w.open("history"); t = w.page("history")->table; Row h; h.key = "sleep"; h.cells << Cell("sleep"); t->setRows({h}); QVERIFY(menu(t, t->filter->index(0, 0), "Find it in Processes").contains("Search online")); QCOMPARE(w.current(), "processes"); QCOMPARE(w.findChild<QLineEdit *>()->text(), "sleep"); Q_UNUSED(p);
    }
    void moreColumns()                                   // the optional ones, against a program whose figures are known
    {
        const QString f = QDir::homePath() + "/.cache/task-manager-test2"; auto *p = run("python3", {"-c", "import os,sys,time\nx=bytearray(os.urandom(1<<20)*80)\ndel x\nf=open(sys.argv[1],'wb');f.write(os.urandom(8<<20));f.flush();os.fsync(f.fileno());os.unlink(sys.argv[1])\nprint('ok',flush=True)\ntime.sleep(60)", f}); QVERIFY(p->waitForReadyRead(8000));
        Window w("details", false); w.show(); Table *t = w.page("details")->table; Sampler s; s.take(); auto col = [&](const char *id) { for (int i = 0; i < t->model->columns.size(); ++i) if (t->model->columns[i].id == id) return i; return -1; };
        for (const char *id : {"about", "started", "rss", "peak", "swap", "faults", "read", "written"}) t->setColumnHidden(col(id), false);
        w.feed(s.take()); const Target x = target(p); const QModelIndex row = t->filter->mapToSource(rowOf(t, QStringLiteral("p%1.%2").arg(x.pid).arg(x.start))); QVERIFY(row.isValid()); auto num = [&](const char *id) { return t->model->cell(row.siblingAtColumn(col(id))).num; };
        QVERIFY(num("peak") > 80e6); QVERIFY(num("rss") < num("peak") - 60e6); QVERIFY(num("rss") > 1e6); QVERIFY(num("faults") > 100); QVERIFY2(num("written") >= 8 << 20 && num("written") < 12 << 20, qPrintable(QString::number(num("written")))); QCOMPARE(num("swap"), 0.0);
        QVERIFY(!t->model->cell(row.siblingAtColumn(col("started"))).text.isEmpty());
        w.open("processes"); t = w.page("processes")->table; for (const char *id : {"type", "power", "trend"}) t->setColumnHidden(col(id), false); auto *busy = run("sh", {"-c", "while :; do :; done"}); s.take(); QTest::qWait(600); w.feed(s.take()); const Target b = target(busy);
        const QModelIndex r = t->filter->mapToSource(rowOf(t, QStringLiteral("p%1.%2").arg(b.pid).arg(b.start))), top = r.isValid() ? r : QModelIndex(); if (top.isValid()) { QVERIFY(t->model->cell(top.siblingAtColumn(col("power"))).text != "Very low"); QCOMPARE(t->model->cell(top.siblingAtColumn(col("type"))).text, "Process"); }
    }
    void keysAndMouse()
    {
        auto *p = run("sleep", {"60"}); Window w("processes", false); w.show(); w.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&w)); Sampler s; s.take(); QTest::qWait(200); w.feed(s.take());
        QTest::keyClick(&w, Qt::Key_Tab, Qt::ControlModifier); QCOMPARE(w.current(), "performance"); QTest::keyClick(&w, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier); QCOMPARE(w.current(), "processes"); QTest::keyClick(&w, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier); QCOMPARE(w.current(), "settings");
        for (auto *b : w.findChildren<QToolButton *>()) if (b->property("page") == "performance") { QTest::mouseClick(b, Qt::LeftButton); break; } QCOMPARE(w.current(), "performance");
        auto *perf = static_cast<PerformancePage *>(w.page("performance")); QAbstractButton *net = nullptr, *gpu = nullptr; for (auto *b : perf->findChildren<QAbstractButton *>()) { if (b->text() == "GPU 0") gpu = b; if (b->text() == "Wi-Fi" || b->text() == "Ethernet") net = b; }
        auto onGraph = [&](const QString &label, const QStringList &path) { bool did = false; QTimer::singleShot(150, [&] { auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget()); if (!m) return; QMenu *in = m; for (auto &x : path) for (auto *a : in->actions()) if (a->text() == x) { if (a->menu()) in = a->menu(); else { did = true; m->close(); a->trigger(); } break; } if (!did) m->close(); });
            for (auto *g : perf->findChildren<Graph *>()) if (g->isVisible() && g->width() > 100 && (label.isEmpty() || g->property("label") == label)) { Q_EMIT g->customContextMenuRequested(QPoint(5, 5)); break; } return did; };
        if (net) { QTest::mouseClick(net, Qt::LeftButton); QString text; QTimer::singleShot(600, [&] { if (auto *d = QApplication::activeModalWidget()) { if (auto *x = d->findChild<QTableWidget *>()) for (int k = 0; k < x->columnCount(); ++k) for (int i = 0; i < x->rowCount(); ++i) text += x->item(i, k)->text() + '|'; d->close(); } }); QVERIFY(onGraph({}, {"View network details"})); QVERIFY2(text.contains("MB") || text.contains("GB"), qPrintable(text)); }
        if (gpu) { QTest::mouseClick(gpu, Qt::LeftButton); QVERIFY(onGraph("3D", {"Show in this graph", "Copy"})); bool copy = false; for (auto *g : perf->findChildren<Graph *>()) if (g->isVisible()) { copy |= g->property("label") == "Copy"; QVERIFY(g->property("label") != "3D"); } QVERIFY(copy); }
        for (auto *g : perf->findChildren<Graph *>()) if (g->isVisible() && g->width() > 100) { QTest::mouseDClick(g, Qt::LeftButton); break; } QVERIFY(w.width() < 500); QTest::keyClick(&w, Qt::Key_Escape); QTRY_VERIFY(w.width() > 600);
        w.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&w)); w.open("details"); const Target x = target(p); w.page("details")->table->choose(QStringLiteral("p%1.%2").arg(x.pid).arg(x.start)); QTest::keyClick(&w, Qt::Key_E, Qt::AltModifier); QVERIFY(p->waitForFinished(1500));
    }
    void usageColumnsFit()                               // GPU is the last of them, and mustn't be off the edge
    {
        for (int width : {1040, 780, 860, 959, 960, 1400}) for (const char *id : {"processes", "users"}) {
            Window w(id, false); w.resize(width, 700); w.show(); Sampler s; s.take(); w.feed(s.take()); QTest::qWait(100); Table *t = w.page(id)->table; auto *h = t->header();
            QVERIFY(!t->isColumnHidden(6)); QCOMPARE(t->model->columns[6].id, "gpu"); const int end = h->sectionViewportPosition(6) + h->sectionSize(6);
            QVERIFY2(end <= t->viewport()->width() && end > t->viewport()->width() - 4, qPrintable(QStringLiteral("%1 at %2: %3 of %4").arg(id).arg(width).arg(end).arg(t->viewport()->width()))); QVERIFY(h->sectionSize(0) >= 180);
        }
    }
    void toggling()                                      // as a screen reader does it
    {
        Window w("processes", false); w.show(); Sampler s; s.take(); w.feed(s.take());
        for (auto *b : w.findChildren<QToolButton *>()) if (b->property("page") == "performance") { b->setChecked(true); break; }     // the toolbar's own buttons are replaced now
        QCOMPARE(w.current(), "performance"); auto *st = w.page("performance")->findChild<QStackedWidget *>(); auto *was = st->currentWidget();
        for (auto *b : w.page("performance")->findChildren<QAbstractButton *>()) if (b->text() == "Memory") b->setChecked(true);
        QVERIFY(st->currentWidget() != was); w.open("performance", "cpu"); QCOMPARE(st->currentWidget(), was); w.open("performance", "disk"); QVERIFY(st->currentWidget() != was);
    }
    void searching()
    {
        auto *p = run("sleep", {"61.25"}); Window w("processes", false); w.show(); Sampler s; w.feed(s.take()); Table *t = w.page("processes")->table; QCOMPARE(names(t).size(), 2);     // no windows here, so no Apps heading
        w.findChild<QLineEdit *>()->setText("61.25"); QVERIFY(!names(t).isEmpty()); QStringList all; std::function<void(QModelIndex)> walk = [&](QModelIndex i) { all << i.data().toString(); for (int k = 0; k < t->filter->rowCount(i); ++k) walk(t->filter->index(k, 0, i)); }; walk({}); QVERIFY2(all.contains("sleep"), qPrintable(all.join('|')));
        w.findChild<QLineEdit *>()->setText(QString::number(p->processId())); QTest::qWait(50); QVERIFY(!names(t).isEmpty()); w.findChild<QLineEdit *>()->setText("zz-nothing"); QVERIFY(names(t).isEmpty()); w.findChild<QLineEdit *>()->clear(); QCOMPARE(names(t).size(), 2);
    }
    void moving()                                        // from Processes to Details and Services
    {
        auto *p = run("sleep", {"60"}); Window w("processes", false); w.show(); Sampler s; w.feed(s.take()); const Target x = target(p); w.c.go("details", QStringLiteral("p%1.%2").arg(x.pid).arg(x.start)); QCOMPARE(w.current(), "details"); QCOMPARE(w.page("details")->table->currentIndex().siblingAtColumn(1).data().toString(), QString::number(x.pid));
        w.c.go("services", "s:systemd-journald.service"); QTRY_COMPARE_WITH_TIMEOUT(w.page("services")->table->currentIndex().data().toString(), "systemd-journald", 9000);
    }
    // ---- "Show everything", with a pretend pkexec in place of the password box
    static void pretendPkexec(const QString &dir, const QByteArray &script) { QDir().mkpath(dir); QFile f(dir + "/pkexec"); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("#!/bin/bash\n" + script); f.close(); f.setPermissions(QFile::Permissions(0x7755)); qputenv("PATH", dir.toUtf8() + ":/usr/bin:/bin"); }
    void helper()                                        // root only inside a private network, where a known amount is sent and echoed back
    {
        if (QProcess::execute("unshare", {"-rn", "true"}) != 0) QSKIP("unprivileged namespaces are off");
        QTemporaryDir d; const QString id = d.path() + "/pid";
        QFile echo(d.path() + "/echo.py"), send(d.path() + "/send.py"); QVERIFY(echo.open(QIODevice::WriteOnly) && send.open(QIODevice::WriteOnly));
        echo.write("import socket\ns=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.bind(('10.9.0.2',9))\nwhile 1:\n m,a=s.recvfrom(2000);s.sendto(m,a)\n"); echo.close();
        send.write("import socket,time,os,sys\ns=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.connect(('10.9.0.2',9));s.setblocking(0)\nopen(sys.argv[1],'w').write(str(os.getpid()))\nt=time.time();n=0\nwhile 1:\n while n<(time.time()-t)*100:\n  n+=1\n  try: s.send(b'x'*972)\n  except OSError: pass\n try:\n  while 1: s.recv(2000)\n except OSError: pass\n time.sleep(.005)\n"); send.close();
        pretendPkexec(d.path() + "/bin", "export D='" + d.path().toUtf8() + "' APP=\"$1\"\nexec unshare -rn bash -c '\nip link add name va type veth peer name vb; ip addr add 10.9.0.1/24 dev va; ip link set va up\nunshare -n sleep 30 </dev/null >/dev/null & P=$!; sleep .3; ip link set vb netns $P\nnsenter -t $P -n bash -c \"ip addr add 10.9.0.2/24 dev vb; ip link set vb up; exec timeout 25 python3 $D/echo.py\" </dev/null >/dev/null 2>&1 &\nsleep .4; timeout 25 python3 $D/send.py $D/pid </dev/null >/dev/null 2>&1 &\nexec \"$APP\" --helper'\n");
        Sampler s; QSignalSpy spy(&s, &Sampler::helperChanged); s.startHelper(QCoreApplication::applicationFilePath());
        QTRY_COMPARE_WITH_TIMEOUT(spy.size(), 1, 6000); QVERIFY2(spy[0][0].toBool(), qPrintable(spy[0][1].toString()));
        QTRY_VERIFY(QFile::exists(id)); QTest::qWait(3500); const Snap x = s.take(); const Proc *p = find(x, slurp(id).toLongLong()); QVERIFY(p);
        QVERIFY2(p->net > 180000 && p->net < 220000, qPrintable(QStringLiteral("%1 a second, wanted 200000").arg(p->net)));      // 100 a second, 1000 bytes each with headers, both ways
        s.stopHelper(); QTRY_COMPARE_WITH_TIMEOUT(spy.size(), 2, 3000); QVERIFY(!spy[1][0].toBool()); QCOMPARE(spy[1][1].toString(), QString());
    }
    void helperRefused()                                 // closing the password box is not an error; a real failure says why
    {
        QTemporaryDir d; pretendPkexec(d.path(), "exit 126\n"); Sampler s; QSignalSpy spy(&s, &Sampler::helperChanged); s.startHelper("x"); QTRY_COMPARE(spy.size(), 1); QVERIFY(!spy[0][0].toBool()); QCOMPARE(spy[0][1].toString(), QString());
        pretendPkexec(d.path(), "exec \"$@\"\n"); s.startHelper(QCoreApplication::applicationFilePath()); QTRY_COMPARE(spy.size(), 2); QCOMPARE(spy[1][1].toString(), "This part needs root.");
    }

    // ---- Services, on a throwaway one
    static QString sys(const QStringList &a) { QProcess p; p.start("systemctl", QStringList{"--user"} + a); p.waitForFinished(8000); return QString::fromUtf8(p.readAll()).trimmed(); }
    static void press(Page *p, const QString &name) { for (auto *a : p->buttons) if (a->text() == name) { QVERIFY2(a->isEnabled(), qPrintable(name)); a->trigger(); return; } QFAIL("no such button"); }
    static void pick(Table *t, const QString &entry)     // from the right-click menu
    {
        bool done = false; QTimer::singleShot(150, [&] { if (auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget())) { for (auto *a : m->actions()) if (a->text() == entry && a->isEnabled()) { a->trigger(); done = true; } m->close(); } });
        Q_EMIT t->menuAsked(t->mapToGlobal(QPoint(50, 50))); QVERIFY2(done, qPrintable(entry));
    }
    void serviceButtons()
    {
        const QString name = QStringLiteral("tm-test-%1.service").arg(::getpid()), dir = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/systemd/user"; QDir().mkpath(dir);
        { QFile f(dir + '/' + name); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("[Unit]\nDescription=Task Manager test\n[Service]\nExecStart=/bin/sh -c 'echo hello-from-the-test; exec sleep 60'\n[Install]\nWantedBy=default.target\n"); }
        auto tidy = qScopeGuard([&] { sys({"disable", "--now", name}); QFile::remove(dir + '/' + name); sys({"daemon-reload"}); }); sys({"daemon-reload"});
        Window w("services", false); w.show(); Page *p = w.page("services"); Table *t = p->table; auto col = [&](int i) { return t->currentIndex().siblingAtColumn(i).data().toString(); };
        w.open("services", "u:" + name); p->refresh(); QTRY_COMPARE_WITH_TIMEOUT(col(3), "Stopped", 9000); QCOMPARE(col(4), "Manual");
        press(p, "Start"); QTRY_COMPARE_WITH_TIMEOUT(col(3), "Running", 9000); QCOMPARE(sys({"is-active", name}), "active"); const QString pid = col(1); QVERIFY(pid.toInt() > 0);
        press(p, "Restart"); QTRY_VERIFY_WITH_TIMEOUT(col(1).toInt() > 0 && col(1) != pid, 9000);
        QString log; QTest::qWait(300); QTimer::singleShot(100, [&] { auto poll = new QTimer(qApp); connect(poll, &QTimer::timeout, [&log, poll] { if (auto *d = QApplication::activeModalWidget()) { log = d->findChild<QPlainTextEdit *>()->toPlainText(); poll->deleteLater(); d->close(); } }); poll->start(100); }); press(p, "Open logs"); QVERIFY2(log.contains("hello-from-the-test"), qPrintable(log));
        pick(t, "Start automatically"); QTRY_COMPARE_WITH_TIMEOUT(col(4), "Automatic", 9000); QVERIFY(sys({"is-enabled", name}).startsWith("enabled")); pick(t, "Start automatically"); QTRY_COMPARE_WITH_TIMEOUT(col(4), "Manual", 9000);
        press(p, "Stop"); QTRY_COMPARE_WITH_TIMEOUT(col(3), "Stopped", 9000); QCOMPARE(sys({"is-active", name}), "inactive");
    }
    void recording()                                     // the background recorder's tick box
    {
        const QByteArray was = qgetenv("XDG_CONFIG_HOME"); Window w("settings", false); w.show(); qputenv("XDG_CONFIG_HOME", (QDir::homePath() + "/.config").toUtf8()); auto back = qScopeGuard([&] { qputenv("XDG_CONFIG_HOME", was); });
        const QString unit = QDir::homePath() + "/.config/systemd/user/task-manager-history.service"; if (QFile::exists(unit)) QSKIP("you use it yourself, so it's left alone");
        QCheckBox *b = nullptr; for (auto *x : w.findChildren<QCheckBox *>()) if (x->text().startsWith("Record")) b = x; QVERIFY(b); QVERIFY(!b->isChecked());
        b->click(); QTRY_COMPARE_WITH_TIMEOUT(sys({"is-active", "task-manager-history"}), "active", 8000); QTest::qWait(500); QCOMPARE(sys({"is-active", "task-manager-history"}), "active");
        b->click(); QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(unit) && sys({"is-active", "task-manager-history"}) == "inactive", 8000); QVERIFY(!QFile::exists(QDir::homePath() + "/.config/systemd/user/default.target.wants/task-manager-history.service"));
    }

    // ---- On an invisible KWin desktop
    static bool above(const QString &id) { return QDBusReply<QVariantMap>(QDBusInterface("org.kde.KWin", "/KWin", "org.kde.KWin").call("getWindowInfo", id)).value()["keepAbove"].toBool(); }
    static bool shrunk(const QString &id) { return QDBusReply<QVariantMap>(QDBusInterface("org.kde.KWin", "/KWin", "org.kde.KWin").call("getWindowInfo", id)).value()["minimized"].toBool(); }
    void desktopWindows()
    {
        if (!qEnvironmentVariableIsSet("TM_KWIN")) QSKIP("needs the invisible desktop");
        auto *p = run(QCoreApplication::applicationFilePath(), {"--window"}); Window w("processes"); w.show(); auto win = [&](qint64 pid) { for (auto &x : w.c.windows->list) if (x.pid == pid) return x; return Win{}; };
        QTRY_COMPARE_WITH_TIMEOUT(win(p->processId()).title.section(" — ", 0, 0), "Zed window", 8000); QTRY_VERIFY(!win(::getpid()).id.isEmpty()); const QString me = win(::getpid()).id, it = win(p->processId()).id;
        auto tick = [&](const QString &text) { for (auto *x : w.findChildren<QCheckBox *>()) if (x->text() == text) return x->click(); QFAIL("no such box"); };
        QTest::qWait(600); QVERIFY(!above(me)); tick("Always on top"); QTRY_VERIFY(above(me)); QVERIFY(!above(it)); tick("Always on top"); QTRY_VERIFY(!above(me));
        w.c.windows->activate(it); QTRY_VERIFY(!w.isActiveWindow()); w.come(); QTRY_VERIFY(w.isActiveWindow());
        w.c.used(); QTest::qWait(300); QVERIFY(!shrunk(me)); tick("Minimise when I switch to an app from here"); QSignalSpy down(w.c.windows, &Windows::minimised); w.c.used(); QTRY_VERIFY(shrunk(me)); QTRY_COMPARE(down.size(), 1); w.come(); QTRY_VERIFY(!shrunk(me));
        QTRY_VERIFY(names(w.page("processes")->table)[0].startsWith("Apps"));
        ::kill(pid_t(p->processId()), SIGSTOP); w.c.windows->close(it); QTRY_VERIFY_WITH_TIMEOUT(win(p->processId()).stuck, 12000);      // "Not responding"
        ::kill(pid_t(p->processId()), SIGCONT); QVERIFY(p->waitForFinished(5000));
        QTRY_VERIFY(win(p->processId()).id.isEmpty());
    }
    void tray()
    {
        if (!qEnvironmentVariableIsSet("TM_TRAY") || !QSystemTrayIcon::isSystemTrayAvailable()) QSKIP("needs a desktop with a tray");
        Window w("settings", false); w.show(); auto tick = [&](const QString &text) { for (auto *x : w.findChildren<QCheckBox *>()) if (x->text() == text) return x->click(); QFAIL("no such box"); };
        tick("Show processor use in the system tray"); auto *t = w.findChild<QSystemTrayIcon *>(); QVERIFY(t); Sampler s; s.take(); QTest::qWait(400); w.feed(s.take()); QVERIFY(t->toolTip().contains("CPU")); QVERIFY(!t->icon().isNull());
        auto shown = [&] {                               // is there an icon there that belongs to this program?
            for (const QString &x : QDBusInterface("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher").property("RegisteredStatusNotifierItems").toStringList())
                if (QDBusConnection::sessionBus().interface()->servicePid(x.section('/', 0, 0)).value() == uint(::getpid())) return true;
            return false;
        };
        QTRY_VERIFY(shown());
        Q_EMIT t->activated(QSystemTrayIcon::Trigger); QVERIFY(!w.isVisible()); Q_EMIT t->activated(QSystemTrayIcon::Trigger); QVERIFY(w.isVisible());
        tick("Keep running in the tray when I close the window"); w.close(); QVERIFY(!w.isVisible()); QVERIFY(w.findChild<QSystemTrayIcon *>()); t->contextMenu()->actions()[0]->trigger(); QVERIFY(w.isVisible());
        tick("Keep running in the tray when I close the window"); tick("Hide when minimised (it stays in the tray)"); Q_EMIT w.c.windows->minimised(); QVERIFY(!w.isVisible()); w.come(); QVERIFY(w.isVisible()); tick("Hide when minimised (it stays in the tray)"); tick("Show processor use in the system tray"); QVERIFY(!w.findChild<QSystemTrayIcon *>()); QTRY_VERIFY(!shown());
    }
    void shots()
    {
        const QString d = qEnvironmentVariable("TM_SHOTS"); if (d.isEmpty()) QSKIP("only for pictures");
        Window w("processes", false); w.resize(1100, 720); w.show(); Sampler s;
        const Snap first = s.take(); QList<Win> wins; for (auto &p : first->procs) if (QStringList{"konsole", "spotify"}.contains(p.comm) && wins.size() < 2) wins << Win{p.pid, "x" + QString::number(p.pid), p.comm + " window", p.comm, false}; w.c.windows->list = wins;
        w.feed(first); for (int i = 0; i < 40; ++i) { QTest::qWait(i > 36 ? 700 : 100); w.feed(s.take()); }
        for (const char *p : {"processes", "history", "startup", "users", "details", "services", "settings"}) { w.open(p); QTest::qWait(QByteArray(p) == "services" ? 1500 : 250); w.grab().save(d + "/" + p + ".png"); }
        { auto *t = w.page("processes")->table; w.open("processes"); t->header()->setSortIndicator(3, Qt::DescendingOrder); w.page("processes")->refresh(); QTest::qWait(150); w.grab().save(d + "/sorted.png"); t->header()->setSortIndicator(0, Qt::AscendingOrder); }
        w.open("performance"); auto *perf = static_cast<PerformancePage *>(w.page("performance")); QStringList keys{"cpu", "memory"}; for (auto &x : s.take()->disks) keys << "disk-" + x.name; for (auto &x : w.c.snap->nets) keys << "net-" + x.name; for (auto &x : w.c.snap->gpus) keys << "gpu-" + x.pci;
        for (auto &k : keys) { perf->open(k); QTest::qWait(100); w.grab().save(d + "/perf-" + QString(k).replace(':', '_') + ".png"); }
        perf->open("cpu"); Q_EMIT perf->smallAsked(); QTest::qWait(150); w.grab().save(d + "/small.png"); Q_EMIT perf->smallAsked();
        QSettings().setValue("theme", "light"); applyTheme(); w.open("processes"); w.resize(780, 560); QTest::qWait(200); w.grab().save(d + "/light.png");
    }
};
int main(int argc, char **argv)
{
    if (argc > 1 && !qstrcmp(argv[1], "--helper")) return runHelper();
    if (argc > 1 && !qstrcmp(argv[1], "--record")) { QCoreApplication a(argc, argv); return a.exec(); }
    if (argc > 1 && !qstrcmp(argv[1], "--window")) { QApplication a(argc, argv); QWidget w; w.setWindowTitle("Zed window"); w.resize(300, 200); w.show(); return a.exec(); }
    QApplication a(argc, argv); a.setApplicationName("task-manager-test"); a.setOrganizationName("task-manager-test"); a.setStyle("Fusion"); qRegisterMetaType<Snap>(); QIcon::setThemeName("breeze-dark");
    Tests t; return QTest::qExec(&t, argc, argv);
}
#include "test.moc"
