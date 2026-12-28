// Things done to processes, services and startup entries. Each asks for your password only if it has to.
#pragma once
#include "sample.h"
#include <QWidget>
#include <functional>

struct Target { int pid = 0; quint64 start = 0; QString name; };
bool stillThere(const Target &t);                            // the same process, not a new one with its number

namespace act {
bool confirmEnd(QWidget *w, const QList<Target> &t, const QString &what);  // asks only when it would hurt
void end(QWidget *w, const QList<Target> &t, bool force = false);          // politely, then by force after 3 seconds
void suspend(QWidget *w, const QList<Target> &t, bool stop);
void setNice(QWidget *w, const QList<Target> &t, int nice);
void setEfficiency(QWidget *w, const QList<Target> &t, bool on);
void affinity(QWidget *w, const Target &t);                                // shows the processor tick boxes
bool setAffinity(int pid, const QList<int> &cpus);
QList<int> getAffinity(int pid);
void dump(QWidget *w, const Target &t);
void waits(QWidget *w, const Target &t);
void openLocation(const Proc &p);
void searchOnline(const QString &name);
void properties(QWidget *w, const Proc &p);
void runDialog(QWidget *w);
QString launch(const QString &command, bool admin);                        // empty if it worked, or what went wrong
void command(QWidget *w, const QString &program, const QStringList &args, std::function<void()> then = {});  // shows an error if it fails
}

struct Startup { QString id, name, icon, command, kind, path; bool enabled = true, desktop = false; };
QList<Startup> startupEntries();
bool setStartup(const Startup &s, bool on);                  // for .desktop entries

struct Service { QString id, description, active, sub, startup; int pid = 0; bool user = false; };
QList<Service> services(bool user);
