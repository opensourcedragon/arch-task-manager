#include "theme.h"
#include "window.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QStyleHints>
#include <QTimer>
#include <csignal>

int main(int argc, char **argv)
{
    if (argc > 1 && !qstrcmp(argv[1], "--helper")) return runHelper();       // as root: no window, no Qt
    qRegisterMetaType<Snap>();
    QCoreApplication::setApplicationName("task-manager");
    QCoreApplication::setOrganizationName("task-manager");
    std::signal(SIGTERM, [](int) { if (qApp) QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection); });
    if (argc > 1 && !qstrcmp(argv[1], "--record")) {                          // just the app history
        QCoreApplication app(argc, argv);
        Sampler s; History h;
        QObject::connect(&s, &Sampler::ready, &h, [&h](const Snap &x) { h.add(*x); });
        s.take(); s.setInterval(10000);
        return app.exec();
    }
    QApplication app(argc, argv);
    app.setApplicationDisplayName("Task Manager");
    app.setDesktopFileName("task-manager");
    app.setWindowIcon(QIcon::fromTheme("task-manager"));
    app.setStyle("Fusion");
    app.setQuitOnLastWindowClosed(false);
    applyTheme();
    QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged, &app, [] { applyTheme(); });
    QCommandLineParser cl; cl.addHelpOption();
    const QCommandLineOption page("page", "Open on this page: processes, performance, history, startup, users, details, services or settings.", "name");
    const QCommandLineOption show("graph", "Open on this graph: cpu, memory, disk, net or gpu.", "name");
    cl.addOption(page); cl.addOption(show); cl.process(app);

    auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected() && !bus.registerService("local.TaskManager")) {     // already open: bring that one forward
        QDBusInterface("local.TaskManager", "/Windows", "local.TaskManager").call("show");
        return 0;
    }
    Window w(cl.value(page));
    w.show();
    if (cl.isSet(show)) QTimer::singleShot(1500, &w, [&] { w.open("performance", cl.value(show)); });
    return app.exec();
}
