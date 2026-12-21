#pragma once

#include <QRegularExpression>
#include <QUrl>

/// 小程序宿主路由策略；资源子框架由服务端 sandbox + CSP 约束。
inline bool miniAppNavigationAllowed(const QUrl &origin, const QUrl &target)
{
    if (!origin.isValid() || !target.isValid() || !target.userInfo().isEmpty()) {
        return false;
    }
    const QString scheme = target.scheme().toLower();
    if ((scheme != QStringLiteral("https") && scheme != QStringLiteral("http"))
        || scheme != origin.scheme().toLower()
        || target.host().compare(origin.host(), Qt::CaseInsensitive) != 0
        || target.port(scheme == QStringLiteral("https") ? 443 : 80)
               != origin.port(origin.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 ? 443 : 80)) {
        return false;
    }
    static const QRegularExpression path(
        QStringLiteral("^/MiniApps(?:/Run/[A-Za-z0-9_-]+)?/?$"));
    return path.match(target.path()).hasMatch();
}
