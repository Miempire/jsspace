#include "proxy_ui.h"

QString proxyDialogStyle()
{
    return QStringLiteral(R"QSS(
QDialog { background: #0b1626; color: #cbd5e1; }
QLabel { color: #cbd5e1; background: transparent; }
QLabel#hint { color: #7f8ea3; }
QLabel#title { color: #7dd3fc; font-size: 13px; font-weight: 700; letter-spacing: 1px; }
QTabWidget::pane {
    border: 1px solid rgba(148,163,184,.18);
    border-radius: 10px;
    background: #0e1c30;
    top: -1px;
}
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
QPushButton#primary:hover { background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #2dd4bf,stop:1 #38bdf8); }
QPushButton#danger { border-color: rgba(248,113,113,.45); color: #fca5a5; }
QPushButton#danger:hover { background: rgba(248,113,113,.16); }
QLineEdit, QSpinBox, QComboBox, QPlainTextEdit, QTextEdit, QTextBrowser {
    background: #0a1421;
    border: 1px solid rgba(148,163,184,.22);
    border-radius: 8px;
    padding: 5px 8px;
    color: #e2e8f0;
    selection-background-color: #14b8a6;
    selection-color: #04211f;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus {
    border-color: #2dd4bf;
}
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled { color: #5b6b82; }
QComboBox::drop-down { border: none; width: 18px; }
QComboBox QAbstractItemView {
    background: #0e1c30;
    color: #e2e8f0;
    border: 1px solid rgba(148,163,184,.22);
    selection-background-color: #14395c;
    outline: none;
}
QCheckBox { color: #cbd5e1; spacing: 8px; }
QCheckBox::indicator {
    width: 16px; height: 16px;
    border-radius: 4px;
    border: 1px solid rgba(148,163,184,.45);
    background: transparent;
}
QCheckBox::indicator:checked { background: #2dd4bf; border-color: #2dd4bf; }
QCheckBox::indicator:hover { border-color: #2dd4bf; }
QTableWidget {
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
QHeaderView::section {
    background: #0e1c30;
    color: #94a3b8;
    border: none;
    border-bottom: 1px solid rgba(148,163,184,.18);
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
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QStatusBar { color: #94a3b8; }
)QSS");
}
