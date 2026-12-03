#pragma once

#include <QString>

class QWidget;

/// 代理相关窗口统一使用的深色配色，与主界面（#0e1c30 + 青蓝渐变）保持一致。
QString proxyDialogStyle();

/// 把统一主题套到某个窗口上：样式表 + 深色调色板 + 深色提示框。
/// 之后新建的子窗口（消息框、输入框）也会继承同一套配色，不会再露白。
void applyProxyTheme(QWidget *widget);
