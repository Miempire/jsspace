#include "miniapp_dialog.h"
#include "cef_view.h"

#include <QEvent>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

MiniAppDialog::MiniAppDialog(const QUrl &serverOrigin, QWidget *parent)
    : QDialog(parent), m_storeUrl(serverOrigin.resolved(QUrl(QStringLiteral("/MiniApps"))))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("小程序与小游戏 · 静水空间"));
    resize(1120, 800);
    setMinimumSize(540, 480);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *toolbar = new QWidget(this);
    auto *tools = new QHBoxLayout(toolbar);
    tools->setContentsMargins(16, 10, 16, 10);
    auto *home = new QPushButton(QStringLiteral("◈  小程序中心"), toolbar);
    auto *back = new QPushButton(QStringLiteral("返回"), toolbar);
    auto *reload = new QPushButton(QStringLiteral("刷新"), toolbar);
    auto *close = new QPushButton(QStringLiteral("关闭"), toolbar);
    m_status = new QLabel(QStringLiteral("即点即用 · 独立运行空间"), toolbar);
    m_status->setWordWrap(true);
    tools->addWidget(home);
    tools->addWidget(back);
    tools->addWidget(m_status, 1);
    tools->addWidget(reload);
    tools->addWidget(close);
    layout->addWidget(toolbar);
    m_progress = new QProgressBar(this);
    m_progress->setFixedHeight(3);
    m_progress->setTextVisible(false);
    layout->addWidget(m_progress);
    m_view = new JsspaceCefView(this);
    m_view->setMiniAppMode(serverOrigin);
    layout->addWidget(m_view, 1);
    setStyleSheet(QStringLiteral(
        "QDialog{background:#101b2b;color:#e6f2f3}"
        "QLabel{color:#a9bec8}"
        "QPushButton{background:#203346;color:#e6f2f3;border:0;border-radius:9px;padding:9px 13px}"
        "QPushButton:hover{background:#28545b}"
        "QProgressBar{border:0;background:#172738}"
        "QProgressBar::chunk{background:#2dd4bf}"));
    connect(home, &QPushButton::clicked, this, [this]() { m_view->load(m_storeUrl); });
    connect(back, &QPushButton::clicked, this, [this]() {
        if (m_view->canGoBack()) m_view->back();
        else m_view->load(m_storeUrl);
    });
    connect(reload, &QPushButton::clicked, m_view, &JsspaceCefView::reload);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_view, &JsspaceCefView::loadStarted, this, [this]() {
        m_progress->setValue(0);
        m_progress->show();
        m_status->setText(QStringLiteral("正在打开…"));
    });
    connect(m_view, &JsspaceCefView::loadProgress, m_progress, &QProgressBar::setValue);
    connect(m_view, &JsspaceCefView::loadFinished, this, [this](bool ok) {
        m_progress->hide();
        m_status->setText(ok ? QStringLiteral("独立运行空间 · 不共享原生开放接口")
                            : QStringLiteral("加载失败，请检查网络和服务端部署后点击刷新"));
        if (ok) publishActive(isVisible() && !isMinimized());
    });
    connect(m_view, &JsspaceCefView::titleChanged, this, [this](const QString &title) {
        if (!title.isEmpty()) setWindowTitle(title + QStringLiteral(" · 静水空间"));
    });
    connect(m_view, &JsspaceCefView::fullScreenChanged, this, [this](bool full) {
        if (full) showFullScreen(); else showNormal();
    });
    connect(m_view, &JsspaceCefView::toggleFullScreenRequested, this, [this]() {
        if (isFullScreen()) showNormal(); else showFullScreen();
        m_view->setAppFullScreen(isFullScreen());
    });
    connect(m_view, &JsspaceCefView::escapePressed, this, [this]() {
        showNormal();
        m_view->setAppFullScreen(false);
    });
    m_view->load(m_storeUrl);
}

void MiniAppDialog::publishActive(bool active)
{
    if (m_view) {
        m_view->runJavaScript(QStringLiteral(
            "if(window.jsspaceMiniHost){window.jsspaceMiniHost.setActive(%1);}")
            .arg(active ? QStringLiteral("true") : QStringLiteral("false")));
    }
}

void MiniAppDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange || event->type() == QEvent::ActivationChange) {
        publishActive(isVisible() && !isMinimized() && isActiveWindow());
    }
}

void MiniAppDialog::hideEvent(QHideEvent *event)
{
    publishActive(false);
    QDialog::hideEvent(event);
}

void MiniAppDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    publishActive(!isMinimized());
}
