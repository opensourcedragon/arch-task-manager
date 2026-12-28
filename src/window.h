#pragma once
#include "pages.h"
#include <QMainWindow>

class QHBoxLayout; class QLineEdit; class QSystemTrayIcon; class QThread; class QToolButton;

class Window : public QMainWindow
{
    Q_OBJECT
public:
    explicit Window(const QString &page = {}, bool live = true);   // live: false for tests, which feed it readings
    ~Window() override;
    void open(const QString &page, const QString &key = {});
    void feed(const Snap &s);
    void come();                                         // to the front
    Page *page(const QString &id) const;
    QString current() const { return m_now ? m_now->id : QString(); }
    Context c;
protected:
    void closeEvent(QCloseEvent *) override;
    void changeEvent(QEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
private:
    void applySetting(const QString &key);
    void setFull(bool on);
    void small(bool on);
    void narrow();
    QList<Page *> m_pages; Page *m_now = nullptr;
    QList<QToolButton *> m_nav; QWidget *m_side, *m_top, *m_notice; QStackedWidget *m_stack; QHBoxLayout *m_buttons; QLabel *m_title; QLineEdit *m_search; QToolButton *m_full, *m_menu;
    QThread *m_thread = nullptr; Sampler *m_sampler = nullptr; QSystemTrayIcon *m_tray = nullptr;
    bool m_isFull = false, m_small = false, m_shut = false, m_quit = false; QByteArray m_before;
};
