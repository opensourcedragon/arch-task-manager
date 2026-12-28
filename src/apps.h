// Turns processes into apps: names, icons, windows, groups, and how much each has used over time.
#pragma once
#include <QDir>
#include "sample.h"
#include <QDate>
#include <QIcon>
#include <QLockFile>

struct Desktop { QString id, name, icon; };
const Desktop *findDesktop(const QString &idOrName);          // by file name, window class, program or app name
QString programName(const Proc &p);                           // "firefox", "hollow_knight.exe", "night_mode.py"
QString friendlyName(const Proc &p);
QIcon appIcon(const QString &name);
QString unitOf(const QString &cgroup);                        // the systemd service or scope it runs in
QString steamGame(const QString &id, const QString &steam = QDir::homePath() + "/.local/share/Steam");     // its name, or nothing
QString prettyUnit(const QString &unit);

struct Win { int pid = 0; QString id, title, app; bool stuck = false; };
struct App {
    enum Kind { Apps, Background, System } kind = Background;
    QString key, name, icon;
    int main = 0;                                             // the process that owns the windows, or the oldest
    QList<int> procs;                                         // positions in Snapshot::procs
    QList<Win> wins;
};
QList<App> groupApps(const Snapshot &s, const QList<Win> &wins);

// The desktop's windows, from a small script inside KWin.
class Windows : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "local.TaskManager")
public:
    explicit Windows(QObject *parent = nullptr);
    ~Windows() override;
    void start();
    QList<Win> list;
    void activate(const QString &id);
    void close(const QString &id);
    void keepAbove(bool on);                                  // this program's own window
    void raiseSelf();
    static bool run(const QString &js, const QString &name, bool once = true);
public Q_SLOTS:
    Q_SCRIPTABLE void windows(const QString &json);
    Q_SCRIPTABLE void show() { Q_EMIT showAsked(); }
    Q_SCRIPTABLE void shrunk() { Q_EMIT minimised(); }        // Wayland doesn't tell a window that it was minimised
Q_SIGNALS:
    void showAsked();
    void minimised();
};

// What each app has used, by day, for 30 days. One program writes it at a time; the others read.
class History : public QObject
{
    Q_OBJECT
public:
    struct Use { double cpu = 0, net = 0, disk = 0, gpu = 0; };
    explicit History(const QString &file = {}, QObject *parent = nullptr);
    ~History() override { save(); }
    void add(const Snapshot &s);
    QHash<QString, Use> total();
    void clear();
    void save();
    QDate since() const;
    bool writing() const { return m_writer; }

private:
    void load();
    QString m_file;
    QLockFile m_lock;
    bool m_writer = false;
    QMap<QDate, QHash<QString, Use>> m_days;
    QElapsedTimer m_saved;
};
