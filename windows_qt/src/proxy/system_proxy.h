#pragma once

#include <QString>

/// Windows「Internet 选项」里的系统代理（WinINET）读写。
///
/// 所有客户端（Chrome/Edge、Chromium/CEF 客户端、大多数 Electron 应用）读取的都是
/// 同一个注册表位置，所以设置一次即可让系统里的大部分程序走本地内核。
class SystemProxy
{
public:
    /// 默认绕过列表：本机、内网网段与常见私有域名。
    static QString defaultBypassList();

    /// 在修改系统设置前记录当前状态，便于退出时还原。
    static void snapshot();
    static bool hasSnapshot();
    /// 还原到快照里的状态。没有快照时直接关闭代理。
    static bool restore(QString *error = nullptr);

    static bool enable(const QString &host, int port, const QString &bypass,
                       QString *error = nullptr);
    static bool disable(QString *error = nullptr);

    static bool isEnabled();
    static QString currentServer();

private:
    static void notifySystem();
};
