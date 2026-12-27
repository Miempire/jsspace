#pragma once

#include <QColor>
#include <QString>

class QWidget;

/// 原生窗口（设置、代理、小应用中心、本地音乐、视频播放器等）统一配色，
/// 由 MainWindow 跟随站点当前外观预设更新。
struct UiThemeColors
{
    bool light = false;
    bool animated = false;
    QColor bg{0x0b, 0x16, 0x26};
    QColor surface{0x0e, 0x1c, 0x30};
    QColor surface2{0x16, 0x28, 0x3f};
    QColor surface3{0x1d, 0x35, 0x50};
    QColor border{0x29, 0x36, 0x4a};
    QColor text{0xdb, 0xe6, 0xf2};
    QColor muted{0x94, 0xa3, 0xb8};
    QColor accent{0x14, 0xb8, 0xa6};
    QColor accentDim{0x2d, 0xd4, 0xbf};
    QColor accentInk{0x04, 0x21, 0x1f};
    QColor blue{0x0e, 0xa5, 0xe9};
    QColor danger{0xf8, 0x71, 0x71};
};

/// 代理相关窗口统一使用的配色（按当前 UiThemeColors 生成）。
QString proxyDialogStyle();

/// 把统一主题套到某个窗口上：样式表 + 调色板 + 提示框 + 标题栏。
/// 之后新建的子窗口（消息框、输入框）也会继承同一套配色，不会再露白。
void applyProxyTheme(QWidget *widget);

/// 跟随站点外观更新原生窗口配色：保存新配色并刷新已打开的统一主题窗口。
/// 动态主题会按节流刷新，避免逐帧重刷整窗样式表。
void setUiTheme(const UiThemeColors &theme);

/// 当前生效的原生窗口配色（供自绘标题栏、DWM 边框等读取）。
UiThemeColors currentUiTheme();

/// 立即按当前配色刷新所有可见的统一主题窗口。
void refreshThemedWindows();
