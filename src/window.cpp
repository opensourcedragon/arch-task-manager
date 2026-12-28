#include "window.h"
#include "theme.h"
#include <QApplication>
#include <QCloseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

Window::Window(const QString &start, bool live)
{
    setWindowTitle("Task Manager");
    c.windows = new Windows(this); c.history = new History({}, this); c.snap = Snap(new Snapshot);
    c.go = [this](const QString &p, const QString &k) { open(p, k); };
    c.used = [this] { if (QSettings().value("minimise").toBool()) showMinimized(); };

    auto *root = new QWidget; root->setObjectName("page"); setCentralWidget(root);
    auto *h = new QHBoxLayout(root); h->setContentsMargins(0, 0, 0, 0); h->setSpacing(0);
    m_side = new QWidget; m_side->setObjectName("nav"); auto *nav = new QVBoxLayout(m_side); nav->setContentsMargins(6, 8, 6, 8); nav->setSpacing(3); h->addWidget(m_side);
    m_menu = new QToolButton; m_menu->setIcon(glyph("menu")); m_menu->setToolTip("Show or hide the names"); m_menu->setAccessibleName("Navigation"); nav->addWidget(m_menu);
    connect(m_menu, &QToolButton::clicked, this, [this] { m_shut = !m_shut; QSettings().setValue("narrow", m_shut); narrow(); });
    auto *right = new QVBoxLayout; right->setContentsMargins(0, 0, 0, 0); right->setSpacing(0); h->addLayout(right, 1);

    m_top = new QWidget; m_top->setObjectName("top"); auto *top = new QHBoxLayout(m_top); top->setContentsMargins(16, 10, 12, 8); top->setSpacing(4); right->addWidget(m_top);
    m_title = new QLabel; m_title->setObjectName("title"); top->addWidget(m_title); top->addSpacing(12);
    m_search = new QLineEdit; m_search->setPlaceholderText("Type a name or PID to search"); m_search->setClearButtonEnabled(true); m_search->setMaximumWidth(300); m_search->addAction(glyph("search"), QLineEdit::LeadingPosition); top->addWidget(m_search, 1);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &t) { if (m_now) m_now->search(t); });
    top->addStretch(1); m_buttons = new QHBoxLayout; m_buttons->setSpacing(4); top->addLayout(m_buttons);
    m_full = new QToolButton; m_full->setIcon(glyph("shield")); m_full->setCheckable(true); m_full->setText("Show everything"); m_full->setAccessibleName("Show everything"); top->addWidget(m_full);
    connect(m_full, &QToolButton::clicked, this, [this](bool on) { m_full->setChecked(m_isFull); setFull(on); });
    m_stack = new QStackedWidget; right->addWidget(m_stack, 1);

    auto *settings = new SettingsPage(&c); auto *perf = new PerformancePage(&c);
    m_pages = {new ProcessesPage(&c), perf, new HistoryPage(&c), new StartupPage(&c), new UsersPage(&c), new DetailsPage(&c), new ServicesPage(&c), settings};
    connect(settings, &SettingsPage::changed, this, &Window::applySetting);
    connect(perf, &PerformancePage::smallAsked, this, [this] { small(!m_small); });
    int n = 0;
    for (Page *p : std::as_const(m_pages)) {
        if (p == settings) nav->addStretch();
        auto *b = new QToolButton; b->setIcon(glyph(p->icon)); b->setText("  " + p->title); b->setToolTip(p->title); b->setAccessibleName(p->title); b->setCheckable(true); b->setAutoExclusive(true); b->setProperty("page", p->id); b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(b, &QToolButton::toggled, this, [this, p](bool on) { if (on && m_now != p) open(p->id); });
        nav->addWidget(b); m_nav << b; m_stack->addWidget(p);
        auto *s = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_1 + n++)), this); connect(s, &QShortcut::activated, this, [this, p] { open(p->id); });
        if (p->table) connect(new QShortcut(QKeySequence::Delete, p->table, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, p, [p] { for (auto *a : p->buttons) if (a->text() == "End task" && a->isEnabled()) a->trigger(); });
    }
    connect(new QShortcut(QKeySequence::Find, this), &QShortcut::activated, this, [this] { m_search->setFocus(); m_search->selectAll(); });
    connect(new QShortcut(QKeySequence("Ctrl+N"), this), &QShortcut::activated, this, [this] { act::runDialog(this); });
    connect(new QShortcut(QKeySequence("F5"), this), &QShortcut::activated, this, [this] { if (m_sampler) QMetaObject::invokeMethod(m_sampler, [s = m_sampler] { Q_EMIT s->ready(s->take()); }); });
    connect(c.windows, &Windows::showAsked, this, &Window::come);
    connect(c.windows, &Windows::minimised, this, [this] { if (m_tray && QSettings().value("hidemin").toBool()) hide(); });
    for (int step : {1, -1}) connect(new QShortcut(QKeySequence(step > 0 ? "Ctrl+Tab" : "Ctrl+Shift+Tab"), this), &QShortcut::activated, this, [this, step] { open(m_pages[(m_pages.indexOf(m_now) + step + m_pages.size()) % m_pages.size()]->id); });
    for (const auto &[keys, name] : std::initializer_list<std::pair<const char *, const char *>>{{"Alt+N", "Run new task"}, {"Alt+E", "End task"}, {"Alt+V", "Efficiency mode"}})
        connect(new QShortcut(QKeySequence(keys), this), &QShortcut::activated, this, [this, n = QString(name)] { for (auto *a : std::as_const(m_now->buttons)) if (a->text() == n && a->isEnabled()) return a->trigger(); });

    QSettings s;
    m_shut = s.value("narrow").toBool();
    resize(1140, 740); if (s.contains("window")) restoreGeometry(s.value("window").toByteArray());
    narrow();
    open(start.isEmpty() ? s.value("page", "processes").toString() : start);

    if (live) {
        c.windows->start();
        m_thread = new QThread(this); m_sampler = new Sampler; m_sampler->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_sampler, &QObject::deleteLater);
        connect(m_sampler, &Sampler::ready, this, &Window::feed);
        connect(m_sampler, &Sampler::helperChanged, this, [this](bool on, const QString &problem) {
            m_isFull = on; m_full->setChecked(on); applySetting({});
            if (!problem.isEmpty()) QMessageBox::warning(this, "Task Manager", "Couldn't show everything: " + problem);
        });
        m_thread->start();
        QMetaObject::invokeMethod(m_sampler, [s = m_sampler] { Q_EMIT s->ready(s->take()); });
        QTimer::singleShot(250, this, [this] { QMetaObject::invokeMethod(m_sampler, [s = m_sampler] { Q_EMIT s->ready(s->take()); }); });
        for (const char *k : {"speed", "tray", "theme"}) applySetting(k);
        QTimer::singleShot(400, this, [this] { applySetting("above"); });
        if (s.value("fullstart").toBool()) QTimer::singleShot(600, this, [this] { setFull(true); });
    }
    applySetting({});
}
Window::~Window()
{
    if (m_thread) { QMetaObject::invokeMethod(m_sampler, &Sampler::stopHelper, Qt::BlockingQueuedConnection); m_thread->quit(); m_thread->wait(3000); }
    qDeleteAll(m_pages); m_pages.clear();                 // each list saves its columns
}
Page *Window::page(const QString &id) const { for (Page *p : m_pages) if (p->id == id) return p; return nullptr; }

void Window::open(const QString &id, const QString &key)
{
    Page *p = page(id);
    if (!p) p = m_pages.value(0);
    if (!p) return;
    if (p != m_now) {
        m_now = p; m_title->setText(p->title); m_stack->setCurrentWidget(p);
        for (auto *b : std::as_const(m_nav)) b->setChecked(b->property("page").toString() == p->id);
        while (auto *i = m_buttons->takeAt(0)) { delete i->widget(); delete i; }
        for (QAction *a : std::as_const(p->buttons)) { auto *b = new QToolButton; b->setDefaultAction(a); b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); b->setAutoRaise(true); m_buttons->addWidget(b); }
        m_search->setVisible(p->table != nullptr); m_search->clear();
        if (p->table) p->table->setFocus();
    } else if (!key.isEmpty()) m_search->clear();
    if (c.snap->dt > 0 || !c.snap->procs.isEmpty()) p->refresh();
    if (key.startsWith('?')) { m_search->setText(key.mid(1)); return; }
    if (!key.isEmpty() && id == "performance") static_cast<PerformancePage *>(p)->open(key);
    if (!key.isEmpty() && p->table) { if (id == "services") p->setProperty("find", key); p->table->choose(key); }
}
void Window::feed(const Snap &s)
{
    // Holding Ctrl stops the lists moving, as in Windows, so a row can be clicked.
    const bool hold = (QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier) && isActiveWindow();
    c.snap = s;
    c.history->add(*s);
    static_cast<PerformancePage *>(page("performance"))->tick();
    if (m_tray) {
        QPixmap pm(32, 32); pm.fill(Qt::transparent); QPainter p(&pm); p.setPen(th().accent); p.drawRect(3, 3, 25, 25); const int y = int(24 * s->cpu / 100); p.fillRect(4, 28 - y, 24, y, th().accent); p.end();
        m_tray->setIcon(pm); m_tray->setToolTip(QStringLiteral("CPU %1%\nMemory %2%").arg(qRound(s->cpu)).arg(qRound(100 * s->memUsed() / std::max(1.0, double(s->mem.value("MemTotal"))))));
    }
    if (hold || !isVisible() || isMinimized() || QApplication::activePopupWidget()) return;
    if (m_now && (m_now->id == "processes" || m_now->id == "users" || m_now->id == "details")) c.apps = groupApps(*s, c.windows->list);
    if (m_now) m_now->refresh();
}
void Window::setFull(bool on)
{
    if (!m_sampler) return;
    if (!on) { QMetaObject::invokeMethod(m_sampler, &Sampler::stopHelper); return; }
    QMetaObject::invokeMethod(m_sampler, [s = m_sampler, p = QCoreApplication::applicationFilePath()] { s->startHelper(p); });
}
void Window::applySetting(const QString &k)
{
    QSettings s;
    m_full->setToolTip(m_isFull ? "Showing everything. Click to stop." : "Show everything: all network use, and other users' disk use.\nAsks for your password.");
    if (k == "speed" && m_sampler) QMetaObject::invokeMethod(m_sampler, [x = m_sampler, ms = s.value("speed", 1000).toInt()] { x->setInterval(ms); });
    if (k == "theme") { const QString t = s.value("theme").toString(); QGuiApplication::styleHints()->setColorScheme(t == "dark" ? Qt::ColorScheme::Dark : t == "light" ? Qt::ColorScheme::Light : Qt::ColorScheme::Unknown); applyTheme(); }
    if (k == "above") c.windows->keepAbove(s.value("above").toBool());
    if (k == "tray" || k == "hide" || k == "hidemin") {
        const bool want = s.value("tray").toBool() || s.value("hide").toBool() || s.value("hidemin").toBool();
        if (want && !m_tray && QSystemTrayIcon::isSystemTrayAvailable()) {
            m_tray = new QSystemTrayIcon(windowIcon(), this); auto *m = new QMenu(this); connect(m->addAction("Open Task Manager"), &QAction::triggered, this, &Window::come); connect(m->addAction("Exit"), &QAction::triggered, this, [this] { m_quit = true; close(); });
            m_tray->setContextMenu(m); connect(m_tray, &QSystemTrayIcon::activated, this, [this](auto why) { if (why == QSystemTrayIcon::Trigger) { if (isVisible() && !isMinimized()) hide(); else come(); } }); m_tray->show();
        } else if (!want && m_tray) { delete m_tray; m_tray = nullptr; }
    }
}
void Window::come()
{
    if (isMinimized()) showNormal(); else show();
    raise(); activateWindow(); QTimer::singleShot(100, this, [this] { c.windows->raiseSelf(); if (QSettings().value("above").toBool()) c.windows->keepAbove(true); });     // a window shown again is a new one to KWin
}
void Window::small(bool on)
{
    if (on == m_small) return;
    m_small = on; m_side->setVisible(!on); m_top->setVisible(!on);
    static_cast<PerformancePage *>(page("performance"))->setSmall(on);
    setMinimumSize(on ? QSize(220, 160) : QSize(620, 420));
    if (on) { m_before = saveGeometry(); resize(380, 260); } else restoreGeometry(m_before);
}
void Window::narrow()
{
    const bool n = m_shut || width() < 960;
    for (auto *b : std::as_const(m_nav)) b->setToolButtonStyle(n ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    m_full->setToolButtonStyle(width() < 1000 ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    m_side->setFixedWidth(n ? 50 : 178);
}
void Window::resizeEvent(QResizeEvent *e) { QMainWindow::resizeEvent(e); if (!m_small) narrow(); }
void Window::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) { if (m_small) return small(false); if (!m_search->text().isEmpty()) return m_search->clear(); }
    QMainWindow::keyPressEvent(e);
}
void Window::changeEvent(QEvent *e) { QMainWindow::changeEvent(e); if (e->type() == QEvent::PaletteChange) update(); }
void Window::closeEvent(QCloseEvent *e)
{
    if (!m_small) QSettings().setValue("window", saveGeometry());
    c.history->save();
    if (m_tray && !m_quit && QSettings().value("hide").toBool()) { hide(); e->ignore(); return; }
    e->accept(); qApp->quit();
}
