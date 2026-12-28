#include "actions.h"
#include "apps.h"
#include "theme.h"
#include <QCheckBox>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QComboBox>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <csignal>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static quint64 startOf(int pid)
{
    const QByteArray s = slurp(QStringLiteral("/proc/%1/stat").arg(pid));
    const QList<QByteArray> f = s.mid(s.lastIndexOf(')') + 2).split(' ');
    return f.size() > 19 && f[0] != "Z" ? f[19].toULongLong() : 0;
}
bool stillThere(const Target &t) { return t.pid > 1 && t.start && startOf(t.pid) == t.start; }

static QList<int> tasks(int pid)          // on Linux, priority and processors are set for each thread
{
    QList<int> l;
    for (const QString &t : QDir(QStringLiteral("/proc/%1/task").arg(pid)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) l << t.toInt();
    return l;
}
static QStringList strings(const QList<int> &l) { QStringList s; for (int i : l) s << QString::number(i); return s; }

void act::command(QWidget *w, const QString &program, const QStringList &args, std::function<void()> then)
{
    auto *p = new QProcess;
    QPointer<QWidget> parent = w;
    QObject::connect(p, &QProcess::finished, p, [p, parent, then](int code) {
        const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
        p->deleteLater();
        if (code && code != 126 && parent) QMessageBox::warning(parent, "Task Manager", err.isEmpty() ? QStringLiteral("That didn't work (code %1).").arg(code) : err);
        if (then && parent) then();
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p, parent, program](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        p->deleteLater();
        if (parent) QMessageBox::warning(parent, "Task Manager", program + " isn't installed.");
    });
    p->start(program, args);
}

static void signalAll(QWidget *w, const QList<Target> &t, int sig)
{
    QList<int> denied;
    for (const Target &x : t) if (stillThere(x) && ::kill(x.pid, sig) != 0 && errno == EPERM) denied << x.pid;
    if (!denied.isEmpty()) act::command(w, "pkexec", QStringList{"kill", QStringLiteral("-%1").arg(sig), "--"} + strings(denied));
}

bool act::confirmEnd(QWidget *w, const QList<Target> &t, const QString &what)
{
    static const QHash<QString, QString> vital = {
        {"systemd", "your whole session"}, {"kwin_wayland", "every open window (you'd be signed out and lose unsaved work)"}, {"kwin_wayland_wr", "every open window"},
        {"startplasma-way", "every open window"}, {"plasma_session", "your desktop session"}, {"Xwayland", "games and older apps"}, {"dbus-broker", "most of the desktop"},
        {"dbus-broker-lau", "most of the desktop"}, {"systemd-logind", "every session"}, {"plasmashell", "the taskbar and desktop (it normally comes back)"}, {"pipewire", "all sound"}, {"NetworkManager", "the network"}};
    QStringList warn;
    for (const Target &x : t) {
        const QString comm = QString::fromUtf8(slurp(QStringLiteral("/proc/%1/comm").arg(x.pid)).trimmed());
        if (vital.contains(comm)) warn << QStringLiteral("%1 runs %2.").arg(comm, vital[comm]);
        if (x.pid == QCoreApplication::applicationPid()) warn << "This is Task Manager itself.";
    }
    warn.removeDuplicates();
    if (warn.isEmpty()) return true;
    return QMessageBox::warning(w, "End " + what + "?", warn.join('\n') + "\n\nEnd it anyway?", QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
}

void act::end(QWidget *w, const QList<Target> &t, bool force)
{
    signalAll(w, t, force ? SIGKILL : SIGTERM);
    for (const Target &x : t) if (stillThere(x) && !force) ::kill(x.pid, SIGCONT);      // a suspended one can't leave otherwise
    if (!force) QTimer::singleShot(3000, qApp, [t, p = QPointer<QWidget>(w)] {
        QList<Target> left;
        for (const Target &x : t) if (stillThere(x)) left << x;
        if (!left.isEmpty()) signalAll(p, left, SIGKILL);
    });
}
void act::suspend(QWidget *w, const QList<Target> &t, bool stop) { signalAll(w, t, stop ? SIGSTOP : SIGCONT); }

void act::setNice(QWidget *w, const QList<Target> &t, int nice)
{
    QList<int> denied;
    for (const Target &x : t) {
        if (!stillThere(x)) continue;
        for (int id : tasks(x.pid)) if (::setpriority(PRIO_PROCESS, id, nice) != 0 && (errno == EACCES || errno == EPERM)) denied << id;
    }
    if (!denied.isEmpty()) command(w, "pkexec", QStringList{"renice", "-n", QString::number(nice), "-p"} + strings(denied));
}

void act::setEfficiency(QWidget *w, const QList<Target> &t, bool on)
{
    // Only runs when nothing else wants the processor, and waits its turn for the disk.
    QStringList denied;
    for (const Target &x : t) {
        if (!stillThere(x)) continue;
        for (int id : tasks(x.pid)) {
            sched_param sp{};
            if (::sched_setscheduler(id, on ? SCHED_IDLE : SCHED_OTHER, &sp) != 0 && errno == EPERM) denied << QString::number(id);
            ::syscall(SYS_ioprio_set, 1, id, on ? 3 << 13 : 0);
        }
    }
    if (!denied.isEmpty()) command(w, "pkexec", QStringList{"sh", "-c", "for t in \"$@\"; do chrt " + QString(on ? "--idle" : "--other") + " -p 0 \"$t\"; done", "_"} + denied);
}

QList<int> act::getAffinity(int pid)
{
    cpu_set_t set; QList<int> l;
    if (::sched_getaffinity(pid, sizeof set, &set) == 0) for (int i = 0; i < CPU_SETSIZE; ++i) if (CPU_ISSET(i, &set)) l << i;
    return l;
}
bool act::setAffinity(int pid, const QList<int> &cpus)
{
    cpu_set_t set; CPU_ZERO(&set);
    for (int c : cpus) CPU_SET(c, &set);
    bool ok = true;
    for (int id : tasks(pid)) if (::sched_setaffinity(id, sizeof set, &set) != 0 && errno != ESRCH) ok = false;
    return ok;
}
void act::affinity(QWidget *w, const Target &t)
{
    QDialog d(w); d.setWindowTitle("Processor affinity");
    auto *v = new QVBoxLayout(&d);
    auto *l = new QLabel(QStringLiteral("Which processors may run “%1”?").arg(t.name)); l->setWordWrap(true); v->addWidget(l);
    auto *all = new QCheckBox("<All processors>"); v->addWidget(all);
    auto *grid = new QGridLayout; v->addLayout(grid);
    const QList<int> now = getAffinity(t.pid);
    QList<QCheckBox *> boxes;
    const int n = int(::sysconf(_SC_NPROCESSORS_ONLN));
    for (int i = 0; i < n; ++i) { auto *b = new QCheckBox(QStringLiteral("CPU %1").arg(i)); b->setChecked(now.contains(i)); grid->addWidget(b, i % ((n + 3) / 4), i / ((n + 3) / 4)); boxes << b; }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); v->addWidget(bb);
    auto check = [=] { int c = 0; for (auto *b : boxes) c += b->isChecked(); const QSignalBlocker q(all); all->setChecked(c == n); bb->button(QDialogButtonBox::Ok)->setEnabled(c > 0); };
    for (auto *b : boxes) QObject::connect(b, &QCheckBox::toggled, &d, check);
    QObject::connect(all, &QCheckBox::toggled, &d, [=](bool on) { for (auto *b : boxes) b->setChecked(on); });
    check();
    QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept); QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted || !stillThere(t)) return;
    QList<int> want; for (int i = 0; i < n; ++i) if (boxes[i]->isChecked()) want << i;
    if (!setAffinity(t.pid, want)) command(w, "pkexec", {"taskset", "-a", "-c", "-p", strings(want).join(','), QString::number(t.pid)});
}

void act::dump(QWidget *w, const Target &t)
{
    const QString file = QFileDialog::getSaveFileName(w, "Create memory dump file", QDir::homePath() + '/' + QString(t.name).replace('/', '-') + ".core");
    if (file.isEmpty() || !stillThere(t)) return;
    // Reading another program's memory needs root. The file is handed to you afterwards.
    command(w, "pkexec", {"sh", "-c", "gcore -o \"$1\" \"$2\" >/dev/null 2>&1 && mv \"$1.$2\" \"$1\" && chown \"$3\" \"$1\" && chmod 600 \"$1\" || { echo 'The dump could not be made (it needs gdb).' >&2; exit 1; }", "_", file, QString::number(t.pid), QString::number(::getuid())},
            [w, file] { if (QFileInfo::exists(file)) QMessageBox::information(w, "Task Manager", "Saved to " + file + "\n\nIt holds everything the program had in memory, which can include passwords."); });
}

void act::waits(QWidget *w, const Target &t)
{
    QString text;
    static const QHash<QString, QString> states = {{"R", "running"}, {"S", "waiting"}, {"D", "waiting for a device (can't be interrupted)"}, {"T", "suspended"}, {"t", "stopped by a debugger"}, {"Z", "ended"}, {"I", "idle"}};
    for (int id : tasks(t.pid)) {
        const QString base = QStringLiteral("/proc/%1/task/%2").arg(t.pid).arg(id);
        const QByteArray s = slurp(base + "/stat"), wch = slurp(base + "/wchan").trimmed();
        const QString st = QString::fromLatin1(s.mid(s.lastIndexOf(')') + 2, 1));
        text += QStringLiteral("%1  %2  %3%4\n").arg(id, -8).arg(QString::fromUtf8(slurp(base + "/comm").trimmed()), -16).arg(states.value(st, st), wch.isEmpty() || wch == "0" ? QString() : "  in " + QString::fromLatin1(wch));
    }
    QDialog d(w); d.setWindowTitle("What " + t.name + " is waiting for"); d.resize(640, 420);
    auto *v = new QVBoxLayout(&d); auto *e = new QPlainTextEdit(text); e->setReadOnly(true); e->setFont(QFont("monospace")); e->setLineWrapMode(QPlainTextEdit::NoWrap);
    v->addWidget(new QLabel("Each thread, what it's doing, and where in Linux it's waiting:")); v->addWidget(e);
    d.exec();
}

void act::openLocation(const Proc &p)
{
    QString path = p.exe;
    if (const QString n = programName(p); n.endsWith(".exe", Qt::CaseInsensitive))      // a Windows program: its own file, not Wine's
        for (const QString &a : p.cmd) {
            QString f = QString(a).replace('\\', '/');
            if (f.startsWith("Z:", Qt::CaseInsensitive)) f = f.mid(2);
            if (f.startsWith('/') && f.endsWith(n) && QFileInfo::exists(f)) { path = f; break; }
        }
    if (path.isEmpty()) return;
    QDBusInterface fm("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1");
    if (fm.call("ShowItems", QStringList{QUrl::fromLocalFile(path).toString()}, QString()).type() == QDBusMessage::ErrorMessage) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path()));
}
void act::searchOnline(const QString &name) { QDesktopServices::openUrl(QUrl("https://duckduckgo.com/?q=" + QString::fromLatin1(QUrl::toPercentEncoding(name + " linux process")))); }

void act::properties(QWidget *w, const Proc &p)
{
    QDialog d(w); d.setWindowTitle(programName(p) + " properties"); d.setMinimumWidth(520);
    auto *f = new QFormLayout(&d);
    auto row = [f](const QString &k, const QString &v) { auto *l = new QLabel(v.isEmpty() ? "–" : v); l->setTextFormat(Qt::PlainText); l->setWordWrap(true); l->setTextInteractionFlags(Qt::TextSelectableByMouse); f->addRow(k, l); };
    const QString base = QStringLiteral("/proc/%1").arg(p.pid);
    row("Name", friendlyName(p)); row("Program", p.exe);
    if (!p.exe.isEmpty()) {
        const QFileInfo i(p.exe);
        row("Size", QLocale().formattedDataSize(i.size())); row("Changed", QLocale().toString(i.lastModified(), QLocale::ShortFormat));
        QProcess q; q.start("pacman", {"-Qo", p.exe}); q.waitForFinished(3000);
        row("Package", q.exitCode() ? QStringLiteral("Not from the package manager") : QString::fromUtf8(q.readAllStandardOutput()).section(" is owned by ", 1).trimmed());
    }
    row("Command", p.cmd.join(' ').left(1500)); row("Folder", QFile::symLinkTarget(base + "/cwd"));
    const double up = slurp("/proc/uptime").split(' ')[0].toDouble();
    row("Started", QLocale().toString(QDateTime::currentDateTime().addMSecs(-qint64((up - double(p.start) / ::sysconf(_SC_CLK_TCK)) * 1000)), QLocale::ShortFormat));
    row("Started by", QString::number(p.ppid) + "  " + QString::fromUtf8(slurp(QStringLiteral("/proc/%1/comm").arg(p.ppid)).trimmed()));
    row("Service", unitOf(p.cgroup));
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close); f->addRow(bb); QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    d.exec();
}

QString act::launch(const QString &command, bool admin)
{
    QString c = command.trimmed();
    if (c.isEmpty()) return "Type the name of a program, folder, document or website.";
    if (c == "~" || c.startsWith("~/")) c = QDir::homePath() + c.mid(1);
    if (!admin) {
        if (QFileInfo i(c); i.exists() && (i.isDir() || !i.isExecutable())) return QDesktopServices::openUrl(QUrl::fromLocalFile(c)) ? QString() : "Nothing is set up to open that.";
        if (c.startsWith("http://") || c.startsWith("https://") || c.startsWith("www.")) return QDesktopServices::openUrl(QUrl::fromUserInput(c)) ? QString() : "It couldn't be opened.";
    }
    const QStringList words = QFileInfo::exists(c) ? QStringList{c} : QProcess::splitCommand(c);
    if (words.isEmpty()) return "Check the quote marks.";
    const QString prog = QStandardPaths::findExecutable(words[0]);
    if (prog.isEmpty()) {
        if (const Desktop *d = findDesktop(c); d && !admin) return QProcess::startDetached("gtk-launch", {d->id}) || QProcess::startDetached("kioclient", {"exec", "applications:" + d->id + ".desktop"}) ? QString() : "It couldn't be started.";
        return QStringLiteral("Linux can't find “%1”. Check the name and try again.").arg(words[0]);
    }
    // Through the shell, so quote marks, ~ and pipes work as they do in a terminal.
    const QStringList args{"-c", QFileInfo::exists(c) ? "exec '" + QString(c).replace("'", "'\\''") + "'" : c};
    const QString shell = "/bin/sh";
    if (admin) {
        QStringList env{"env"};
        for (const char *v : {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR", "XDG_CURRENT_DESKTOP"}) if (qEnvironmentVariableIsSet(v)) env << QString::fromLatin1(v) + '=' + qEnvironmentVariable(v);
        return QProcess::startDetached("pkexec", env + QStringList{shell} + args) ? QString() : "pkexec isn't installed.";
    }
    // In a scope of its own, so it isn't counted as part of Task Manager.
    const auto *bus = QDBusConnection::sessionBus().interface();
    if (bus && bus->isServiceRegistered("org.freedesktop.systemd1") && QProcess::startDetached("systemd-run", QStringList{"--user", "--scope", "--collect", "--quiet", "--slice=app.slice", QStringLiteral("--unit=app-%1-%2").arg(QFileInfo(prog).fileName().remove(QRegularExpression("[^A-Za-z0-9_.]"))).arg(QDateTime::currentMSecsSinceEpoch()), "--", shell} + args, QDir::homePath())) return {};
    return QProcess::startDetached(shell, args, QDir::homePath()) ? QString() : "It couldn't be started.";
}

void act::runDialog(QWidget *w)
{
    QDialog d(w); d.setWindowTitle("Run new task"); d.setMinimumWidth(440);
    auto *v = new QVBoxLayout(&d); v->setSpacing(10);
    auto *l = new QLabel("Type the name of a program, folder, document or website, and Task Manager will open it for you."); l->setWordWrap(true); v->addWidget(l);
    auto *e = new QComboBox; e->setEditable(true); e->setInsertPolicy(QComboBox::NoInsert);
    QSettings set; const QStringList old = set.value("run").toStringList(); e->addItems(old); e->setCurrentText(old.value(0)); v->addWidget(e);
    auto *admin = new QCheckBox("Run this task as administrator (asks for your password)"); v->addWidget(admin);
    auto *problem = new QLabel; problem->setWordWrap(true); problem->setObjectName("problem"); problem->hide(); v->addWidget(problem);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); auto *browse = bb->addButton("Browse…", QDialogButtonBox::ActionRole); v->addWidget(bb);
    QObject::connect(browse, &QPushButton::clicked, &d, [&] { const QString f = QFileDialog::getOpenFileName(&d, "Browse", QDir::homePath()); if (!f.isEmpty()) e->setCurrentText(f); });
    QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    QObject::connect(bb, &QDialogButtonBox::accepted, &d, [&] {
        const QString err = launch(e->currentText(), admin->isChecked());
        if (!err.isEmpty()) { problem->setText(err); problem->show(); return; }
        QStringList now = old; now.removeAll(e->currentText()); now.prepend(e->currentText()); set.setValue("run", now.mid(0, 20));
        d.accept();
    });
    e->setFocus(); e->lineEdit()->selectAll();
    d.exec();
}

// ---- startup

static QHash<QString, QString> entry(const QString &path)
{
    QHash<QString, QString> h; bool main = false;
    for (const QByteArray &raw : slurp(path).split('\n')) {
        const QString l = QString::fromUtf8(raw).trimmed();
        if (l.startsWith('[')) main = l == "[Desktop Entry]";
        else if (main && l.contains('=') && !h.contains(l.section('=', 0, 0).trimmed())) h.insert(l.section('=', 0, 0).trimmed(), l.section('=', 1).trimmed());
    }
    return h;
}
static QString autostartDir() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart"; }

QList<Startup> startupEntries()
{
    QList<Startup> out; QSet<QString> seen;
    QStringList dirs{autostartDir()};
    for (const QString &d : qEnvironmentVariable("XDG_CONFIG_DIRS", "/etc/xdg").split(':', Qt::SkipEmptyParts)) dirs << d + "/autostart";
    for (const QString &dir : std::as_const(dirs))
        for (const QFileInfo &f : QDir(dir).entryInfoList({"*.desktop"}, QDir::Files)) {
            if (seen.contains(f.fileName())) continue;
            seen.insert(f.fileName());
            const auto e = entry(f.filePath());
            const QStringList only = e.value("OnlyShowIn").split(';', Qt::SkipEmptyParts), no = e.value("NotShowIn").split(';', Qt::SkipEmptyParts);
            if ((!only.isEmpty() && !only.contains("KDE")) || no.contains("KDE")) continue;
            Startup s; s.id = f.fileName(); s.path = f.filePath(); s.desktop = true;
            s.name = e.value("Name", f.completeBaseName()); s.icon = e.value("Icon"); s.command = e.value("Exec");
            s.enabled = e.value("Hidden").toLower() != "true" && e.value("X-GNOME-Autostart-enabled").toLower() != "false";
            const bool plasma = f.fileName().startsWith("org.kde.") || only.contains("KDE") || QFileInfo::exists("/etc/xdg/autostart/" + f.fileName());
            s.kind = plasma ? "Part of the system" : "App";
            out << s;
        }
    QProcess p; p.start("systemctl", {"--user", "list-unit-files", "--type=service,timer", "--output=json", "--no-pager"}); p.waitForFinished(4000);
    for (const QJsonValue &v : QJsonDocument::fromJson(p.readAllStandardOutput()).array()) {
        const QString id = v["unit_file"].toString(), state = v["state"].toString();
        if (state != "enabled" && state != "disabled") continue;
        const bool mine = QFileInfo::exists(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/systemd/user/" + id);
        if (state == "disabled" && !mine) continue;          // the many that come with Linux and aren't in use
        out << Startup{id, id, "system-run", id, mine ? "Your background service" : "Background service", {}, state == "enabled", false};
    }
    return out;
}

bool setStartup(const Startup &s, bool on)
{
    const QString mine = autostartDir() + '/' + s.id;
    QDir().mkpath(autostartDir());
    QStringList lines = QString::fromUtf8(slurp(QFileInfo::exists(mine) ? mine : s.path)).split('\n');
    bool main = false; int head = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const QString l = lines[i].trimmed();
        if (l.startsWith('[')) { main = l == "[Desktop Entry]"; if (main) head = i; }
        else if (main && (l.startsWith("Hidden=") || l.startsWith("X-GNOME-Autostart-enabled="))) lines.removeAt(i--);
    }
    if (head < 0) return false;
    if (!on) lines.insert(head + 1, "Hidden=true");
    QSaveFile f(mine);
    return f.open(QIODevice::WriteOnly) && f.write(lines.join('\n').toUtf8()) >= 0 && f.commit();
}

QList<Service> services(bool user)
{
    const QStringList who = user ? QStringList{"--user"} : QStringList{};
    QProcess a, b;
    a.start("systemctl", who + QStringList{"show", "--no-pager", "-p", "Id,Description,ActiveState,SubState,UnitFileState,MainPID,LoadState", "*.service"});
    b.start("systemctl", who + QStringList{"list-unit-files", "--type=service", "--output=json", "--no-pager"});
    a.waitForFinished(8000); b.waitForFinished(8000);
    QList<Service> out; QSet<QString> seen;
    for (const QString &block : QString::fromUtf8(a.readAllStandardOutput()).split("\n\n")) {
        QHash<QString, QString> h;
        for (const QString &l : block.split('\n')) h.insert(l.section('=', 0, 0), l.section('=', 1));
        if (h.value("Id").isEmpty() || h.value("LoadState") == "not-found" || h.value("LoadState") == "masked") continue;
        out << Service{h["Id"], h["Description"], h["ActiveState"], h["SubState"], h["UnitFileState"], h["MainPID"].toInt(), user};
        seen.insert(h["Id"]);
    }
    for (const QJsonValue &v : QJsonDocument::fromJson(b.readAllStandardOutput()).array()) {
        const QString id = v["unit_file"].toString(), st = v["state"].toString();
        if (seen.contains(id) || id.contains("@.") || st == "alias" || st.startsWith("masked")) continue;
        out << Service{id, {}, "inactive", "dead", st, 0, user};
    }
    return out;
}
