#include "miniapp_dialog.h"
#include "cef_view.h"
#include "proxy/proxy_ui.h"

#include <QAbstractButton>
#include <QCloseEvent>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#endif

namespace {

constexpr int kTitleBarHeight = 42;
constexpr int kStatusBarHeight = 22;
constexpr int kDefaultWidth = 1120;
constexpr int kDefaultHeight = 800;
constexpr int kMinWidth = 560;
constexpr int kMinHeight = 480;

enum TitleIconKind
{
    IconPin,
    IconPinOn,
    IconMinimize,
    IconMaximize,
    IconRestore,
    IconClose
};

/// 自绘标题栏按钮图标：矢量绘制，按 2 倍像素密度生成，深浅主题下按传入颜色重新着色。
QIcon makeTitleIcon(TitleIconKind kind, const QColor &color)
{
    QIcon icon;
    const int sizes[] = {16, 20, 24, 32};
    for (int size : sizes) {
        QPixmap pm(size * 2, size * 2);
        pm.setDevicePixelRatio(2.0);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal s = static_cast<qreal>(size);
        QPen pen(color, qMax(1.4, s * 0.085));
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        switch (kind) {
        case IconMinimize:
            p.drawLine(QPointF(s * 0.24, s * 0.5), QPointF(s * 0.76, s * 0.5));
            break;
        case IconMaximize:
            p.drawRoundedRect(QRectF(s * 0.25, s * 0.25, s * 0.5, s * 0.5), s * 0.07, s * 0.07);
            break;
        case IconRestore: {
            p.drawRoundedRect(QRectF(s * 0.22, s * 0.34, s * 0.44, s * 0.44), s * 0.06, s * 0.06);
            p.drawLine(QPointF(s * 0.36, s * 0.34), QPointF(s * 0.36, s * 0.22));
            p.drawLine(QPointF(s * 0.36, s * 0.22), QPointF(s * 0.78, s * 0.22));
            p.drawLine(QPointF(s * 0.78, s * 0.22), QPointF(s * 0.78, s * 0.64));
            p.drawLine(QPointF(s * 0.78, s * 0.64), QPointF(s * 0.66, s * 0.64));
            break;
        }
        case IconClose:
            p.drawLine(QPointF(s * 0.27, s * 0.27), QPointF(s * 0.73, s * 0.73));
            p.drawLine(QPointF(s * 0.73, s * 0.27), QPointF(s * 0.27, s * 0.73));
            break;
        case IconPin:
        case IconPinOn: {
            // 图钉：帽檐 + 收腰 + 底座 + 针尖；开启置顶时填充强调色。
            QPainterPath path;
            path.moveTo(s * 0.36, s * 0.16);
            path.lineTo(s * 0.64, s * 0.16);
            path.lineTo(s * 0.64, s * 0.26);
            path.lineTo(s * 0.55, s * 0.34);
            path.lineTo(s * 0.55, s * 0.50);
            path.lineTo(s * 0.70, s * 0.62);
            path.lineTo(s * 0.70, s * 0.68);
            path.lineTo(s * 0.30, s * 0.68);
            path.lineTo(s * 0.30, s * 0.62);
            path.lineTo(s * 0.45, s * 0.50);
            path.lineTo(s * 0.45, s * 0.34);
            path.lineTo(s * 0.36, s * 0.26);
            path.closeSubpath();
            if (kind == IconPinOn) {
                p.setBrush(color);
            }
            p.drawPath(path);
            p.drawLine(QPointF(s * 0.5, s * 0.68), QPointF(s * 0.5, s * 0.88));
            break;
        }
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

#ifdef Q_OS_WIN
// 旧版 SDK 头文件里可能缺少这些 Windows 11 的 DWM 属性常量，这里显式定义。
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaUseImmersiveDarkModeLegacy = 19;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwaCaptionColor = 35;
constexpr DWORD kDwmCornerRound = 2; // DWMWCP_ROUND

/// 窗口 DPI：GetDpiForWindow 需要 Windows 10 1607+，动态取地址并回退到屏幕 DPI。
UINT windowDpi(HWND hwnd)
{
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    static const GetDpiForWindowFn fn = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindowFn>(
                            GetProcAddress(user32, "GetDpiForWindow"))
                      : nullptr;
    }();
    if (fn) {
        const UINT dpi = fn(hwnd);
        if (dpi > 0) {
            return dpi;
        }
    }
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) {
        ReleaseDC(nullptr, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96U;
}
#endif

} // namespace

MiniAppDialog::MiniAppDialog(const QUrl &serverOrigin, QWidget *parent)
    : QDialog(parent), m_storeUrl(serverOrigin.resolved(QUrl(QStringLiteral("/MiniApps"))))
{
    setAttribute(Qt::WA_DeleteOnClose);
    // 独立顶层窗口：不随主窗口最小化/隐藏到托盘一起收起。
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinMaxButtonsHint);
    setObjectName(QStringLiteral("miniAppCenter"));
    setWindowTitle(QStringLiteral("小程序与小游戏 · 静水空间"));
    setSizeGripEnabled(false);
    setMinimumSize(kMinWidth, kMinHeight);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    buildTitleBar();
    layout->addWidget(m_titleBar);

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("miniProgress"));
    m_progress->setFixedHeight(2);
    m_progress->setTextVisible(false);
    m_progress->hide();
    layout->addWidget(m_progress);

    m_statusBar = new QWidget(this);
    m_statusBar->setObjectName(QStringLiteral("miniStatusBar"));
    m_statusBar->setFixedHeight(kStatusBarHeight);
    auto *statusRow = new QHBoxLayout(m_statusBar);
    statusRow->setContentsMargins(12, 0, 12, 0);
    statusRow->setSpacing(0);
    m_status = new QLabel(QStringLiteral("正在验证小程序…"), m_statusBar);
    m_status->setObjectName(QStringLiteral("miniStatus"));
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusRow->addWidget(m_status, 1);
    layout->addWidget(m_statusBar);

    m_view = new JsspaceCefView(this);
    m_view->setMiniAppMode(serverOrigin);
    layout->addWidget(m_view, 1);

    m_statusHideTimer = new QTimer(this);
    m_statusHideTimer->setSingleShot(true);
    connect(m_statusHideTimer, &QTimer::timeout, this, [this]() { setStatusVisible(false); });

    // 小应用中心与站点当前外观保持一致（MainWindow 切换主题时会一并刷新）。
    applyProxyTheme(this);
    applyThemeIcons();

    connect(m_homeButton, &QPushButton::clicked, this, [this]() { m_view->load(m_storeUrl); });
    connect(m_backButton, &QPushButton::clicked, this, [this]() {
        if (m_view->canGoBack()) m_view->back();
        else m_view->load(m_storeUrl);
    });
    connect(m_reloadButton, &QPushButton::clicked, m_view, &JsspaceCefView::reload);
    connect(m_pinButton, &QPushButton::toggled, this, &MiniAppDialog::setPinned);
    connect(m_minButton, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(m_maxButton, &QPushButton::clicked, this, &MiniAppDialog::toggleMaximized);
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::close);

    connect(m_view, &JsspaceCefView::loadStarted, this, [this]() {
        m_progress->setValue(0);
        m_progress->show();
        m_statusHideTimer->stop();
        m_status->setText(QStringLiteral("正在打开…"));
        setStatusVisible(true);
    });
    connect(m_view, &JsspaceCefView::loadProgress, m_progress, &QProgressBar::setValue);
    connect(m_view, &JsspaceCefView::loadFinished, this, [this](bool ok) {
        m_progress->hide();
        if (ok) {
            m_status->setText(QStringLiteral("独立运行空间 · 不共享原生开放接口"));
            setStatusVisible(true);
            // 加载完成后状态条自动收起，把更多空间留给小程序内容。
            m_statusHideTimer->start(2600);
        } else {
            m_statusHideTimer->stop();
            m_status->setText(QStringLiteral("加载失败，请检查网络和服务端部署后点击刷新"));
            setStatusVisible(true);
        }
        if (ok) publishActive(isVisible() && !isMinimized());
    });
    connect(m_view, &JsspaceCefView::titleChanged, this, [this](const QString &title) {
        if (!title.isEmpty()) {
            setWindowTitle(title + QStringLiteral(" · 静水空间"));
            m_titleLabel->setText(title);
            m_titleLabel->setToolTip(title);
        }
    });
    connect(m_view, &JsspaceCefView::fullScreenChanged, this, [this](bool full) {
        if (full) enterFullScreen(); else exitFullScreen();
    });
    connect(m_view, &JsspaceCefView::toggleFullScreenRequested, this, [this]() {
        if (isFullScreen()) exitFullScreen(); else enterFullScreen();
    });
    connect(m_view, &JsspaceCefView::escapePressed, this, [this]() {
        if (isFullScreen()) exitFullScreen();
    });

    // 记住上次的置顶状态：主窗口隐藏到托盘后，置顶的小程序窗口仍保持在前台。
    if (QSettings().value(QStringLiteral("miniApp/pinned"), false).toBool()) {
        m_pinButton->setChecked(true);
    }

    restoreGeometryOrDefault();
    m_view->load(m_storeUrl);
}

MiniAppDialog::~MiniAppDialog() = default;

void MiniAppDialog::buildTitleBar()
{
    m_titleBar = new QWidget(this);
    m_titleBar->setObjectName(QStringLiteral("miniTitleBar"));
    m_titleBar->setFixedHeight(kTitleBarHeight);
    auto *row = new QHBoxLayout(m_titleBar);
    row->setContentsMargins(10, 0, 6, 0);
    row->setSpacing(8);

    m_markLabel = new QLabel(QStringLiteral("静"), m_titleBar);
    m_markLabel->setObjectName(QStringLiteral("titleMark"));
    m_markLabel->setFixedSize(24, 24);
    m_markLabel->setAlignment(Qt::AlignCenter);
    m_markLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    row->addWidget(m_markLabel);

    m_titleLabel = new QLabel(QStringLiteral("小程序与小游戏"), m_titleBar);
    m_titleLabel->setObjectName(QStringLiteral("titleText"));
    m_titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_titleLabel->setMinimumWidth(48);
    m_titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    row->addWidget(m_titleLabel, 1);

    auto makeNavButton = [this](const QString &text, const QString &name, const QString &tip) {
        auto *button = new QPushButton(text, m_titleBar);
        button->setObjectName(name);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedHeight(28);
        return button;
    };
    m_homeButton = makeNavButton(QStringLiteral("◈ 中心"), QStringLiteral("titleHome"),
                                 QStringLiteral("回到小程序中心"));
    m_backButton = makeNavButton(QStringLiteral("‹ 返回"), QStringLiteral("titleBack"),
                                 QStringLiteral("返回上一页"));
    m_reloadButton = makeNavButton(QStringLiteral("⟳ 刷新"), QStringLiteral("titleReload"),
                                   QStringLiteral("重新加载当前页面"));
    row->addWidget(m_homeButton);
    row->addWidget(m_backButton);
    row->addWidget(m_reloadButton);
    row->addSpacing(2);

    auto makeWindowButton = [this](const QString &name) {
        auto *button = new QPushButton(m_titleBar);
        button->setObjectName(name);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedSize(34, 30);
        button->setIconSize(QSize(16, 16));
        button->setProperty("titleButton", true);
        return button;
    };
    m_pinButton = makeWindowButton(QStringLiteral("titlePin"));
    m_pinButton->setCheckable(true);
    m_pinButton->setToolTip(QStringLiteral("置顶窗口"));
    m_minButton = makeWindowButton(QStringLiteral("titleMin"));
    m_minButton->setToolTip(QStringLiteral("最小化"));
    m_maxButton = makeWindowButton(QStringLiteral("titleMax"));
    m_maxButton->setToolTip(QStringLiteral("最大化"));
    m_closeButton = makeWindowButton(QStringLiteral("titleClose"));
    m_closeButton->setToolTip(QStringLiteral("关闭"));
    row->addWidget(m_pinButton);
    row->addWidget(m_minButton);
    row->addWidget(m_maxButton);
    row->addWidget(m_closeButton);
}

void MiniAppDialog::restoreGeometryOrDefault()
{
    QSettings settings;
    const QByteArray saved = settings.value(QStringLiteral("miniApp/geometry")).toByteArray();
    bool placed = false;
    if (!saved.isEmpty() && restoreGeometry(saved)) {
        const QRect frame = frameGeometry();
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen->availableGeometry().intersects(frame)) {
                placed = true;
                break;
            }
        }
    }
    if (!placed) {
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen) {
            screen = QGuiApplication::primaryScreen();
        }
        const QRect area = screen ? screen->availableGeometry() : QRect(0, 0, 1440, 900);
        // 按屏幕可用区域收缩默认尺寸，小屏幕上不溢出任务栏。
        const int width = qBound(kMinWidth, qMin(kDefaultWidth, area.width() - 96), qMax(kMinWidth, area.width()));
        const int height = qBound(kMinHeight, qMin(kDefaultHeight, area.height() - 96), qMax(kMinHeight, area.height()));
        resize(width, height);
        move(area.center() - QPoint(width / 2, height / 2));
    }
    updateWindowButtons();
}

void MiniAppDialog::saveGeometryNow()
{
    QSettings settings;
    settings.setValue(QStringLiteral("miniApp/geometry"), saveGeometry());
}

void MiniAppDialog::setStatusVisible(bool visible)
{
    m_statusWanted = visible;
    if (m_statusBar) {
        m_statusBar->setVisible(visible && !isFullScreen());
    }
}

void MiniAppDialog::setPinned(bool on)
{
    m_pinned = on;
    QSettings().setValue(QStringLiteral("miniApp/pinned"), on);
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd) {
        // 直接用 SetWindowPos 切换 topmost，避免 Qt 修改窗口标志时重建/隐藏窗口。
        SetWindowPos(hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
#endif
    m_pinButton->setToolTip(on ? QStringLiteral("取消置顶") : QStringLiteral("置顶窗口"));
    applyThemeIcons();
}

void MiniAppDialog::toggleMaximized()
{
    if (isMaximized()) {
        showNormal();
    } else {
        showMaximized();
    }
    updateWindowButtons();
}

void MiniAppDialog::updateWindowButtons()
{
    const bool full = isFullScreen();
    const bool zoomed = isMaximized() || full;
    if (m_titleBar) {
        m_titleBar->setVisible(!full);
    }
    if (m_statusBar) {
        m_statusBar->setVisible(!full && m_statusWanted);
    }
    if (m_maxButton) {
        m_maxButton->setToolTip(zoomed ? QStringLiteral("还原") : QStringLiteral("最大化"));
    }
    applyThemeIcons();
}

void MiniAppDialog::enterFullScreen()
{
    if (isFullScreen()) {
        return;
    }
    m_wasMaximized = isMaximized();
    showFullScreen();
    m_view->setAppFullScreen(true);
    updateWindowButtons();
}

void MiniAppDialog::exitFullScreen()
{
    if (!isFullScreen()) {
        m_view->setAppFullScreen(false);
        return;
    }
    if (m_wasMaximized) {
        showMaximized();
    } else {
        showNormal();
    }
    m_view->setAppFullScreen(false);
    updateWindowButtons();
}

void MiniAppDialog::applyThemeIcons()
{
    if (!m_pinButton || !m_minButton || !m_maxButton || !m_closeButton) {
        return;
    }
    const UiThemeColors theme = currentUiTheme();
    const QColor ink = theme.text;
    m_pinButton->setIcon(makeTitleIcon(m_pinned ? IconPinOn : IconPin, m_pinned ? theme.accent : ink));
    m_minButton->setIcon(makeTitleIcon(IconMinimize, ink));
    m_maxButton->setIcon(
        makeTitleIcon(isMaximized() || isFullScreen() ? IconRestore : IconMaximize, ink));
    m_closeButton->setIcon(makeTitleIcon(IconClose, ink));
}

void MiniAppDialog::applyNativeFrame()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) {
        return;
    }
    // 保留系统框样式以拿到原生阴影、Win11 圆角、贴靠与最小化/最大化动画，
    // 再通过 WM_NCCALCSIZE 让客户区铺满整个窗口，系统标题栏不会绘制出来。
    LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
    style &= ~static_cast<LONG_PTR>(WS_POPUP);
    style |= WS_THICKFRAME | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    SetWindowLongPtr(hwnd, GWL_STYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
#endif
}

void MiniAppDialog::applyDwmFrame()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) {
        return;
    }
    const UiThemeColors theme = currentUiTheme();
    // 深/浅色标题栏（Windows 10 1809 起支持，20H1 后属性号改为 20）。
    const BOOL useDark = theme.light ? FALSE : TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkModeLegacy, &useDark, sizeof(useDark));
    }
    // Windows 11：圆角窗口 + 边框颜色 + 标题栏底色，跟随站点当前外观。
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    const COLORREF border = RGB(theme.border.red(), theme.border.green(), theme.border.blue());
    DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &border, sizeof(border));
    const COLORREF caption = RGB(theme.bg.red(), theme.bg.green(), theme.bg.blue());
    DwmSetWindowAttribute(hwnd, kDwmwaCaptionColor, &caption, sizeof(caption));
#endif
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
    if (event->type() == QEvent::WindowStateChange) {
        updateWindowButtons();
    }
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
    // 首次显示前先补回系统框样式，Qt 随后的显示流程会按新样式重算窗口区域。
    if (!m_nativeFrameApplied) {
        applyNativeFrame();
        m_nativeFrameApplied = true;
    }
    QDialog::showEvent(event);
    // 隐藏期间切换过主题时补一次样式，保证重新显示时与当前站点外观一致。
    applyProxyTheme(this);
    applyDwmFrame();
    applyThemeIcons();
    updateWindowButtons();
    publishActive(!isMinimized());
}

void MiniAppDialog::closeEvent(QCloseEvent *event)
{
    saveGeometryNow();
    publishActive(false);
    QDialog::closeEvent(event);
}

bool MiniAppDialog::event(QEvent *event)
{
    const QEvent::Type type = event ? event->type() : QEvent::None;
    if (type == QEvent::StyleChange || type == QEvent::PaletteChange) {
        // 主题切换时重新生成按钮图标，并刷新 DWM 深/浅色与边框颜色。
        applyThemeIcons();
        if (isVisible()) {
            applyDwmFrame();
        }
    }
    return QDialog::event(event);
}

bool MiniAppDialog::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        if (msg && msg->hwnd && result) {
            switch (msg->message) {
            case WM_NCCALCSIZE:
                if (msg->wParam == TRUE) {
                    // 去掉系统标题栏与边框：客户区铺满整个窗口。
                    *result = 0;
                    return true;
                }
                break;
            case WM_GETMINMAXINFO: {
                auto *info = reinterpret_cast<MINMAXINFO *>(msg->lParam);
                if (info) {
                    const UINT dpi = windowDpi(msg->hwnd);
                    info->ptMinTrackSize.x = MulDiv(kMinWidth, static_cast<int>(dpi), 96);
                    info->ptMinTrackSize.y = MulDiv(kMinHeight, static_cast<int>(dpi), 96);
                    // 自定义边框窗口最大化时默认铺满整块屏幕，这里改回贴合工作区（不盖住任务栏）。
                    HMONITOR monitor = MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (monitor && GetMonitorInfo(monitor, &mi)) {
                        info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                        info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                        info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                        info->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                    }
                }
                *result = 0;
                return true;
            }
            case WM_NCHITTEST: {
                if (isFullScreen()) {
                    break;
                }
                const POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
                RECT wr{};
                if (!GetWindowRect(msg->hwnd, &wr)) {
                    break;
                }
                const int x = pt.x - wr.left;
                const int y = pt.y - wr.top;
                const int w = wr.right - wr.left;
                const int h = wr.bottom - wr.top;
                // 四边/四角缩放热区（最大化时不再缩放）。
                if (!IsZoomed(msg->hwnd) && !IsIconic(msg->hwnd)) {
                    const UINT dpi = windowDpi(msg->hwnd);
                    const int border = MulDiv(6, static_cast<int>(dpi), 96);
                    const bool left = x >= 0 && x < border;
                    const bool right = x <= w && x > w - border;
                    const bool top = y >= 0 && y < border;
                    const bool bottom = y <= h && y > h - border;
                    if (top && left) { *result = HTTOPLEFT; return true; }
                    if (top && right) { *result = HTTOPRIGHT; return true; }
                    if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
                    if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
                    if (left) { *result = HTLEFT; return true; }
                    if (right) { *result = HTRIGHT; return true; }
                    if (top) { *result = HTTOP; return true; }
                    if (bottom) { *result = HTBOTTOM; return true; }
                }
                // 标题栏空白/标题区域交给系统处理拖动、双击最大化与贴靠；按钮区域仍走客户区。
                if (m_titleBar && m_titleBar->isVisible()) {
                    const QPoint local = m_titleBar->mapFromGlobal(QCursor::pos());
                    if (m_titleBar->rect().contains(local)) {
                        bool onButton = false;
                        for (QWidget *child = m_titleBar->childAt(local); child && child != m_titleBar;
                             child = child->parentWidget()) {
                            if (qobject_cast<QAbstractButton *>(child)) {
                                onButton = true;
                                break;
                            }
                        }
                        if (!onButton) {
                            *result = HTCAPTION;
                            return true;
                        }
                    }
                }
                *result = HTCLIENT;
                return true;
            }
            case WM_NCACTIVATE:
                // 失焦时不让系统重画默认标题栏，保持自绘外观。
                if (msg->wParam == FALSE) {
                    *result = TRUE;
                    return true;
                }
                break;
            default:
                break;
            }
        }
    }
#endif
    return QDialog::nativeEvent(eventType, message, result);
}
