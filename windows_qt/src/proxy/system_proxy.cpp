#include "system_proxy.h"

#include <QSettings>
#include <QStringList>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wininet.h>
#endif

namespace {

/// Internet 选项对应的注册表位置（按用户，无需管理员权限）。
QString internetSettingsKey()
{
    return QStringLiteral(
        "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings");
}

/// 通知系统与已运行的浏览器重新读取代理配置。
void refreshInternetOptions()
{
#ifdef Q_OS_WIN
    InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
    InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
    // 广播一次设置变更，部分程序（含 Chromium 内核）依赖这条消息。
    DWORD_PTR result = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"Wininet"), SMTO_ABORTIFHUNG, 1500, &result);
#endif
}

} // namespace

QString SystemProxy::defaultBypassList()
{
    return QStringLiteral("<local>;localhost;127.*;10.*;172.16.*;172.17.*;172.18.*;"
                          "172.19.*;172.2*;172.30.*;172.31.*;192.168.*;*.local");
}

void SystemProxy::snapshot()
{
    QSettings app;
    // 已经保存过快照就不再覆盖，避免把「已开启」的状态当成原始状态。
    if (app.value(QStringLiteral("proxy/backup/has"), false).toBool()) {
        return;
    }
    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    app.setValue(QStringLiteral("proxy/backup/has"), true);
    app.setValue(QStringLiteral("proxy/backup/enable"),
                 settings.value(QStringLiteral("ProxyEnable"), 0).toInt());
    app.setValue(QStringLiteral("proxy/backup/server"),
                 settings.value(QStringLiteral("ProxyServer")).toString());
    app.setValue(QStringLiteral("proxy/backup/override"),
                 settings.value(QStringLiteral("ProxyOverride")).toString());
    app.setValue(QStringLiteral("proxy/backup/serverPresent"),
                 settings.contains(QStringLiteral("ProxyServer")));
    app.setValue(QStringLiteral("proxy/backup/overridePresent"),
                 settings.contains(QStringLiteral("ProxyOverride")));
    app.sync();
}

bool SystemProxy::hasSnapshot()
{
    return QSettings().value(QStringLiteral("proxy/backup/has"), false).toBool();
}

bool SystemProxy::restore(QString *error)
{
    if (error) {
        error->clear();
    }
    QSettings app;
    if (!app.value(QStringLiteral("proxy/backup/has"), false).toBool()) {
        return disable(error);
    }

    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    const int enable = app.value(QStringLiteral("proxy/backup/enable"), 0).toInt();
    const QString server = app.value(QStringLiteral("proxy/backup/server")).toString();
    const QString override = app.value(QStringLiteral("proxy/backup/override")).toString();
    const bool serverPresent =
        app.value(QStringLiteral("proxy/backup/serverPresent"), false).toBool();
    const bool overridePresent =
        app.value(QStringLiteral("proxy/backup/overridePresent"), false).toBool();

    if (enable != 0) {
        settings.setValue(QStringLiteral("ProxyEnable"), enable);
    } else {
        settings.remove(QStringLiteral("ProxyEnable"));
    }
    if (serverPresent && !server.isEmpty()) {
        settings.setValue(QStringLiteral("ProxyServer"), server);
    } else {
        settings.remove(QStringLiteral("ProxyServer"));
    }
    if (overridePresent && !override.isEmpty()) {
        settings.setValue(QStringLiteral("ProxyOverride"), override);
    } else {
        settings.remove(QStringLiteral("ProxyOverride"));
    }
    settings.sync();
    refreshInternetOptions();

    app.remove(QStringLiteral("proxy/backup"));
    app.sync();
    return true;
}

bool SystemProxy::enable(const QString &host, int port, const QString &bypass, QString *error)
{
    if (error) {
        error->clear();
    }
    if (host.isEmpty() || port <= 0) {
        if (error) {
            *error = QStringLiteral("本地代理端口无效");
        }
        return false;
    }
    snapshot();

    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    settings.setValue(QStringLiteral("ProxyEnable"), 1);
    settings.setValue(QStringLiteral("ProxyServer"), QStringLiteral("%1:%2").arg(host).arg(port));
    settings.setValue(QStringLiteral("ProxyOverride"),
                      bypass.isEmpty() ? defaultBypassList() : bypass);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("写入系统代理设置失败");
        }
        return false;
    }
    refreshInternetOptions();
    return true;
}

bool SystemProxy::disable(QString *error)
{
    if (error) {
        error->clear();
    }
    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    settings.setValue(QStringLiteral("ProxyEnable"), 0);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("关闭系统代理失败");
        }
        return false;
    }
    refreshInternetOptions();
    return true;
}

bool SystemProxy::isEnabled()
{
    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    return settings.value(QStringLiteral("ProxyEnable"), 0).toInt() != 0;
}

QString SystemProxy::currentServer()
{
    QSettings settings(internetSettingsKey(), QSettings::NativeFormat);
    return settings.value(QStringLiteral("ProxyServer")).toString();
}

void SystemProxy::notifySystem()
{
    refreshInternetOptions();
}
