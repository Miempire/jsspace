#include "proxy_ui.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QPalette>
#include <QWidget>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

QString proxyDialogStyle()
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
)QSS");
}

namespace {

/// 深色调色板：样式表覆盖不到的地方（原生绘制的边角、弹出窗口）靠它兜底。
QPalette proxyDarkPalette()
{
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(QStringLiteral("#0b1626")));
    palette.setColor(QPalette::WindowText, QColor(QStringLiteral("#cbd5e1")));
    palette.setColor(QPalette::Base, QColor(QStringLiteral("#0a1421")));
    palette.setColor(QPalette::AlternateBase, QColor(QStringLiteral("#0c1828")));
    palette.setColor(QPalette::Text, QColor(QStringLiteral("#e2e8f0")));
    palette.setColor(QPalette::Button, QColor(QStringLiteral("#16283f")));
    palette.setColor(QPalette::ButtonText, QColor(QStringLiteral("#dbe6f2")));
    palette.setColor(QPalette::BrightText, QColor(QStringLiteral("#f87171")));
    palette.setColor(QPalette::Highlight, QColor(QStringLiteral("#14b8a6")));
    palette.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#04211f")));
    palette.setColor(QPalette::ToolTipBase, QColor(QStringLiteral("#0e1c30")));
    palette.setColor(QPalette::ToolTipText, QColor(QStringLiteral("#dbe6f2")));
    palette.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#5b6b82")));
    palette.setColor(QPalette::Link, QColor(QStringLiteral("#38bdf8")));
    palette.setColor(QPalette::Mid, QColor(QStringLiteral("#1e3350")));
    palette.setColor(QPalette::Dark, QColor(QStringLiteral("#08111d")));
    palette.setColor(QPalette::Light, QColor(QStringLiteral("#1d3550")));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(QStringLiteral("#5b6b82")));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(QStringLiteral("#5b6b82")));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(QStringLiteral("#5b6b82")));
    return palette;
}

/// 标题栏默认是系统浅色，和深色内容拼在一起很跳，这里一并改成深色。
void applyDarkTitleBar(QWidget *widget)
{
#ifdef Q_OS_WIN
    if (!widget) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(widget->winId());
    if (!hwnd) {
        return;
    }
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    // Windows 11 允许直接指定标题栏底色，失败就算了。
    const COLORREF caption = RGB(12, 23, 40);
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
#else
    Q_UNUSED(widget)
#endif
}

/// QToolTip 是独立顶层窗口，只能通过应用级样式表上色（只匹配提示框，不影响主界面）。
void ensureProxyTooltipStyle()
{
    static bool applied = false;
    if (applied) {
        return;
    }
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app) {
        return;
    }
    applied = true;
    const QString rule = QStringLiteral(
        "QToolTip{background:#0e1c30;color:#dbe6f2;"
        "border:1px solid rgba(148,163,184,.30);border-radius:6px;padding:4px 8px;}");
    app->setStyleSheet(app->styleSheet() + rule);
}

} // namespace

void applyProxyTheme(QWidget *widget)
{
    if (!widget) {
        return;
    }
    widget->setStyleSheet(proxyDialogStyle());
    widget->setPalette(proxyDarkPalette());
    ensureProxyTooltipStyle();
    applyDarkTitleBar(widget);
}
