#include "sample.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static const double HZ = sysconf(_SC_CLK_TCK);
static const quint64 PAGE = sysconf(_SC_PAGESIZE);

static QByteArray slurpC(const char *path)
{
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    QByteArray out; char buf[8192]; ssize_t n;
    while ((n = ::read(fd, buf, sizeof buf)) > 0) out.append(buf, n);
    ::close(fd);
    return out;
}
QByteArray slurp(const QString &path) { return slurpC(QFile::encodeName(path).constData()); }
static double num(const QString &path) { return slurp(path).trimmed().toDouble(); }
static QString link(const QByteArray &path)
{
    char buf[4096]; const ssize_t n = ::readlink(path.constData(), buf, sizeof buf);
    return n > 0 ? QString::fromLocal8Bit(buf, n) : QString();
}

Sampler::Sampler(QObject *parent) : QObject(parent) { m_clock.start(); }

void Sampler::setInterval(int ms)
{
    if (!m_timer) {
        m_timer = new QTimer(this);
        connect(m_timer, &QTimer::timeout, this, [this] { Q_EMIT ready(take()); });
    }
    if (ms <= 0) return m_timer->stop();
    m_timer->start(ms);
}

Snap Sampler::take()
{
    auto s = QSharedPointer<Snapshot>::create();
    const double now = m_clock.nsecsElapsed() / 1e9;
    s->dt = m_last < 0 ? 0 : now - m_last;
    m_last = now;
    s->full = m_full;
    readDevices(*s);
    readSockets(*s);
    readProcs(*s);
    ++m_count;
    return s;
}

void Sampler::readProcs(Snapshot &s)
{
    QHash<int, Old> seen;
    QHash<QByteArray, QHash<QString, quint64>> drmSeen;
    const int cpus = std::max<qsizetype>(1, s.cores.size());
    QHash<QString, Gpu *> gpuBy;
    for (Gpu &g : s.gpus) gpuBy.insert(g.pci, &g);

    DIR *dir = ::opendir("/proc");
    if (!dir) return;
    while (const dirent *e = ::readdir(dir)) {
        const int pid = atoi(e->d_name);
        if (pid <= 0) continue;
        const QByteArray base = "/proc/" + QByteArray(e->d_name);
        const QByteArray stat = slurpC((base + "/stat").constData());
        const int open = stat.indexOf('('), close = stat.lastIndexOf(')');
        if (open < 0 || close < 0) continue;            // it ended while we looked
        const QList<QByteArray> f = stat.mid(close + 2).split(' ');
        if (f.size() < 39) continue;
        Proc p;
        p.pid = pid;
        p.comm = QString::fromUtf8(stat.mid(open + 1, close - open - 1));
        p.state = f[0][0];
        p.ppid = f[1].toInt();
        p.kernel = f[6].toULongLong() & 0x00200000;      // PF_KTHREAD
        const quint64 ticks = f[11].toULongLong() + f[12].toULongLong();
        p.nice = f[16].toInt();
        p.threads = f[17].toInt();
        p.start = f[19].toULongLong();
        p.policy = f[38].toInt();
        p.cpuTime = ticks / HZ;
        struct stat st;
        if (::stat(base.constData(), &st) == 0) p.uid = int(st.st_uid);
        s.threads += p.threads;

        const auto it = m_old.constFind(pid);
        const bool known = it != m_old.cend() && it->start == p.start;
        Old o = known ? *it : Old();
        if (!known || o.comm != p.comm) {                // new, or it became another program
            o.start = p.start; o.comm = p.comm; o.kernel = p.kernel;
            o.exe = p.kernel ? QString() : link(base + "/exe");
            if (o.exe.endsWith(QLatin1String(" (deleted)"))) o.exe.chop(10);
            o.cmd.clear();
            QByteArray cmd = slurpC((base + "/cmdline").constData());
            while (cmd.endsWith('\0')) cmd.chop(1);
            if (!cmd.isEmpty()) for (const QByteArray &a : cmd.split('\0')) o.cmd << QString::fromLocal8Bit(a);
        }
        if (!known || m_count % 10 == pid % 10) o.cgroup = QString::fromUtf8(slurpC((base + "/cgroup").constData()).trimmed()).section(QLatin1Char(':'), 2);
        p.exe = o.exe; p.cmd = o.cmd; p.cgroup = o.cgroup;

        // A process that started since the last look used all its time since then.
        const bool counts = s.dt > 0 && (known || p.start / HZ > s.uptime - s.dt - 0.1);
        if (counts) p.dCpu = (ticks - (known ? o.ticks : 0)) / HZ;
        if (s.dt > 0) p.cpu = std::min(100.0, 100.0 * p.dCpu / s.dt / cpus);
        o.ticks = ticks;

        if (!p.kernel) {
            const QList<QByteArray> m = slurpC((base + "/statm").constData()).split(' ');
            if (m.size() > 2) p.mem = (m[1].toULongLong() - std::min(m[1].toULongLong(), m[2].toULongLong())) * PAGE;
            if (::stat((base + "/fd").constData(), &st) == 0 && st.st_uid == ::getuid()) p.handles = int(st.st_size);

            quint64 io = 0; bool ioOk = false;
            const QByteArray t = slurpC((base + "/io").constData());
            if (!t.isEmpty()) {
                ioOk = true;
                for (const QByteArray &l : t.split('\n'))
                    if (l.startsWith("read_bytes:") || l.startsWith("write_bytes:")) io += l.mid(l.indexOf(' ') + 1).toULongLong();
            } else if (m_full && m_hIo.contains(pid)) { ioOk = true; io = m_hIo.value(pid); }
            if (ioOk) {
                p.ioKnown = true;
                if (o.ioSeen && io >= o.io) p.dDisk = double(io - o.io);
                if (s.dt > 0) p.disk = p.dDisk / s.dt;
                o.io = io; o.ioSeen = true;
            }

            // Which of its files are the graphics card? (Looking takes a while, so not every time.)
            if (m_last - o.drmAt > 8 && p.handles < 5000) {
                o.drm.clear(); o.drmAt = m_last;
                if (DIR *fds = ::opendir((base + "/fd").constData())) {
                    while (const dirent *fe = ::readdir(fds)) {
                        if (fe->d_name[0] == '.') continue;
                        char buf[32]; const ssize_t n = ::readlinkat(::dirfd(fds), fe->d_name, buf, sizeof buf);
                        if (n > 9 && !strncmp(buf, "/dev/dri/", 9)) o.drm << fe->d_name;
                    }
                    ::closedir(fds);
                }
            }
            QMap<QString, double> engines;
            for (const QByteArray &fd : std::as_const(o.drm)) {
                QByteArray client, pci; QHash<QString, quint64> busy; quint64 vram = 0;
                for (const QByteArray &l : slurpC((base + "/fdinfo/" + fd).constData()).split('\n')) {
                    if (!l.startsWith("drm-")) continue;
                    const int c = l.indexOf(':'); const QByteArray k = l.left(c), v = l.mid(c + 1).trimmed();
                    if (k == "drm-client-id") client = v;
                    else if (k == "drm-pdev") pci = v;
                    else if (k == "drm-memory-vram" || (k == "drm-resident-vram" && !vram)) vram = v.split(' ')[0].toULongLong() * (v.endsWith("KiB") ? 1024 : v.endsWith("MiB") ? 1048576 : 1);
                    else if (k.startsWith("drm-engine-") && !k.startsWith("drm-engine-capacity")) busy[QString::fromLatin1(k.mid(11))] = v.split(' ')[0].toULongLong();
                }
                const QByteArray id = pci + '/' + client;
                if (client.isEmpty() || drmSeen.contains(id)) continue;   // the same connection, opened twice or shared
                drmSeen.insert(id, busy);
                p.vram += vram;
                if (!m_drm.contains(id) || s.dt <= 0) continue;
                const auto &was = m_drm[id];
                for (auto b = busy.cbegin(); b != busy.cend(); ++b) {
                    const quint64 w = was.value(b.key());
                    if (b.value() <= w) continue;
                    const double pct = (b.value() - w) / 1e7 / s.dt;
                    engines[b.key()] += pct;
                    if (Gpu *g = gpuBy.value(QString::fromLatin1(pci))) g->engines[b.key()] += pct;
                }
            }
            for (auto b = engines.cbegin(); b != engines.cend(); ++b)
                if (b.value() > p.gpu) { p.gpu = std::min(100.0, b.value()); p.engine = b.key(); }
            p.dGpu = p.gpu / 100 * s.dt;
        }
        p.net = (m_full ? m_hNetRate : m_socketRate).value(pid);
        p.dNet = p.net * s.dt;
        seen.insert(pid, o);
        s.procs << p;
    }
    ::closedir(dir);
    m_old = seen;
    m_drm = drmSeen;
}

// Without root: what this user's own TCP connections have carried.
void Sampler::readSockets(Snapshot &s)
{
    if (m_full) return;
    QProcess ss;
    ss.start(QStringLiteral("ss"), {"-tinpHO", "state", "connected"});
    if (!ss.waitForFinished(1500)) { ss.kill(); ss.waitForFinished(200); return; }
    static const QRegularExpression pidRe(QStringLiteral("\\(\"([^\"]*)\",pid=(\\d+)")), sent(QStringLiteral("bytes_sent:(\\d+)")), got(QStringLiteral("bytes_received:(\\d+)"));
    QHash<QByteArray, quint64> now;
    m_socketRate.clear();
    for (const QByteArray &line : ss.readAllStandardOutput().split('\n')) {
        const QList<QByteArray> w = line.simplified().split(' ');
        if (w.size() < 6) continue;
        const QByteArray &from = w[3], &to = w[4];
        if (to.startsWith("127.") || to.startsWith("[::1]") || to.startsWith("[::ffff:127.")) continue;
        const QString l = QString::fromUtf8(line);
        const quint64 bytes = sent.match(l).captured(1).toULongLong() + got.match(l).captured(1).toULongLong();
        const QByteArray key = from + ' ' + to;
        now.insert(key, bytes);
        int pid = 0;
        for (auto m = pidRe.globalMatch(l); m.hasNext();) {   // Wine's server holds copies of its programs' connections
            const auto x = m.next();
            if (!pid || x.captured(1) != QLatin1String("wineserver")) pid = x.captured(2).toInt();
        }
        const quint64 was = m_socket.value(key);
        if (pid && s.dt > 0 && m_count > 0 && bytes > was) m_socketRate[pid] += (bytes - was) / s.dt;
    }
    m_socket = now;
}

static QString gpuName(const QString &dev)
{
    const QString id = QString::fromLatin1(slurp(dev + "/device")).trimmed().mid(2).toUpper(), rev = QString::fromLatin1(slurp(dev + "/revision")).trimmed().mid(2).toUpper();
    const QString vendor = QString::fromLatin1(slurp(dev + "/vendor")).trimmed().mid(2);
    if (vendor == QLatin1String("1002"))
        for (const QByteArray &l : slurp("/usr/share/libdrm/amdgpu.ids").split('\n')) {
            const QStringList f = QString::fromUtf8(l).split(QRegularExpression("\\s*,\\s*"));
            if (f.size() > 2 && f[0].trimmed() == id && f[1].rightJustified(2, '0') == rev.rightJustified(2, '0')) return f[2].trimmed();
        }
    bool in = false;
    for (const QByteArray &l : slurp("/usr/share/hwdata/pci.ids").split('\n')) {
        if (!l.startsWith('\t') && !l.startsWith('#')) in = l.startsWith(vendor.toLatin1());
        else if (in && l.startsWith("\t" + id.toLower().toLatin1())) {
            const QString n = QString::fromUtf8(l.mid(5)).trimmed();
            return n.contains('[') ? n.section('[', 1).section(']', 0, 0) : n;
        }
    }
    return QStringLiteral("Graphics card");
}

void Sampler::readDevices(Snapshot &s)
{
    s.uptime = slurpC("/proc/uptime").split(' ')[0].toDouble();
    for (const QByteArray &l : slurpC("/proc/stat").split('\n')) {
        if (!l.startsWith("cpu")) break;
        const QList<QByteArray> f = l.simplified().split(' ');
        QList<quint64> v; for (int i = 1; i <= 8 && i < f.size(); ++i) v << f[i].toULongLong();
        if (v.size() < 8) continue;
        const QString id = QString::fromLatin1(f[0]);
        quint64 all = 0; for (auto x : v) all += x;
        const QList<quint64> now = {all, all - v[3] - v[4], v[2] + v[5] + v[6]}, was = m_cpu.value(id);
        double use = 0, kern = 0;
        if (!was.isEmpty() && all > was[0]) {
            use = std::clamp(100.0 * (double(now[1]) - double(was[1])) / (all - was[0]), 0.0, 100.0);
            kern = std::clamp(100.0 * (double(now[2]) - double(was[2])) / (all - was[0]), 0.0, 100.0);
        }
        m_cpu[id] = now;
        if (id == QLatin1String("cpu")) { s.cpu = use; s.kernel = kern; } else { s.cores << use; s.coresKernel << kern; }
    }
    double mhz = 0; int n = 0;
    for (int i = 0; i < s.cores.size(); ++i)
        if (const double k = num(QStringLiteral("/sys/devices/system/cpu/cpu%1/cpufreq/scaling_cur_freq").arg(i)); k > 0) { mhz += k / 1000; ++n; }
    s.mhz = n ? mhz / n : 0;
    s.cpuWatts = m_watts;
    s.handles = slurpC("/proc/sys/fs/file-nr").split('\t')[0].toULongLong();
    for (const QByteArray &l : slurpC("/proc/meminfo").split('\n')) {
        const int c = l.indexOf(':');
        if (c > 0) s.mem.insert(QString::fromLatin1(l.left(c)), l.mid(c + 1).simplified().split(' ')[0].toULongLong() * 1024);
    }

    static QHash<QString, QString> hw;       // sensors, by the device they belong to
    static QString cpuSensor;
    static QHash<QString, QString> gpuNames;
    if (m_count == 0) {
        hw.clear();
        for (const QString &h : QDir("/sys/class/hwmon").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString p = "/sys/class/hwmon/" + h, name = QString::fromLatin1(slurp(p + "/name")).trimmed();
            hw.insert(QFileInfo(p + "/device").canonicalFilePath(), p);
            if (name == "k10temp" || name == "coretemp" || name == "zenpower") cpuSensor = p;
        }
    }
    if (!cpuSensor.isEmpty()) s.cpuTemp = num(cpuSensor + "/temp1_input") / 1000;

    for (const QByteArray &l : slurpC("/proc/diskstats").split('\n')) {
        const QList<QByteArray> f = l.simplified().split(' ');
        if (f.size() < 14) continue;
        const QString name = QString::fromLatin1(f[2]), sys = "/sys/block/" + name;
        if (name.startsWith("zram")) {
            const QList<QByteArray> z = slurp(sys + "/mm_stat").simplified().split(' ');
            if (z.size() > 2) { s.zramData += z[0].toULongLong(); s.zramUsed += z[2].toULongLong(); }
            continue;
        }
        if (name.startsWith("loop") || name.startsWith("ram") || name.startsWith("dm-") || !QFileInfo::exists(sys)) continue;
        Disk d; d.name = name;
        d.model = QString::fromLatin1(slurp(sys + "/device/model")).trimmed();
        d.size = num(sys + "/size") * 512;
        if (!d.size) continue;
        d.type = name.startsWith("nvme") ? "SSD (NVMe)" : num(sys + "/queue/rotational") ? "HDD" : num(sys + "/removable") ? "Removable" : "SSD";
        const QList<quint64> now = {f[5].toULongLong() * 512, f[9].toULongLong() * 512, f[12].toULongLong(), f[3].toULongLong() + f[7].toULongLong(), f[6].toULongLong() + f[10].toULongLong()}, was = m_disk.value(name);
        if (!was.isEmpty() && s.dt > 0) {
            d.read = (now[0] - was[0]) / s.dt; d.write = (now[1] - was[1]) / s.dt;
            d.active = std::min(100.0, (now[2] - was[2]) / s.dt / 10);
            if (now[3] > was[3]) d.response = double(now[4] - was[4]) / (now[3] - was[3]);
        }
        m_disk[name] = now;
        if (const QString h = hw.value(QFileInfo(sys + "/device").canonicalFilePath()); !h.isEmpty()) d.temp = num(h + "/temp1_input") / 1000;
        s.disks << d;
    }

    for (const QByteArray &l : slurpC("/proc/net/dev").split('\n')) {
        const int c = l.indexOf(':');
        if (c < 0) continue;
        Net a; a.name = QString::fromLatin1(l.left(c).trimmed());
        const QString sys = "/sys/class/net/" + a.name;
        const QByteArray state = slurp(sys + "/operstate").trimmed();
        if (a.name == "lo" || state == "down" || (!QFileInfo::exists(sys + "/device") && !(slurp(sys + "/flags").trimmed().toInt(nullptr, 16) & 1))) continue;
        a.wifi = QFileInfo::exists(sys + "/phy80211") || QFileInfo::exists(sys + "/wireless");
        const QList<QByteArray> f = l.mid(c + 1).simplified().split(' ');
        const QList<quint64> now = {f[0].toULongLong(), f[8].toULongLong()}, was = m_net.value(a.name);
        if (!was.isEmpty() && s.dt > 0 && now[0] >= was[0] && now[1] >= was[1]) { a.rx = (now[0] - was[0]) / s.dt; a.tx = (now[1] - was[1]) / s.dt; }
        m_net[a.name] = now;
        s.nets << a;
    }

    static const QRegularExpression card(QStringLiteral("^card\\d+$"));
    for (const QString &c : QDir("/sys/class/drm").entryList(QDir::Dirs | QDir::NoDotAndDotDot).filter(card)) {
        const QString dev = "/sys/class/drm/" + c + "/device";
        if (!QFileInfo::exists(dev + "/vendor")) continue;
        Gpu g; g.pci = QFileInfo(dev).canonicalFilePath().section('/', -1);
        if (!gpuNames.contains(g.pci)) gpuNames.insert(g.pci, gpuName(dev));
        g.name = gpuNames.value(g.pci);
        g.driver = QFileInfo(dev + "/driver").canonicalFilePath().section('/', -1);
        g.busy = num(dev + "/gpu_busy_percent");
        g.vramUsed = num(dev + "/mem_info_vram_used"); g.vramTotal = num(dev + "/mem_info_vram_total");
        g.sharedUsed = num(dev + "/mem_info_gtt_used"); g.sharedTotal = num(dev + "/mem_info_gtt_total");
        if (const QString h = hw.value(QFileInfo(dev).canonicalFilePath()); !h.isEmpty()) {
            g.temp = num(h + "/temp1_input") / 1000; g.mhz = num(h + "/freq1_input") / 1e6;
            g.power = (QFileInfo::exists(h + "/power1_average") ? num(h + "/power1_average") : num(h + "/power1_input")) / 1e6;
            if (QFileInfo::exists(h + "/fan1_input")) g.fan = num(h + "/fan1_input");
        }
        s.gpus << g;
    }
    // The card with the most memory of its own first.
    std::stable_sort(s.gpus.begin(), s.gpus.end(), [](const Gpu &a, const Gpu &b) { return a.vramTotal > b.vramTotal; });
}

void Sampler::startHelper(const QString &program)
{
    if (m_helper) return;
    m_helper = new QProcess(this);
    m_helper->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_helper, &QProcess::readyReadStandardOutput, this, [this] {
        while (m_helper && m_helper->canReadLine()) helperLine(m_helper->readLine().trimmed());
    });
    auto gone = [this](const QString &why) {
        if (!m_helper) return;
        m_helper->deleteLater(); m_helper = nullptr;
        m_full = false; m_watts = -1; m_hNetRate.clear(); m_hNetOld.clear(); m_hIo.clear(); m_socket.clear(); m_helperT = 0;
        Q_EMIT helperChanged(false, why);
    };
    connect(m_helper, &QProcess::finished, this, [this, gone](int code) {
        const QString err = m_helper ? QString::fromUtf8(m_helper->readAllStandardError()).trimmed() : QString();
        gone(code == 126 || code == 127 || code == 0 || code == 15 ? QString() : err.isEmpty() ? QStringLiteral("The helper stopped (code %1).").arg(code) : err);   // 126, 127: you closed the password box
    });
    connect(m_helper, &QProcess::errorOccurred, this, [gone](QProcess::ProcessError e) { if (e == QProcess::FailedToStart) gone(QStringLiteral("pkexec, which asks for the password, isn't installed.")); });
    m_helper->start(QStringLiteral("pkexec"), {program, QStringLiteral("--helper")});
}
void Sampler::stopHelper() { if (m_helper) m_helper->closeWriteChannel(); }   // it leaves when nobody is listening

void Sampler::helperLine(const QByteArray &line)
{
    const QList<QByteArray> f = line.split(' ');
    if (f[0] == "t" && f.size() > 1) { m_helperNewT = f[1].toDouble() / 1000; m_hNetNew.clear(); m_hIoNew.clear(); }
    else if (f[0] == "n" && f.size() > 2) m_hNetNew[f[1].toInt()] = f[2].toULongLong();
    else if (f[0] == "i" && f.size() > 2) m_hIoNew[f[1].toInt()] = f[2].toULongLong();
    else if (f[0] == "e" && f.size() > 1) m_hWattNew = f[1].toULongLong();
    else if (f[0] == ".") {
        const double dt = m_helperNewT - m_helperT;
        m_hNetRate.clear();
        if (m_helperT > 0 && dt > 0) {
            for (auto i = m_hNetNew.cbegin(); i != m_hNetNew.cend(); ++i)
                if (const quint64 was = m_hNetOld.value(i.key()); i.value() > was) m_hNetRate[i.key()] = (i.value() - was) / dt;
            if (m_hWattNew > m_hWatt && m_hWatt) m_watts = (m_hWattNew - m_hWatt) / 1e6 / dt;
        }
        m_hNetOld = m_hNetNew; m_hIo = m_hIoNew; m_hWatt = m_hWattNew; m_helperT = m_helperNewT;
        if (!m_full) { m_full = true; Q_EMIT helperChanged(true, {}); }
    }
}
