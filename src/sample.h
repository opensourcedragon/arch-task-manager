// Reads what the computer is doing, from /proc and /sys, on its own thread.
#pragma once
#include <QHash>
#include <QMap>
#include <QObject>
#include <QSharedPointer>
#include <QStringList>
#include <QElapsedTimer>

class QProcess;
class QTimer;

struct Proc {
    int pid = 0, ppid = 0, uid = 0, nice = 0, policy = 0, threads = 0, handles = 0;
    char state = '?';
    bool kernel = false, ioKnown = false;
    quint64 start = 0;                 // clock ticks after boot: with the pid, this names one process for ever
    QString comm, exe, cgroup, engine; // engine: the part of the graphics card it uses most
    QStringList cmd;
    double cpu = 0, disk = 0, net = 0, gpu = 0;       // % of the whole computer, bytes/s, bytes/s, %
    double cpuTime = 0;                                // seconds since it started
    quint64 mem = 0, vram = 0;                         // bytes only it uses; graphics memory
    double dCpu = 0, dDisk = 0, dNet = 0, dGpu = 0;    // since the last sample: seconds, bytes, bytes, seconds
};
struct Disk { QString name, model, type; quint64 size = 0; double active = 0, read = 0, write = 0, response = 0, temp = 0; };
struct Net { QString name; bool wifi = false; double rx = 0, tx = 0; };
struct Gpu {
    QString pci, name, driver; double busy = 0, temp = 0, power = 0, fan = -1, mhz = 0;
    quint64 vramUsed = 0, vramTotal = 0, sharedUsed = 0, sharedTotal = 0; QMap<QString, double> engines;
};
struct Snapshot {
    double dt = 0;
    QList<Proc> procs;
    double cpu = 0, kernel = 0, mhz = 0, cpuTemp = 0, cpuWatts = -1, uptime = 0;
    QList<double> cores, coresKernel;
    int threads = 0; quint64 handles = 0;
    QHash<QString, quint64> mem;       // /proc/meminfo, in bytes
    quint64 zramData = 0, zramUsed = 0;
    QList<Disk> disks; QList<Net> nets; QList<Gpu> gpus;
    bool full = false;                 // the root helper is running
    double memUsed() const { return double(mem.value("MemTotal") - mem.value("MemAvailable")); }
};
using Snap = QSharedPointer<const Snapshot>;
Q_DECLARE_METATYPE(Snap)

class Sampler : public QObject
{
    Q_OBJECT
public:
    explicit Sampler(QObject *parent = nullptr);
    Snap take();                        // one reading, straight away
public Q_SLOTS:
    void setInterval(int ms);           // 0 pauses
    void startHelper(const QString &program);
    void stopHelper();
Q_SIGNALS:
    void ready(const Snap &s);
    void helperChanged(bool on, const QString &problem);

private:
    struct Old {
        quint64 start = 0, ticks = 0, io = 0; QString comm, exe, cgroup; QStringList cmd; bool kernel = false, ioSeen = false;
        QList<QByteArray> drm; double drmAt = -100;
    };
    void readProcs(Snapshot &s);
    void readDevices(Snapshot &s);
    void readSockets(Snapshot &s);
    void helperLine(const QByteArray &line);

    QTimer *m_timer = nullptr;
    QElapsedTimer m_clock;
    double m_last = -1;
    int m_count = 0;
    QHash<int, Old> m_old;
    QHash<QByteArray, QHash<QString, quint64>> m_drm;       // graphics clients: busy time by engine
    QHash<QString, QList<quint64>> m_cpu, m_disk, m_net;
    QHash<QByteArray, quint64> m_socket;                     // connections: bytes so far
    QHash<int, double> m_socketRate;
    QProcess *m_helper = nullptr;
    bool m_full = false;
    double m_helperT = 0, m_helperNewT = 0;
    QHash<int, quint64> m_hNet, m_hNetNew, m_hNetOld, m_hIo, m_hIoNew;
    QHash<int, double> m_hNetRate;
    quint64 m_hWatt = 0, m_hWattNew = 0; double m_watts = -1;
};

int runHelper();   // the root part (helper.cpp)
QByteArray slurp(const QString &path);
