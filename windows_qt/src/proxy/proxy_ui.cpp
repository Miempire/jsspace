#include "proxy_ui.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPalette>
#include <QWidget>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {

QString proxyDialogStyleTemplate()
{
    return QStringLiteral(R"QSS(
QDialog { background: #0b1626; color: #cbd5e1; }
QLabel { color: #cbd5e1; background: transparent; }
QLabel#hint { color: #7f8ea3; }
QTabWidget::pane {
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 10px;
    background: #0e1c30;
    top: -1px;
}
QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent;
    color: #94a3b8;
    padding: 8px 20px;
    margin-right: 4px;
    border-radius: 8px;
    font-size: 13px;
}
QTabBar::tab:hover { color: #dbe6f2; background: rgba(148,163,184,.10); }
QTabBar::tab:selected {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,stop:1 #0ea5e9);
    color: #04211f;
    font-weight: 600;
}
QTabBar::scroller { width: 22px; }
QTabBar QToolButton {
    background: #16283f;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 6px;
}
QPushButton {
    background: #16283f;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 8px;
    padding: 6px 14px;
    color: #dbe6f2;
    font-size: 13px;
}
QPushButton:hover { background: #1d3550; }
QPushButton:pressed { background: #122033; }
QPushButton:disabled { color: #5b6b82; border-color: rgba(148,163,184,.10); }
QPushButton#primary {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,stop:1 #0ea5e9);
    color: #04211f;
    font-weight: 600;
    border: none;
    padding: 7px 20px;
}
QPushButton#primary:hover {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #2dd4bf,stop:1 #38bdf8);
}
QPushButton#danger { border-color: rgba(248,113,113,.45); color: #fca5a5; }
QPushButton#danger:hover { background: rgba(248,113,113,.16); }
QToolButton {
    background: #16283f;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 6px;
    color: #dbe6f2;
}
QToolButton:hover { background: #1d3550; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit, QTextBrowser {
    background: #0a1421;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 8px;
    padding: 5px 8px;
    color: #e2e8f0;
    selection-background-color: #14b8a6;
    selection-color: #04211f;
}
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus {
    border-color: #2dd4bf;
}
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled,
QPlainTextEdit:disabled, QCheckBox:disabled {
    color: #5b6b82;
    border-color: rgba(148,163,184,.10);
}
QSpinBox, QDoubleSpinBox { padding-right: 20px; }
QSpinBox::up-button, QDoubleSpinBox::up-button {
    subcontrol-origin: border;
    subcontrol-position: top right;
    width: 18px;
    background: #122033;
    border-left: 1px solid rgba(148,163,184,.22);
    border-top-right-radius: 7px;
}
QSpinBox::down-button, QDoubleSpinBox::down-button {
    subcontrol-origin: border;
    subcontrol-position: bottom right;
    width: 18px;
    background: #122033;
    border-left: 1px solid rgba(148,163,184,.22);
    border-bottom-right-radius: 7px;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover,
QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background: #1d3550; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow {
    image: none;
    width: 0; height: 0;
    border-left: 4px solid transparent;
    border-right: 4px solid transparent;
    border-bottom: 5px solid #94a3b8;
}
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow {
    image: none;
    width: 0; height: 0;
    border-left: 4px solid transparent;
    border-right: 4px solid transparent;
    border-top: 5px solid #94a3b8;
}
QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: center right;
    width: 20px;
    border: none;
    background: transparent;
}
QComboBox::down-arrow {
    image: none;
    width: 0; height: 0;
    border-left: 4px solid transparent;
    border-right: 4px solid transparent;
    border-top: 5px solid #94a3b8;
}
QComboBox QAbstractItemView {
    background: #0e1c30;
    color: #e2e8f0;
    border: 1px solid rgba(148,163,184,.22);
    selection-background-color: #14395c;
    outline: none;
}
QCheckBox, QRadioButton { color: #cbd5e1; spacing: 8px; }
QCheckBox::indicator, QRadioButton::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid rgba(148,163,184,.45);
    background: #0a1421;
}
QRadioButton::indicator { border-radius: 8px; }
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background: #2dd4bf;
    border-color: #2dd4bf;
}
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: #2dd4bf; }
QTableWidget, QTableView {
    background: #0a1421;
    alternate-background-color: #0c1828;
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 10px;
    gridline-color: rgba(148,163,184,.10);
    color: #dbe6f2;
    selection-background-color: #14395c;
    selection-color: #e2f7f3;
    outline: none;
}
QTableWidget::item { padding: 4px 6px; }
QTableCornerButton::section {
    background: #0e1c30;
    border: none;
    border-right: 1px solid rgba(148,163,184,.18);
    border-bottom: 1px solid rgba(148,163,184,.18);
}
QHeaderView::section {
    background: #0e1c30;
    color: #94a3b8;
    border: none;
    border-bottom: 1px solid rgba(148,163,184,.18);
    border-right: 1px solid rgba(148,163,184,.10);
    padding: 7px 6px;
    font-weight: 600;
}
QGroupBox {
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 10px;
    margin-top: 16px;
    padding: 14px 12px 10px 12px;
    color: #7dd3fc;
    font-weight: 600;
}
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 6px; }
QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical {
    background: rgba(148,163,184,.35);
    border-radius: 5px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover { background: rgba(148,163,184,.55); }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal {
    background: rgba(148,163,184,.35);
    border-radius: 5px;
    min-width: 24px;
}
QScrollBar::handle:horizontal:hover { background: rgba(148,163,184,.55); }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QMenu {
    background: #0e1c30;
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 8px;
    padding: 6px;
}
QMenu::item {
    padding: 6px 24px 6px 12px;
    border-radius: 6px;
    color: #cbd5e1;
}
QMenu::item:selected { background: #14395c; color: #e2f7f3; }
QMenu::separator { height: 1px; background: rgba(148,163,184,.14); margin: 4px 8px; }
QToolTip {
    background: #0e1c30;
    color: #dbe6f2;
    border: 1px solid rgba(148,163,184,.30);
    border-radius: 6px;
    padding: 4px 8px;
}
QStatusBar { color: #94a3b8; background: transparent; }
QFrame#bottomBar { border: none; border-top: 1px solid rgba(148,163,184,.16); }
QProgressBar {
    background: #0a1421;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 6px;
    color: #dbe6f2;
}
QProgressBar::chunk {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,stop:1 #0ea5e9);
    border-radius: 5px;
}
QListWidget, QListView {
    background: #0a1421;
    alternate-background-color: #0c1828;
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 10px;
    color: #dbe6f2;
    selection-background-color: #14395c;
    selection-color: #e2f7f3;
    outline: none;
}
QListWidget::item, QListView::item { padding: 8px 10px; border-radius: 8px; }
QListWidget::item:selected, QListView::item:selected {
    background: #14395c;
    color: #e2f7f3;
}
QSlider::groove:horizontal { height: 4px; background: rgba(148,163,184,.24); border-radius: 2px; }
QSlider::sub-page:horizontal {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,stop:1 #38bdf8);
    border-radius: 2px;
}
QSlider::add-page:horizontal { background: transparent; }
QSlider::handle:horizontal {
    width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; background: #2dd4bf;
}
QFrame#stage {
    background: qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #16283f,stop:1 #0e1c30);
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 14px;
}
QLabel#info, QLabel#videoTime, QLabel#videoMuted { color: #94a3b8; font-size: 11px; }
QLabel#status { color: #38bdf8; font-size: 11px; }
QLabel#statusError { color: #fca5a5; font-size: 11px; }
QLabel#videoTitle { color: #e2e8f0; font-size: 13px; font-weight: 600; }
QWidget#videoBar { background: #0e1c30; border-top: 1px solid rgba(148,163,184,.18); }
QPushButton#videoPlay {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #2dd4bf,stop:1 #0ea5e9);
    color: #04211f; border: none; border-radius: 17px; font-size: 13px; font-weight: 700;
}
QPushButton#videoGhost {
    background: #16283f; border: 1px solid rgba(148,163,184,.24);
    color: #cbd5e1; font-size: 12px; border-radius: 8px; padding: 6px 12px;
}
QPushButton#videoGhost:hover { background: #1d3550; border-color: #38bdf8; }
QWidget#miniTitleBar { background: #0e1c30; border-bottom: 1px solid rgba(148,163,184,.14); }
QLabel#titleMark {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #14b8a6,stop:1 #0ea5e9);
    color: #04211f; border-radius: 7px; font-size: 12px; font-weight: 800;
}
QLabel#titleText { color: #dbe6f2; font-size: 13px; font-weight: 600; }
QWidget#miniStatusBar { background: #0e1c30; border-bottom: 1px solid rgba(148,163,184,.14); }
QLabel#miniStatus { color: #94a3b8; font-size: 11px; background: transparent; }
QProgressBar#miniProgress { background: #0a1421; border: none; border-radius: 0; }
QProgressBar#miniProgress::chunk {
    background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,stop:1 #0ea5e9);
    border-radius: 0;
}
QPushButton#titleHome, QPushButton#titleBack, QPushButton#titleReload {
    background: #16283f; border: 1px solid rgba(148,163,184,.18); color: #dbe6f2;
    border-radius: 8px; padding: 4px 10px; font-size: 12px;
}
QPushButton#titleHome:hover, QPushButton#titleBack:hover, QPushButton#titleReload:hover {
    background: #1d3550; border-color: #38bdf8;
}
QPushButton#titleHome:pressed, QPushButton#titleBack:pressed, QPushButton#titleReload:pressed {
    background: #122033;
}
QPushButton#titlePin, QPushButton#titleMin, QPushButton#titleMax, QPushButton#titleClose {
    background: transparent; border: none; border-radius: 7px; padding: 0;
}
QPushButton#titlePin:hover, QPushButton#titleMin:hover, QPushButton#titleMax:hover {
    background: rgba(148,163,184,.16);
}
QPushButton#titlePin:pressed, QPushButton#titleMin:pressed, QPushButton#titleMax:pressed {
    background: rgba(148,163,184,.24);
}
QPushButton#titlePin:checked { background: rgba(20,184,166,.2); }
QPushButton#titleClose:hover { background: rgba(248,113,113,.2); }
QPushButton#titleClose:pressed { background: rgba(248,113,113,.32); }
)QSS");
}

/// 当前原生窗口配色：默认值与原深色配色一致，MainWindow 拿到站点外观后覆盖。
UiThemeColors g_uiTheme;
/// 动态主题刷新节流用的计时器。
QElapsedTimer g_windowRefreshClock;

QColor mixColor(const QColor &from, const QColor &to, double t)
{
    const double k = qBound(0.0, t, 1.0);
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * k,
                            from.greenF() + (to.greenF() - from.greenF()) * k,
                            from.blueF() + (to.blueF() - from.blueF()) * k);
}

QString colorHex(const QColor &color)
{
    return color.name(QColor::HexRgb);
}

QString borderRgb(const QColor &color)
{
    return QStringLiteral("%1,%2,%3").arg(color.red()).arg(color.green()).arg(color.blue());
}

/// 调色板：样式表覆盖不到的地方（原生绘制的边角、弹出窗口）靠它兜底。
QPalette proxyThemePalette()
{
    const QColor field = mixColor(g_uiTheme.bg, g_uiTheme.surface, 0.35);
    const QColor mutedDim = mixColor(g_uiTheme.muted, g_uiTheme.surface, 0.35);
    QPalette palette;
    palette.setColor(QPalette::Window, g_uiTheme.bg);
    palette.setColor(QPalette::WindowText, g_uiTheme.text);
    palette.setColor(QPalette::Base, field);
    palette.setColor(QPalette::AlternateBase, mixColor(g_uiTheme.bg, g_uiTheme.surface, 0.5));
    palette.setColor(QPalette::Text, g_uiTheme.text);
    palette.setColor(QPalette::Button, g_uiTheme.surface2);
    palette.setColor(QPalette::ButtonText, g_uiTheme.text);
    palette.setColor(QPalette::BrightText, g_uiTheme.danger);
    palette.setColor(QPalette::Highlight, g_uiTheme.accent);
    palette.setColor(QPalette::HighlightedText, g_uiTheme.accentInk);
    palette.setColor(QPalette::ToolTipBase, g_uiTheme.surface);
    palette.setColor(QPalette::ToolTipText, g_uiTheme.text);
    palette.setColor(QPalette::PlaceholderText, mutedDim);
    palette.setColor(QPalette::Link, g_uiTheme.blue);
    palette.setColor(QPalette::Mid, mixColor(g_uiTheme.surface2, g_uiTheme.surface3, 0.5));
    palette.setColor(QPalette::Dark, mixColor(g_uiTheme.bg, QColor(0, 0, 0), 0.35));
    palette.setColor(QPalette::Light, g_uiTheme.surface3);
    palette.setColor(QPalette::Disabled, QPalette::Text, mutedDim);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, mutedDim);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, mutedDim);
    return palette;
}

/// 标题栏跟随当前主题：浅色用亮色标题栏，深色用暗色标题栏，底色取主题背景色。
void applyWindowTitleBar(QWidget *widget)
{
#ifdef Q_OS_WIN
    if (!widget) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(widget->winId());
    if (!hwnd) {
        return;
    }
    BOOL dark = g_uiTheme.light ? FALSE : TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    // Windows 11 允许直接指定标题栏底色，失败就算了。
    const COLORREF caption =
        RGB(g_uiTheme.bg.red(), g_uiTheme.bg.green(), g_uiTheme.bg.blue());
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
#else
    Q_UNUSED(widget)
#endif
}

/// QToolTip 是独立顶层窗口，只能通过应用级样式表上色（只匹配提示框，不影响主界面）。
void ensureProxyTooltipStyle()
{
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app) {
        return;
    }
    static QString applied;
    const QString rule =
        QStringLiteral("QToolTip{background:%1;color:%2;border:1px solid rgba(%3,.30);"
                       "border-radius:6px;padding:4px 8px;}")
            .arg(colorHex(g_uiTheme.surface), colorHex(g_uiTheme.text),
                 borderRgb(g_uiTheme.border));
    if (rule == applied) {
        return;
    }
    QString sheet = app->styleSheet();
    if (!applied.isEmpty()) {
        sheet.remove(applied);
    }
    app->setStyleSheet(sheet + rule);
    applied = rule;
}

} // namespace

QString proxyDialogStyle()
{
    QString style = proxyDialogStyleTemplate();
    // 先把模板里的固定色换成占位符，再统一替换成当前主题色，避免色值之间互相覆盖。
    auto mark = [&style](const char *token, const char *placeholder) {
        style.replace(QLatin1String(token), QLatin1String(placeholder));
    };
    mark("#0b1626", "@@BG@@");
    mark("#0e1c30", "@@SURFACE@@");
    mark("#0a1421", "@@FIELD@@");
    mark("#0c1828", "@@ALT@@");
    mark("#16283f", "@@SURFACE2@@");
    mark("#1d3550", "@@SURFACE3@@");
    mark("#122033", "@@SURFACE2D@@");
    mark("#cbd5e1", "@@TEXT1@@");
    mark("#dbe6f2", "@@TEXT2@@");
    mark("#e2e8f0", "@@TEXT3@@");
    mark("#e2f7f3", "@@TEXT4@@");
    mark("#94a3b8", "@@MUTED1@@");
    mark("#7f8ea3", "@@MUTED2@@");
    mark("#5b6b82", "@@MUTED3@@");
    mark("#14b8a6", "@@ACCENT@@");
    mark("#2dd4bf", "@@ACCENT2@@");
    mark("#0ea5e9", "@@BLUE@@");
    mark("#38bdf8", "@@BLUE2@@");
    mark("#04211f", "@@INK@@");
    mark("#14395c", "@@SELECT@@");
    mark("#fca5a5", "@@DANGER1@@");
    mark("#f87171", "@@DANGER@@");
    mark("148,163,184", "@@BORDERRGB@@");
    mark("248,113,113", "@@DANGERRGB@@");
    mark("20,184,166", "@@ACCENTRGB@@");

    style.replace(QStringLiteral("@@BG@@"), colorHex(g_uiTheme.bg));
    style.replace(QStringLiteral("@@SURFACE@@"), colorHex(g_uiTheme.surface));
    style.replace(QStringLiteral("@@FIELD@@"),
                  colorHex(mixColor(g_uiTheme.bg, g_uiTheme.surface, 0.35)));
    style.replace(QStringLiteral("@@ALT@@"),
                  colorHex(mixColor(g_uiTheme.bg, g_uiTheme.surface, 0.5)));
    style.replace(QStringLiteral("@@SURFACE2@@"), colorHex(g_uiTheme.surface2));
    style.replace(QStringLiteral("@@SURFACE3@@"), colorHex(g_uiTheme.surface3));
    style.replace(QStringLiteral("@@SURFACE2D@@"),
                  colorHex(mixColor(g_uiTheme.surface, g_uiTheme.surface2, 0.5)));
    style.replace(QStringLiteral("@@TEXT1@@"), colorHex(g_uiTheme.text));
    style.replace(QStringLiteral("@@TEXT2@@"), colorHex(g_uiTheme.text));
    style.replace(QStringLiteral("@@TEXT3@@"), colorHex(g_uiTheme.text));
    style.replace(QStringLiteral("@@TEXT4@@"), colorHex(g_uiTheme.text));
    style.replace(QStringLiteral("@@MUTED1@@"), colorHex(g_uiTheme.muted));
    style.replace(QStringLiteral("@@MUTED2@@"), colorHex(g_uiTheme.muted));
    style.replace(QStringLiteral("@@MUTED3@@"),
                  colorHex(mixColor(g_uiTheme.muted, g_uiTheme.surface, 0.35)));
    style.replace(QStringLiteral("@@ACCENT@@"), colorHex(g_uiTheme.accent));
    style.replace(QStringLiteral("@@ACCENT2@@"), colorHex(g_uiTheme.accentDim));
    style.replace(QStringLiteral("@@BLUE@@"), colorHex(g_uiTheme.blue));
    style.replace(QStringLiteral("@@BLUE2@@"), colorHex(g_uiTheme.blue));
    style.replace(QStringLiteral("@@INK@@"), colorHex(g_uiTheme.accentInk));
    style.replace(QStringLiteral("@@SELECT@@"),
                  colorHex(mixColor(g_uiTheme.accentDim, g_uiTheme.surface, 0.65)));
    style.replace(QStringLiteral("@@DANGER1@@"), colorHex(g_uiTheme.danger));
    style.replace(QStringLiteral("@@DANGER@@"), colorHex(g_uiTheme.danger));
    style.replace(QStringLiteral("@@BORDERRGB@@"), borderRgb(g_uiTheme.border));
    style.replace(QStringLiteral("@@DANGERRGB@@"), borderRgb(g_uiTheme.danger));
    style.replace(QStringLiteral("@@ACCENTRGB@@"), borderRgb(g_uiTheme.accent));
    return style;
}

void applyProxyTheme(QWidget *widget)
{
    if (!widget) {
        return;
    }
    widget->setProperty("jssProxyThemed", true);
    widget->setStyleSheet(proxyDialogStyle());
    widget->setPalette(proxyThemePalette());
    ensureProxyTooltipStyle();
    applyWindowTitleBar(widget);
}

void refreshThemedWindows()
{
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app) {
        return;
    }
    g_windowRefreshClock.restart();
    const QWidgetList widgets = app->topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (!widget || !widget->isVisible()) {
            continue;
        }
        if (!widget->property("jssProxyThemed").toBool()) {
            continue;
        }
        applyProxyTheme(widget);
    }
}

UiThemeColors currentUiTheme()
{
    return g_uiTheme;
}

void setUiTheme(const UiThemeColors &theme)
{
    g_uiTheme = theme;
    ensureProxyTooltipStyle();
    // 动态主题逐帧变化时按 350ms 节流，静态主题切换立即刷新已打开的窗口。
    if (!theme.animated || !g_windowRefreshClock.isValid()
        || g_windowRefreshClock.elapsed() >= 350) {
        refreshThemedWindows();
    }
}
