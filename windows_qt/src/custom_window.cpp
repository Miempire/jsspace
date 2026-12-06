#include "custom_window.h"

#include <QCloseEvent>
#include <QGuiApplication>
#include <QJsonValue>
#include <QScreen>
#include <QVBoxLayout>

#include "cef_view.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

CustomWindow::CustomWindow(const QString &id, const Options &options, QWidget *parent)
    : QWidget(parent)
    , m_id(id)
    , m_options(options)
{
    Qt::WindowFlags flags = options.skipTaskbar ? Qt::Tool : Qt::Window;
    if (options.frameless) {
        flags |= Qt::FramelessWindowHint;
    }
    if (options.alwaysOnTop) {
        flags |= Qt::WindowStaysOnTopHint;
    }
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground, options.transparent);
    setAttribute(Qt::WA_NoSystemBackground, options.transparent);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setObjectName(QStringLiteral("jsspaceCustomWindow_") + id);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_view = new JsspaceCefView(this);
    layout->addWidget(m_view);

    connect(m_view, &JsspaceCefView::loadFinished, this, [this](bool ok) {
        if (ok) {
            emit viewLoaded(m_view);
        }
    });

    const QSize size = options.size.isValid() && options.size.width() > 0
                           ? options.size
                           : QSize(320, 320);
    resize(size);

    if (options.position.x() >= 0 && options.position.y() >= 0) {
        move(options.position);
    } else if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect area = screen->availableGeometry();
        move(area.right() - size.width() - 40, area.bottom() - size.height() - 40);
    }

    if (!options.html.isEmpty()) {
        m_view->loadHtml(options.html, QUrl());
    } else if (options.url.isValid()) {
        m_view->load(options.url);
    }

    show();
    applyClickThrough(options.clickThrough);
}

CustomWindow::~CustomWindow() = default;

void CustomWindow::applyUpdate(const QJsonObject &patch)
{
    const bool hasX = patch.contains(QStringLiteral("x"));
    const bool hasY = patch.contains(QStringLiteral("y"));
    if (hasX || hasY) {
        const int x = hasX ? patch.value(QStringLiteral("x")).toInt() : this->x();
        const int y = hasY ? patch.value(QStringLiteral("y")).toInt() : this->y();
        move(x, y);
    }

    const bool hasWidth = patch.contains(QStringLiteral("width"));
    const bool hasHeight = patch.contains(QStringLiteral("height"));
    if (hasWidth || hasHeight) {
        const int width =
            hasWidth ? patch.value(QStringLiteral("width")).toInt() : this->width();
        const int height =
            hasHeight ? patch.value(QStringLiteral("height")).toInt() : this->height();
        resize(qMax(1, width), qMax(1, height));
    }

    if (patch.contains(QStringLiteral("alwaysOnTop"))) {
        applyAlwaysOnTop(patch.value(QStringLiteral("alwaysOnTop")).toBool());
    }
    if (patch.contains(QStringLiteral("clickThrough"))) {
        applyClickThrough(patch.value(QStringLiteral("clickThrough")).toBool());
    }
    if (patch.contains(QStringLiteral("visible"))) {
        if (patch.value(QStringLiteral("visible")).toBool()) {
            show();
        } else {
            hide();
        }
    }
}

QJsonObject CustomWindow::state() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), m_id);
    object.insert(QStringLiteral("x"), x());
    object.insert(QStringLiteral("y"), y());
    object.insert(QStringLiteral("width"), width());
    object.insert(QStringLiteral("height"), height());
    object.insert(QStringLiteral("visible"), isVisible());
    object.insert(QStringLiteral("alwaysOnTop"),
                  (windowFlags() & Qt::WindowStaysOnTopHint) != 0);
    object.insert(QStringLiteral("clickThrough"),
                  testAttribute(Qt::WA_TransparentForMouseEvents));
    return object;
}

void CustomWindow::applyAlwaysOnTop(bool on)
{
    const bool current = (windowFlags() & Qt::WindowStaysOnTopHint) != 0;
    if (current == on) {
        return;
    }
    // 修改窗口标志会隐藏窗口，需要重新显示。
    setWindowFlag(Qt::WindowStaysOnTopHint, on);
    show();
}

void CustomWindow::applyClickThrough(bool on)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, on);
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    LONG_PTR style = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if (on) {
        style |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    } else {
        style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    }
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
#endif
}

void CustomWindow::closeEvent(QCloseEvent *event)
{
    emit closed(m_id);
    event->accept();
    deleteLater();
}
