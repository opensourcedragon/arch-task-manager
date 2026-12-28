// The Performance page: a list of what can be watched, and one page of graphs and figures for each.
#include "pages.h"
#include "theme.h"
#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QTableWidget>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QVBoxLayout>
#include <arpa/inet.h>
#include <cmath>
#include <ifaddrs.h>
#include <net/if.h>

namespace {
class SideItem : public QAbstractButton
{
public:
    SideItem(const QString &title, const QColor &c) : graph(new Graph(c, true, this))
    {
        setText(title); setCheckable(true); setAutoExclusive(true); setFixedHeight(74); setMinimumWidth(190); setCursor(Qt::PointingHandCursor);
        graph->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    Graph *graph; QString info;
protected:
    void resizeEvent(QResizeEvent *) override { graph->setGeometry(12, 13, 68, 46); }
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        if (isChecked() || underMouse()) { p.setPen(Qt::NoPen); p.setBrush(isChecked() ? th().selected : th().hover); p.drawRoundedRect(rect().adjusted(4, 2, -4, -2), 5, 5); }
        if (hasFocus()) { p.setPen(th().accent); p.setBrush(Qt::NoBrush); p.drawRoundedRect(rect().adjusted(4, 2, -4, -2), 5, 5); }
        const QRect t(90, 9, width() - 98, height() - 16);
        QFont f = font(); f.setPointSizeF(f.pointSizeF() * 1.08); p.setFont(f); p.setPen(th().text);
        p.drawText(t, Qt::AlignTop | Qt::AlignLeft, p.fontMetrics().elidedText(text(), Qt::ElideRight, t.width()));
        p.setFont(font()); p.setPen(th().dim);
        p.drawText(t.adjusted(0, p.fontMetrics().height() + 2, 0, 0), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, info);
    }
};
}

static const QList<std::pair<const char *, const char *>> ENGINES{{"gfx", "3D"}, {"compute", "Compute"}, {"dma", "Copy"}, {"dec", "Video decode"}, {"enc", "Video encode"}, {"jpeg", "JPEG decode"}, {"vpe", "Video processing"}};

struct PerformancePage::View {
    QWidget *page; QLabel *title, *sub; QVBoxLayout *lay; QList<Graph *> graphs; Bar *bar = nullptr; Stats *stats; SideItem *side; QColor colour; bool seen = true;
    QHash<QString, Graph *> engines; Graph *vram = nullptr, *shared = nullptr;
};

PerformancePage::PerformancePage(Context *c) : Page("performance", "Performance", "performance", c)
{
    auto *w = new QWidget; auto *h = new QHBoxLayout(w); h->setContentsMargins(0, 0, 0, 0); h->setSpacing(0);
    m_side = new QWidget; m_side->setObjectName("page"); m_list = new QVBoxLayout(m_side); m_list->setContentsMargins(4, 4, 4, 4); m_list->setSpacing(2); m_list->addStretch();
    m_scroll = new QScrollArea; m_scroll->setWidgetResizable(true); m_scroll->setWidget(m_side); m_scroll->setFixedWidth(236); m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_stack = new QStackedWidget; h->addWidget(m_scroll); h->addWidget(m_stack, 1); fill(w);
    button("Run new task", "new", [this] { act::runDialog(this); });
    button("Copy", "copy", [this] { copy(); });
}

PerformancePage::View *PerformancePage::view(const QString &key, const QString &title, const QColor &colour)
{
    if (View *v = m_views.value(key)) { v->seen = true; return v; }
    auto *v = new View; v->colour = colour;
    v->page = new QWidget; v->page->setObjectName("page"); v->lay = new QVBoxLayout(v->page); v->lay->setContentsMargins(18, 6, 22, 14); v->lay->setSpacing(8);
    auto *top = new QHBoxLayout; v->title = new QLabel(title); v->title->setObjectName("title"); v->sub = new QLabel; v->sub->setAlignment(Qt::AlignRight | Qt::AlignBottom);
    top->addWidget(v->title); top->addStretch(); top->addWidget(v->sub); v->lay->addLayout(top);
    v->stats = new Stats; v->lay->addWidget(v->stats);
    v->side = new SideItem(title, colour);
    connect(v->side, &QAbstractButton::toggled, this, [this, key](bool on) { if (on && m_now != key) open(key); });     // toggled: screen readers don't click
    m_views.insert(key, v); m_stack->addWidget(v->page);
    // Processor, memory, disks, networks, graphics: in that order.
    auto rank = [](const QString &k) { return k == "cpu" ? 0 : k == "memory" ? 1 : k.startsWith("disk") ? 2 : k.startsWith("net") ? 3 : 4; };
    int at = 0; while (at < m_order.size() && rank(m_order[at]) <= rank(key)) ++at;
    m_order.insert(at, key); m_list->insertWidget(at, v->side);
    if (m_now.isEmpty()) open(key);
    return v;
}
void PerformancePage::open(const QString &key)
{
    View *v = m_views.value(key);
    if (!v) for (const QString &k : std::as_const(m_order)) if (k.startsWith(key + '-')) { v = m_views[k]; return open(k); }     // "gpu": the first one
    if (!v) return;
    m_now = key; v->side->setChecked(true); m_stack->setCurrentWidget(v->page);
}
void PerformancePage::copy() const { if (View *v = m_views.value(m_now)) QApplication::clipboard()->setText(v->title->text() + '\n' + v->sub->text() + "\n\n" + v->stats->text()); }
void PerformancePage::setSmall(bool on)
{
    m_scroll->setVisible(!on);
    for (View *v : std::as_const(m_views)) { v->stats->setVisible(!on); v->sub->setVisible(!on); if (v->bar) v->bar->setVisible(!on); }
}
void PerformancePage::cpuMode(int m)
{
    QSettings().setValue("cpuCores", m);
    if (m_cpuStack) m_cpuStack->setCurrentIndex(m);
}

static QString uptime(double s) { const qint64 t = qint64(s); return QStringLiteral("%1:%2").arg(t / 86400).arg(fmtTime(t % 86400).rightJustified(8, '0')); }

// Things that don't change every second.
void PerformancePage::slowFacts()
{
    if (m_slow.isValid() && m_slow.elapsed() < 10000) return;
    const bool first = !m_slow.isValid();
    m_slow.start();
    if (first) {
        QSet<QString> sockets, cores; int threads = 0;
        const QString cpus = "/sys/devices/system/cpu/";
        for (const QString &d : QDir(cpus).entryList({"cpu[0-9]*"}, QDir::Dirs)) {
            const QString s = slurp(cpus + d + "/topology/physical_package_id").trimmed();
            if (s.isEmpty()) continue;
            ++threads; sockets << s; cores << s + '/' + slurp(cpus + d + "/topology/core_id").trimmed();
        }
        m_fixed["sockets"] = QString::number(sockets.size()); m_fixed["cores"] = QString::number(cores.size()); m_fixed["threads"] = QString::number(threads);
        const QString info = slurp("/proc/cpuinfo");
        m_fixed["cpu"] = info.section("model name", 1, 1).section(':', 1).section('\n', 0, 0).trimmed();
        m_fixed["virt"] = info.contains(QRegularExpression("\\b(svm|vmx)\\b")) ? (QFileInfo::exists("/dev/kvm") ? "On" : "Turned off in the BIOS") : "Not supported";
        double mhz = slurp(cpus + "cpu0/acpi_cppc/nominal_freq").trimmed().toDouble();
        if (mhz <= 0) mhz = slurp(cpus + "cpu0/cpufreq/base_frequency").trimmed().toDouble() / 1000;
        if (mhz <= 0) mhz = slurp(cpus + "cpu0/cpufreq/amd_pstate_lowest_nonlinear_freq").trimmed().toDouble() > 0 ? 0 : 0;
        if (mhz > 0) m_fixed["base"] = QStringLiteral("%1 GHz").arg(mhz / 1000, 0, 'f', 2);
        m_fixed["max"] = QStringLiteral("%1 GHz").arg(slurp(cpus + "cpu0/cpufreq/cpuinfo_max_freq").trimmed().toDouble() / 1e6, 0, 'f', 2);
        QHash<QString, double> cache; QSet<QString> seen;
        for (const QString &d : QDir(cpus).entryList({"cpu[0-9]*"}, QDir::Dirs))
            for (const QString &i : QDir(cpus + d + "/cache").entryList({"index*"}, QDir::Dirs)) {
                const QString b = cpus + d + "/cache/" + i, l = slurp(b + "/level").trimmed(), id = l + slurp(b + "/type").trimmed() + slurp(b + "/shared_cpu_list").trimmed();
                if (seen.contains(id)) continue;
                seen << id; cache[l] += QString(slurp(b + "/size")).trimmed().chopped(1).toDouble() * 1024;
            }
        for (const QString l : {"1", "2", "3"}) m_fixed["L" + l] = fmtBytes(cache.value(l));
        QProcess p; p.start("udevadm", {"info", "-q", "property", "-p", "/sys/devices/virtual/dmi/id"}); p.waitForFinished(2000);
        const QString dmi = p.readAllStandardOutput();
        auto all = [&](const QString &k) { QStringList l; for (auto m = QRegularExpression("MEMORY_DEVICE_\\d+_" + k + "=(.*)").globalMatch(dmi); m.hasNext();) l << m.next().captured(1).trimmed(); return l; };
        const QStringList sizes = all("SIZE");
        const int slots_ = QRegularExpression("MEMORY_ARRAY_NUM_DEVICES=(\\d+)").match(dmi).captured(1).toInt();
        if (!sizes.isEmpty()) {
            m_fixed["memslots"] = slots_ ? QStringLiteral("%1 of %2").arg(sizes.size()).arg(slots_) : QString::number(sizes.size());
            m_fixed["memspeed"] = all("CONFIGURED_SPEED_MTS").value(0) + " MT/s"; m_fixed["memtype"] = all("TYPE").value(0); m_fixed["memform"] = all("FORM_FACTOR").value(0);
            double t = 0; for (auto &s : sizes) t += s.toDouble(); m_fixed["meminstalled"] = fmtBytes(t);
        }
    }
    m_net.clear();
    ifaddrs *a = nullptr;
    if (::getifaddrs(&a) == 0) {
        for (auto *i = a; i; i = i->ifa_next) {
            if (!i->ifa_addr) continue;
            char b[INET6_ADDRSTRLEN] = {}; const int f = i->ifa_addr->sa_family;
            if (f == AF_INET) ::inet_ntop(f, &reinterpret_cast<sockaddr_in *>(i->ifa_addr)->sin_addr, b, sizeof b);
            else if (f == AF_INET6) ::inet_ntop(f, &reinterpret_cast<sockaddr_in6 *>(i->ifa_addr)->sin6_addr, b, sizeof b);
            else continue;
            if (QString s = b; !s.startsWith("fe80")) m_net[i->ifa_name] << (f == AF_INET ? "4" : "6") + s;
        }
        ::freeifaddrs(a);
    }
    for (const Net &n : c->snap->nets) if (n.wifi) {
        QProcess p; p.start("iw", {"dev", n.name, "link"}); p.waitForFinished(1000);
        const QString o = p.readAllStandardOutput();
        auto get = [&](const char *re) { return QRegularExpression(QLatin1String(re)).match(o).captured(1).trimmed(); };
        m_fixed["ssid" + n.name] = get("SSID: (.*)"); m_fixed["signal" + n.name] = get("signal: (-?\\d+)"); m_fixed["rate" + n.name] = get("tx bitrate: ([\\d.]+ MBit/s)").replace("MBit/s", "Mbps");
        const double mhz = get("freq: ([\\d.]+)").toDouble(); m_fixed["band" + n.name] = mhz > 5925 ? "6 GHz" : mhz > 3000 ? "5 GHz" : mhz > 0 ? "2.4 GHz" : "";
    }
}

void PerformancePage::tick()
{
    const Snapshot &s = *c->snap;
    slowFacts();
    for (View *v : std::as_const(m_views)) v->seen = false;
    auto graph = [this](View *v, Graph *g, int stretch = 1) {
        g->setLabels(" ", {}); v->lay->insertWidget(v->lay->count() - 1, g, stretch); v->graphs << g;
        connect(g, &Graph::doubleClicked, this, &PerformancePage::smallAsked);
        g->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(g, &QWidget::customContextMenuRequested, this, [this, g](const QPoint &at) {
            QMenu m;
            if (m_now == "cpu") {
                auto *w = m.addMenu("Change graph to"); int i = 0;
                for (const char *n : {"Overall use", "Logical processors"}) { auto *x = w->addAction(n); x->setCheckable(true); x->setChecked(m_cpuStack->currentIndex() == i); connect(x, &QAction::triggered, this, [this, i] { cpuMode(i); }); ++i; }
                auto *k = m.addAction("Show kernel times"); k->setCheckable(true); k->setChecked(m_kernelTimes); connect(k, &QAction::triggered, this, [this](bool on) { m_kernelTimes = on; QSettings().setValue("kernelTimes", on); });
            }
            if (View *now = m_views.value(m_now); now && !now->engines.key(g).isEmpty()) {
                auto *w = m.addMenu("Show in this graph"); const QString is = now->engines.key(g);
                for (const auto &[id, name] : ENGINES) { auto *x = w->addAction(name); x->setCheckable(true); x->setChecked(is == id); x->setEnabled(is == id || !now->engines.contains(id)); connect(x, &QAction::triggered, this, [now, g, is, id = QString(id), name = QString(name)] { if (is == id) return; now->engines.remove(is); now->engines.insert(id, g); g->clear(); g->setLabels(name, "100%"); }); }
            }
            if (m_now.startsWith("net-")) connect(m.addAction("View network details"), &QAction::triggered, this, [this] { netDetails(); });
            auto *sm = m.addAction("Graph summary view"); sm->setCheckable(true); sm->setChecked(!m_scroll->isVisible()); connect(sm, &QAction::triggered, this, &PerformancePage::smallAsked);
            connect(m.addAction(glyph("copy"), "Copy"), &QAction::triggered, this, [this] { copy(); });
            m.exec(g->mapToGlobal(at));
        });
        return g;
    };
    const auto pc = [](double v) { return QStringLiteral("%1%").arg(qRound(v)); };
    const auto deg = [](double v) { return v > 0 ? QStringLiteral("%1 °C").arg(qRound(v)) : QStringLiteral("–"); };

    { // processor
        const QColor blue("#3f9fe0");
        View *v = view("cpu", "CPU", blue);
        if (!m_cpuStack) {
            m_kernelTimes = QSettings().value("kernelTimes").toBool();
            m_cpuStack = new QStackedWidget; auto *all = new QWidget; auto *al = new QVBoxLayout(all); al->setContentsMargins(0, 0, 0, 0);
            v->lay->insertWidget(1, m_cpuStack, 1);
            al->addWidget(graph(v, new Graph(blue)));
            auto *cores = new QWidget; auto *g = new QGridLayout(cores); g->setContentsMargins(0, 0, 0, 0); g->setSpacing(6);
            const int n = s.cores.size(), cols = std::max(1, int(std::ceil(std::sqrt(n * 1.6))));
            for (int i = 0; i < n; ++i) { auto *x = graph(v, new Graph(blue)); x->setLabels({}, {}); x->setToolTip(QStringLiteral("CPU %1").arg(i)); g->addWidget(x, i / cols, i % cols); m_cores << x; }
            m_cpuStack->addWidget(all); m_cpuStack->addWidget(cores); m_cpuStack->setCurrentIndex(QSettings().value("cpuCores").toInt());
            v->graphs[0]->setLabels("% use over 60 readings", "100%");
        }
        v->graphs[0]->add(s.cpu, m_kernelTimes ? s.kernel : -1); v->side->graph->add(s.cpu);
        for (int i = 0; i < m_cores.size() && i < s.cores.size(); ++i) m_cores[i]->add(s.cores[i], m_kernelTimes ? s.coresKernel.value(i) : -1);
        v->sub->setText(m_fixed["cpu"]);
        const QString ghz = QStringLiteral("%1 GHz").arg(s.mhz / 1000, 0, 'f', 2);
        v->side->info = pc(s.cpu) + "  " + ghz + (s.cpuTemp > 0 ? "\n" + deg(s.cpuTemp) : "");
        QList<Stats::Item> big{{"Use", pc(s.cpu)}, {"Speed", ghz}, {"Temperature", deg(s.cpuTemp)}, {"Processes", QString::number(s.procs.size())}, {"Threads", QString::number(s.threads)}, {"Open files", QString::number(s.handles)}, {"Up time", uptime(s.uptime)}};
        if (s.cpuWatts >= 0) big.insert(3, {"Power", QStringLiteral("%1 W").arg(s.cpuWatts, 0, 'f', 1)});
        v->stats->set(big, {{"Base speed:", m_fixed.value("base", "–")}, {"Top speed:", m_fixed["max"]}, {"Sockets:", m_fixed["sockets"]}, {"Cores:", m_fixed["cores"]}, {"Logical processors:", m_fixed["threads"]}, {"Virtualisation:", m_fixed["virt"]}, {"L1 cache:", m_fixed["L1"]}, {"L2 cache:", m_fixed["L2"]}, {"L3 cache:", m_fixed["L3"]}});
    }
    { // memory
        const double total = s.mem.value("MemTotal"), used = s.memUsed(), swapT = s.mem.value("SwapTotal"), swapU = swapT - s.mem.value("SwapFree");
        View *v = view("memory", "Memory", "#a26be0");
        if (v->graphs.isEmpty()) {
            graph(v, new Graph(v->colour)); auto *l = new QLabel("What memory is used for"); l->setObjectName("dim"); v->lay->insertWidget(v->lay->count() - 1, l);
            v->bar = new Bar; v->bar->colour = v->colour; v->bar->setFixedHeight(46); v->lay->insertWidget(v->lay->count() - 1, v->bar);
        }
        v->graphs[0]->setTop(total); v->graphs[0]->setLabels("Memory use", fmtBytes(total)); v->graphs[0]->add(used); v->side->graph->setTop(total); v->side->graph->add(used);
        const double free = s.mem.value("MemFree"), dirty = s.mem.value("Dirty") + s.mem.value("Writeback"), cached = std::max(0.0, total - used - free);
        v->bar->set({{"In use", used, .55}, {"Waiting to be written to disk", dirty, .35}, {"Kept in case it's needed again (can be freed)", cached, .15}, {"Free", free, 0}});
        v->sub->setText(m_fixed.contains("meminstalled") ? m_fixed["meminstalled"] + " " + m_fixed["memtype"] : fmtBytes(total));
        v->side->info = QStringLiteral("%1 / %2 (%3)").arg(fmtBytes(used).section(' ', 0, 0), fmtBytes(total), pc(100 * used / std::max(1.0, total)));
        QList<Stats::Item> big{{"In use", fmtBytes(used)}, {"Available", fmtBytes(s.mem.value("MemAvailable"))}, {"Committed", fmtBytes(s.mem.value("Committed_AS"))}, {"Cached", fmtBytes(s.mem.value("Cached") + s.mem.value("Buffers"))}, {"Swap in use", fmtBytes(swapU)}, {"Kernel (can be freed)", fmtBytes(s.mem.value("SReclaimable"))}, {"Kernel (fixed)", fmtBytes(s.mem.value("SUnreclaim"))}};
        if (s.zramData) big.insert(5, {"Compressed", fmtBytes(s.zramData) + " in " + fmtBytes(s.zramUsed)});
        QList<Stats::Item> small{{"Usable:", fmtBytes(total)}, {"Swap size:", fmtBytes(swapT)}};
        if (m_fixed.contains("memspeed")) small = QList<Stats::Item>{{"Speed:", m_fixed["memspeed"]}, {"Slots used:", m_fixed["memslots"]}, {"Form factor:", m_fixed["memform"]}, {"Kept by hardware:", fmtBytes(std::max(0.0, m_fixed["meminstalled"].section(' ', 0, 0).toDouble() * 1073741824 - total))}} + small;
        v->stats->set(big, small);
    }
    for (int i = 0; i < s.disks.size(); ++i) {
        const Disk &d = s.disks[i];
        View *v = view("disk-" + d.name, QStringLiteral("Disk %1 (%2)").arg(i).arg(d.name), "#52a852");
        if (v->graphs.isEmpty()) {
            graph(v, new Graph(v->colour), 3)->setLabels("Active time", "100%");
            auto *g = graph(v, new Graph(v->colour), 2); g->setTop(0); g->setLabels("Transfer rate (dashed: writing)", {}); g->setTopText([](double t) { return fmtRate(t); });
        }
        v->graphs[0]->add(d.active); v->graphs[1]->add(d.read, d.write); v->side->graph->add(d.active);
        v->sub->setText(d.model); v->side->info = d.type + "\n" + pc(d.active) + (d.temp > 0 ? "  " + deg(d.temp) : "");
        double used = 0, cap = 0; bool sys = false; QSet<QByteArray> seen; QStringList at;
        for (const QStorageInfo &m : QStorageInfo::mountedVolumes()) {
            if (!m.device().startsWith("/dev/" + d.name.toLatin1()) || seen.contains(m.device())) { if (m.rootPath() == "/" && seen.contains(m.device())) sys = true; continue; }
            seen << m.device(); used += m.bytesTotal() - m.bytesFree(); cap += m.bytesTotal(); sys |= m.rootPath() == "/"; at << m.rootPath();
        }
        v->stats->set({{"Active time", pc(d.active)}, {"Average response", QStringLiteral("%1 ms").arg(d.response, 0, 'f', 1)}, {"Temperature", deg(d.temp)}, {"Read speed", fmtRate(d.read)}, {"Write speed", fmtRate(d.write), v->colour}},
                      {{"Capacity:", fmtBytes(d.size)}, {"In use here:", fmtBytes(used) + " of " + fmtBytes(cap)}, {"System disk:", sys ? "Yes" : "No"}, {"Swap file:", sys && QFileInfo::exists("/swapfile") ? "Yes" : "No"}, {"Type:", d.type}});
    }
    for (const Net &n : s.nets) {
        const bool phys = QFileInfo::exists("/sys/class/net/" + n.name + "/device");
        const QString kind = n.wifi ? "Wi-Fi" : phys ? "Ethernet" : n.name.startsWith("tailscale") ? "Tailscale" : "Virtual network";
        View *v = view("net-" + n.name, kind, "#c98545");
        if (v->graphs.isEmpty()) { auto *g = graph(v, new Graph(v->colour)); g->setTop(0); g->setLabels("Throughput (dashed: sending)", {}); g->setTopText([](double t) { return fmtBits(t); }); v->side->graph->setTop(0); }
        v->graphs[0]->add(n.rx, n.tx); v->side->graph->add(n.rx, n.tx);
        v->sub->setText(n.name); v->side->info = "S: " + fmtBits(n.tx) + "\nR: " + fmtBits(n.rx);
        QStringList v4, v6; for (const QString &a : m_net.value(n.name)) (a[0] == '4' ? v4 : v6) << a.mid(1);
        QList<Stats::Item> small{{"Adapter:", n.name}};
        if (n.wifi) { const int dbm = m_fixed["signal" + n.name].toInt(); small << Stats::Item{"Network:", m_fixed["ssid" + n.name]} << Stats::Item{"Connection:", m_fixed["band" + n.name] + ", " + m_fixed["rate" + n.name]} << Stats::Item{"Signal:", dbm ? QStringLiteral("%1% (%2 dBm)").arg(std::clamp(2 * (dbm + 100), 0, 100)).arg(dbm) : "–"}; }
        else if (const int sp = slurp("/sys/class/net/" + n.name + "/speed").trimmed().toInt(); sp > 0) small << Stats::Item{"Link speed:", QStringLiteral("%1 Mbps").arg(sp)};
        small << Stats::Item{"IPv4 address:", v4.isEmpty() ? "–" : v4.join(", ")} << Stats::Item{"IPv6 address:", v6.isEmpty() ? "–" : v6[0]};
        v->stats->set({{"Send", fmtBits(n.tx), v->colour}, {"Receive", fmtBits(n.rx), v->colour}}, small);
    }
    for (int i = 0; i < s.gpus.size(); ++i) {
        const Gpu &g = s.gpus[i];
        View *v = view("gpu-" + g.pci, QStringLiteral("GPU %1").arg(i), "#2fb3b8");
        if (v->graphs.isEmpty()) {
            graph(v, new Graph(v->colour), 3)->setLabels("Use", "100%");
            auto *row = new QWidget; auto *l = new QGridLayout(row); l->setContentsMargins(0, 0, 0, 0); l->setSpacing(10); int k = 0;
            for (const auto &[id, name] : std::initializer_list<std::pair<const char *, const char *>>{{"gfx", "3D"}, {"compute", "Compute"}, {"dec", "Video decode"}, {"enc", "Video encode"}}) { auto *e = graph(v, new Graph(v->colour)); e->setLabels(name, "100%"); l->addWidget(e, 0, k++); v->engines[id] = e; }
            v->lay->insertWidget(v->lay->count() - 1, row, 2);
            auto *mem = new QWidget; auto *ml = new QHBoxLayout(mem); ml->setContentsMargins(0, 0, 0, 0); ml->setSpacing(10);
            v->vram = graph(v, new Graph(v->colour)); v->shared = graph(v, new Graph(v->colour)); ml->addWidget(v->vram); ml->addWidget(v->shared); v->lay->insertWidget(v->lay->count() - 1, mem, 2);
        }
        v->graphs[0]->add(g.busy); v->side->graph->add(g.busy);
        for (auto e = v->engines.begin(); e != v->engines.end(); ++e) e.value()->add(std::min(100.0, g.engines.value(e.key()) + (e.key() == "enc" ? g.engines.value("enc_1") : 0)));
        Graph *m = v->vram; v->shared->setTop(std::max<double>(1, g.sharedTotal)); v->shared->setLabels("Shared memory use", fmtBytes(g.sharedTotal)); v->shared->add(g.sharedUsed);
        m->setTop(std::max<double>(1, g.vramTotal)); m->setLabels("Dedicated memory use", fmtBytes(g.vramTotal)); m->add(g.vramUsed);
        v->sub->setText(g.name); v->side->info = g.name.section("Radeon ", -1).section("GeForce ", -1) + "\n" + pc(g.busy) + (g.temp > 0 ? "  (" + deg(g.temp) + ")" : "");
        QList<Stats::Item> big{{"Use", pc(g.busy)}, {"Dedicated memory", fmtBytes(g.vramUsed) + " / " + fmtBytes(g.vramTotal)}, {"Shared memory", fmtBytes(g.sharedUsed) + " / " + fmtBytes(g.sharedTotal)}, {"Temperature", deg(g.temp)}, {"Speed", QStringLiteral("%1 MHz").arg(qRound(g.mhz))}, {"Power", QStringLiteral("%1 W").arg(g.power, 0, 'f', 0)}};
        if (g.fan >= 0) big << Stats::Item{"Fan", QStringLiteral("%1 rpm").arg(qRound(g.fan))};
        v->stats->set(big, {{"Driver:", g.driver}, {"Location:", "PCI " + g.pci}, {"Engine graphs:", "your own apps"}});
    }
    for (int i = m_order.size() - 1; i >= 0; --i) {          // unplugged
        const QString k = m_order[i]; View *v = m_views[k];
        if (v->seen) { v->side->update(); continue; }
        m_order.removeAt(i); m_views.remove(k); m_stack->removeWidget(v->page); v->page->deleteLater(); v->side->deleteLater(); delete v;
        if (m_now == k) open("cpu");
    }
}
void PerformancePage::refresh() {}
void PerformancePage::netDetails()
{
    QDialog d(this); d.setWindowTitle("Network details"); d.resize(780, 460); auto *v = new QVBoxLayout(&d);
    const QStringList rows{"Hardware address", "Network", "Signal", "Link speed", "IPv4 address", "IPv6 address", "Sending", "Receiving", "Sent since start", "Received since start", "Packets sent", "Packets received", "Errors", "Dropped"};
    const auto &nets = c->snap->nets; auto *t = new QTableWidget(rows.size(), nets.size()); t->setVerticalHeaderLabels(rows); t->setEditTriggers(QAbstractItemView::NoEditTriggers); t->setAccessibleName("Network details");
    QStringList names;
    for (int i = 0; i < nets.size(); ++i) {
        const Net &n = nets[i]; names << n.name; const QString b = "/sys/class/net/" + n.name + "/"; auto num = [&](const char *f) { return slurp(b + "statistics/" + f).trimmed().toDouble(); };
        QStringList v4, v6; for (const QString &a : m_net.value(n.name)) (a[0] == '4' ? v4 : v6) << a.mid(1);
        const int sp = slurp(b + "speed").trimmed().toInt(); const QString sig = m_fixed.value("signal" + n.name);
        const QStringList cells{QString(slurp(b + "address")).trimmed(), m_fixed.value("ssid" + n.name), sig.isEmpty() ? QString() : sig + " dBm", n.wifi ? m_fixed.value("rate" + n.name) : sp > 0 ? QStringLiteral("%1 Mbps").arg(sp) : QString(), v4.join(", "), v6.join(", "), fmtBits(n.tx), fmtBits(n.rx),
            fmtBytes(num("tx_bytes")), fmtBytes(num("rx_bytes")), QLocale().toString(num("tx_packets"), 'f', 0), QLocale().toString(num("rx_packets"), 'f', 0), QLocale().toString(num("tx_errors") + num("rx_errors"), 'f', 0), QLocale().toString(num("tx_dropped") + num("rx_dropped"), 'f', 0)};
        for (int k = 0; k < cells.size(); ++k) t->setItem(k, i, new QTableWidgetItem(cells[k].isEmpty() ? QStringLiteral("–") : cells[k]));
    }
    t->setHorizontalHeaderLabels(names); t->resizeColumnsToContents(); v->addWidget(t);
    d.exec();
}
