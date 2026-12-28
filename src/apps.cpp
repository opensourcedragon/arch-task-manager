#include "apps.h"
#include "theme.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <algorithm>

static QString squash(const QString &s)
{
    QString o;
    for (QChar c : s) if (c.isLetterOrNumber()) o += c.toLower();
    return o;
}

const Desktop *findDesktop(const QString &q)
{
    static QList<Desktop> all;
    static QHash<QString, int> by, names;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation)) {
            QDirIterator it(dir, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
            while (it.hasNext()) {
                const QString path = it.next();
                Desktop d; d.id = QFileInfo(path).completeBaseName();
                QString exec, cls; bool main = false, hidden = false;
                for (const QByteArray &raw : slurp(path).split('\n')) {
                    const QString l = QString::fromUtf8(raw).trimmed();
                    if (l.startsWith('[')) main = l == "[Desktop Entry]";
                    else if (!main) continue;
                    else if (l.startsWith("Name=")) d.name = l.mid(5);
                    else if (l.startsWith("Icon=")) d.icon = l.mid(5);
                    else if (l.startsWith("Exec=")) exec = l.mid(5);
                    else if (l.startsWith("StartupWMClass=")) cls = l.mid(15);
                    else if (l == "NoDisplay=true" || l == "Hidden=true") hidden = true;
                }
                if (d.name.isEmpty()) continue;
                all << d;
                const int n = all.size() - 1;
                auto put = [n](const QString &k) { if (!k.isEmpty() && !by.contains(k.toLower())) by.insert(k.toLower(), n); };
                put(d.id); put(cls);
                if (hidden) continue;
                names.insert(squash(d.name), n);
                // The program it starts, unless that's a launcher that starts many things.
                static const QStringList launchers = {"env", "steam", "flatpak", "sh", "bash", "python", "python3", "java", "electron", "xdg-open", "pkexec", "systemsettings", "kcmshell6", "wine"};
                QStringList words = exec.remove('"').split(' ', Qt::SkipEmptyParts);
                while (!words.isEmpty() && (words[0] == "env" || words[0].contains('='))) words.removeFirst();
                if (!words.isEmpty()) if (const QString prog = words[0].section('/', -1); !launchers.contains(prog) || words.size() == 1 || (prog == "steam" && words.value(1) == "%U")) put(prog);
            }
        }
    }
    if (q.isEmpty()) return nullptr;
    int i = by.value(q.toLower(), -1);
    if (i < 0) i = names.value(squash(q.endsWith(".exe", Qt::CaseInsensitive) ? q.chopped(4) : q), -1);
    if (i < 0 && q.endsWith(".exe", Qt::CaseInsensitive)) {     // GhostOfTsushima.exe is "Ghost of Tsushima DIRECTOR'S CUT"
        const QString k = squash(q.chopped(4));
        if (k.size() > 7) for (auto n = names.cbegin(); n != names.cend() && i < 0; ++n) if (n.key().startsWith(k)) i = n.value();
    }
    return i < 0 ? nullptr : &all[i];
}

QString programName(const Proc &p)
{
    if (p.kernel) return p.comm;
    for (int i = 0; i < std::min<int>(p.cmd.size(), 3); ++i)     // Windows programs, under Wine or Proton
        if (p.cmd[i].endsWith(".exe", Qt::CaseInsensitive)) return p.cmd[i].section(QRegularExpression("[/\\\\]"), -1);
    const QString exe = p.exe.isEmpty() ? QString() : p.exe.section('/', -1);
    static const QRegularExpression runner(QStringLiteral("^(python[\\d.]*|node|bash|sh|dash|zsh|perl|ruby|electron\\d*|gjs|java)$"));
    if (runner.match(exe).hasMatch())
        for (int i = 1; i < p.cmd.size(); ++i) {
            const QString &a = p.cmd[i];
            if (a == "-c" || a == "-e") break;
            if (a == "-m" && i + 1 < p.cmd.size()) return p.cmd[i + 1];
            if (a.startsWith('-')) continue;
            if (!a.contains('/') && !a.contains('.')) break;
            const QString f = a.section('/', -1, -1, QString::SectionSkipEmpty);
            static const QStringList dull = {"app.asar", "main.js", "index.js", "cli.js", "server.js", "app", "main.py", "__main__.py"};
            return dull.contains(f) && a.count('/') > 1 ? a.section('/', -2, -2) + '/' + f : f;
        }
    static const QRegularExpression version(QStringLiteral("^[\\d.]+$"));     // .../claude/versions/2.1.358
    if (!exe.isEmpty() && !version.match(exe).hasMatch()) return exe;
    if (!p.cmd.isEmpty()) if (QString a = p.cmd[0].section(' ', 0, 0).section('/', -1).remove(':'); a.startsWith(p.comm.left(14))) return a;
    return p.comm;
}

QString friendlyName(const Proc &p)
{
    const QString n = programName(p);
    if (p.kernel) return n;
    const Desktop *d = findDesktop(n);
    return d ? d->name : n;
}

QIcon appIcon(const QString &name)
{
    static QHash<QString, QIcon> cache;
    auto it = cache.constFind(name);
    if (it != cache.cend()) return *it;
    QIcon i;
    if (const Desktop *d = findDesktop(name)) i = d->icon.startsWith('/') ? QIcon(d->icon) : QIcon::fromTheme(d->icon);
    if (i.isNull() && !name.isEmpty()) i = QIcon::fromTheme(name.toLower());
    if (i.isNull()) i = glyph("program");
    cache.insert(name, i);
    return i;
}

QString unitOf(const QString &cgroup)
{
    const QStringList parts = cgroup.split('/');
    for (int i = parts.size() - 1; i >= 0; --i)
        if (parts[i].endsWith(".service") || parts[i].endsWith(".scope")) return parts[i];
    return {};
}

// The app something belongs to: a terminal's tabs each have a scope of their own inside the terminal's.
static QString appUnit(const QString &cgroup)
{
    for (const QString &part : cgroup.split('/')) if (part.startsWith("app-") && (part.endsWith(".scope") || part.endsWith(".service"))) return part;
    return unitOf(cgroup);
}

QString steamGame(const QString &id, const QString &steam)
{
    static QHash<QString, QString> known;
    if (const QString n = known.value(steam + id); !n.isEmpty()) return n;
    static const QRegularExpression path(QStringLiteral("\"path\"\\s+\"([^\"]+)\"")), name(QStringLiteral("\"name\"\\s+\"([^\"]+)\""));
    QStringList dirs{steam};
    for (auto m = path.globalMatch(QString::fromUtf8(slurp(steam + "/steamapps/libraryfolders.vdf"))); m.hasNext();) dirs << m.next().captured(1);
    for (const QString &d : std::as_const(dirs))
        if (const auto m = name.match(QString::fromUtf8(slurp(d + "/steamapps/appmanifest_" + id + ".acf"))); m.hasMatch()) return known[steam + id] = m.captured(1);
    return {};
}
static QString steamId(const QString &s)                 // from "steam-app2215430" or "steam_app_2215430"
{
    static const QRegularExpression re(QStringLiteral("^steam[-_]app_?(\\d+)$"));
    return re.match(s).captured(1);
}

QString prettyUnit(const QString &unit)
{
    QString u = unit;
    static const QRegularExpression esc(QStringLiteral("\\\\x([0-9a-f]{2})")), tail(QStringLiteral("(@[^.]*)?\\.(service|scope)$")), pid(QStringLiteral("-\\d+$"));
    u.remove(tail);
    for (auto m = esc.match(u); m.hasMatch(); m = esc.match(u)) u.replace(m.capturedStart(), 4, QChar(m.captured(1).toInt(nullptr, 16)));
    static const QRegularExpression bus(QStringLiteral("^dbus-:[\\d.]+-"));
    u.remove(bus);
    if (u.startsWith("app-")) { u = u.mid(4); u.remove(pid); }
    if (const QString id = steamId(u); !id.isEmpty()) if (const QString n = steamGame(id); !n.isEmpty()) return n;
    if (const Desktop *d = findDesktop(u)) return d->name;
    if (u.startsWith("plasma-")) u = u.mid(7);
    if (const Desktop *d = findDesktop(u)) return d->name;
    return u;
}

QList<App> groupApps(const Snapshot &s, const QList<Win> &wins)
{
    QHash<int, int> at;                                    // pid -> position
    for (int i = 0; i < s.procs.size(); ++i) at.insert(s.procs[i].pid, i);
    QList<App> out;
    QHash<QString, int> index;
    QHash<int, int> owner;                                 // pid with windows -> app
    for (const Win &w : wins) {
        if (!at.contains(w.pid)) continue;
        if (!owner.contains(w.pid)) {
            const Proc &p = s.procs[at[w.pid]];
            App a; a.kind = App::Apps; a.key = QStringLiteral("w%1").arg(w.pid); a.main = w.pid;
            const Desktop *d = findDesktop(w.app);
            if (!d) d = findDesktop(programName(p));
            a.name = d ? d->name : programName(p);
            a.icon = d ? d->id : programName(p);
            if (const QString id = steamId(w.app); !id.isEmpty()) if (const QString n = steamGame(id); !n.isEmpty()) { a.name = n; a.icon = "steam_icon_" + id; }
            owner.insert(w.pid, out.size());
            out << a;
        }
        out[owner[w.pid]].wins << w;
    }
    auto isApp = [](const QString &unit) { return unit.startsWith("app-") || unit.endsWith(".service"); };
    for (int i = 0; i < s.procs.size(); ++i) {
        const Proc &p = s.procs[i];
        const QString unit = appUnit(p.cgroup);
        int found = -1;
        for (int pid = p.pid, hops = 0; found < 0 && pid > 1 && hops < 64; ++hops) {   // started by something with a window?
            const auto o = owner.constFind(pid);
            const auto q = at.constFind(pid);
            if (q == at.cend()) break;
            if (o != owner.cend()) {
                // ...unless systemd runs it as an app or service of its own
                if (const QString theirs = appUnit(s.procs[*q].cgroup); theirs == unit || !isApp(unit)) found = *o;
                break;
            }
            pid = s.procs[*q].ppid;
        }
        if (found >= 0) { out[found].procs << i; continue; }
        App a;
        const bool system = p.kernel || !p.cgroup.startsWith("/user.slice");
        a.kind = system ? App::System : App::Background;
        if (p.kernel) { a.key = "kernel"; a.name = "Linux kernel"; }
        else if (!unit.isEmpty() && unit != "init.scope" && !unit.startsWith("session-")) { a.key = p.cgroup.section(unit, 0, 0) + unit; a.name = prettyUnit(unit); }
        else { a.key = QStringLiteral("p%1").arg(p.pid); a.name = friendlyName(p); }
        if (!index.contains(a.key)) { a.main = p.pid; a.icon = p.kernel ? QStringLiteral("system-run") : programName(p); index.insert(a.key, out.size()); out << a; }
        App &g = out[index[a.key]];
        g.procs << i;
        if (p.start < s.procs[at[g.main]].start) { g.main = p.pid; if (!p.kernel) g.icon = programName(p); }
    }
    for (App &a : out)
        if (a.procs.size() == 1 && a.kind != App::Apps && !s.procs[a.procs[0]].kernel) {
            if (const Desktop *d = findDesktop(programName(s.procs[a.procs[0]]))) { a.name = d->name; a.icon = d->id; }
        } else if (a.kind == App::Background)
            if (const Desktop *d = findDesktop(a.name)) a.icon = d->id;
    static const QRegularExpression game(QStringLiteral("app-steam-app(\\d+)-"));
    for (App &a : out) if (const auto m = game.match(a.key); m.hasMatch()) a.icon = "steam_icon_" + m.captured(1);
    return out;
}

// ---- windows

Windows::Windows(QObject *parent) : QObject(parent) {}

bool Windows::run(const QString &js, const QString &name, bool once)
{
    QDBusInterface kwin("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting");
    if (!kwin.isValid()) return false;
    QTemporaryFile f(QDir::tempPath() + "/task-manager-XXXXXX.js");
    if (!f.open()) return false;
    f.write(js.toUtf8()); f.flush();
    kwin.call("unloadScript", name);
    const QDBusReply<int> id = kwin.call("loadScript", f.fileName(), name);
    if (!id.isValid() || id.value() < 0) return false;
    QDBusInterface script("org.kde.KWin", QStringLiteral("/Scripting/Script%1").arg(id.value()), "org.kde.kwin.Script");
    const bool ok = script.call("run").type() != QDBusMessage::ErrorMessage;
    if (once) kwin.call("unloadScript", name);
    return ok;
}

static QString quoted(const QString &s) { return QString::fromUtf8(QJsonDocument(QJsonArray{s}).toJson(QJsonDocument::Compact)).mid(1).chopped(1); }

void Windows::start()
{
    QDBusConnection::sessionBus().registerObject("/Windows", this, QDBusConnection::ExportScriptableSlots);
    run(QStringLiteral(R"(
function send() {
    const out = [];
    for (const w of workspace.windowList())
        if (w.normalWindow || w.dialog) out.push({pid: w.pid, id: String(w.internalId), title: w.caption, app: String(w.desktopFileName || w.resourceClass), stuck: !!w.unresponsive, skip: w.skipTaskbar});
    callDBus("%1", "/Windows", "local.TaskManager", "windows", JSON.stringify(out));
}
function watch(w) {
    w.captionChanged.connect(send);
    if (w.pid === %2 && w.normalWindow) w.minimizedChanged.connect(() => { if (w.minimized) callDBus("%1", "/Windows", "local.TaskManager", "shrunk"); });
    if (w.unresponsiveChanged) w.unresponsiveChanged.connect(send);
}
workspace.windowList().forEach(watch);
workspace.windowAdded.connect(w => { watch(w); send(); });
workspace.windowRemoved.connect(send);
send();
)").arg(QDBusConnection::sessionBus().baseService()).arg(QCoreApplication::applicationPid()), "task-manager-watch", false);
}
Windows::~Windows()
{
    QDBusInterface kwin("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting");
    if (kwin.isValid()) kwin.call("unloadScript", "task-manager-watch");
}
void Windows::windows(const QString &json)
{
    list.clear();
    for (const QJsonValue &v : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QJsonObject o = v.toObject();
        if (o["skip"].toBool() || o["pid"].toInt() <= 0) continue;
        list << Win{o["pid"].toInt(), o["id"].toString(), o["title"].toString(), o["app"].toString(), o["stuck"].toBool()};
    }
}
void Windows::activate(const QString &id) { run("for (const w of workspace.windowList()) if (String(w.internalId) === " + quoted(id) + ") { w.minimized = false; workspace.activeWindow = w; }", "task-manager-once"); }
void Windows::close(const QString &id) { run("for (const w of workspace.windowList()) if (String(w.internalId) === " + quoted(id) + ") w.closeWindow();", "task-manager-once"); }
static QString own(const QString &what) { return QStringLiteral("for (const w of workspace.windowList()) if (w.pid === %1 && w.normalWindow) { %2 }").arg(QCoreApplication::applicationPid()).arg(what); }
void Windows::keepAbove(bool on) { run(own(on ? "w.keepAbove = true;" : "w.keepAbove = false;"), "task-manager-once"); }
void Windows::raiseSelf() { run(own("w.minimized = false; workspace.activeWindow = w;"), "task-manager-once"); }

// ---- history

static QString historyFile() { const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/task-manager"; QDir().mkpath(d); return d + "/history.json"; }

History::History(const QString &file, QObject *parent) : QObject(parent), m_file(file.isEmpty() ? historyFile() : file), m_lock(m_file + ".lock")
{
    m_lock.setStaleLockTime(0);
    m_writer = m_lock.tryLock(0);
    load();
    m_saved.start();
}
void History::load()
{
    m_days.clear();
    const QJsonObject days = QJsonDocument::fromJson(slurp(m_file)).object();
    for (auto d = days.begin(); d != days.end(); ++d) {
        const QDate date = QDate::fromString(d.key(), Qt::ISODate);
        if (!date.isValid() || date.daysTo(QDate::currentDate()) > 30) continue;
        const QJsonObject apps = d.value().toObject();
        for (auto a = apps.begin(); a != apps.end(); ++a) { const QJsonArray v = a.value().toArray(); m_days[date][a.key()] = {v[0].toDouble(), v[1].toDouble(), v[2].toDouble(), v[3].toDouble()}; }
    }
}
void History::add(const Snapshot &s)
{
    if (!m_writer) {
        if (!(m_writer = m_lock.tryLock(0))) { if (m_saved.elapsed() > 30000) { load(); m_saved.restart(); } return; }
        load();                                              // the other one has just stopped: carry on from its figures
    }
    auto &day = m_days[QDate::currentDate()];
    for (const Proc &p : s.procs) {
        if (p.kernel || (p.dCpu <= 0 && p.dNet <= 0 && p.dDisk <= 0 && p.dGpu <= 0)) continue;
        Use &u = day[programName(p)];
        u.cpu += p.dCpu; u.net += p.dNet; u.disk += p.dDisk; u.gpu += p.dGpu;
    }
    if (m_saved.elapsed() > 60000) save();
}
QHash<QString, History::Use> History::total()
{
    QHash<QString, Use> t;
    for (const auto &day : std::as_const(m_days))
        for (auto a = day.cbegin(); a != day.cend(); ++a) { Use &u = t[a.key()]; u.cpu += a->cpu; u.net += a->net; u.disk += a->disk; u.gpu += a->gpu; }
    return t;
}
QDate History::since() const { return m_days.isEmpty() ? QDate::currentDate() : m_days.firstKey(); }
void History::clear() { m_days.clear(); save(); }
void History::save()
{
    m_saved.restart();
    if (!m_writer) return;
    while (!m_days.isEmpty() && m_days.firstKey().daysTo(QDate::currentDate()) > 30) m_days.erase(m_days.begin());
    QJsonObject days;
    for (auto d = m_days.cbegin(); d != m_days.cend(); ++d) {
        QJsonObject apps;
        for (auto a = d->cbegin(); a != d->cend(); ++a) if (a->cpu >= 0.05 || a->net > 0 || a->disk > 0) apps[a.key()] = QJsonArray{a->cpu, a->net, a->disk, a->gpu};
        days[d.key().toString(Qt::ISODate)] = apps;
    }
    QSaveFile f(m_file);
    if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument(days).toJson(QJsonDocument::Compact)); f.commit(); }
}
