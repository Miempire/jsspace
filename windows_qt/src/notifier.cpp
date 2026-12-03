#include "notifier.h"

#include <QSystemTrayIcon>

Notifier::Notifier(QSystemTrayIcon *tray, QObject *parent)
    : QObject(parent)
    , m_tray(tray)
{
    if (m_tray) {
        connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this]() {
            if (!m_lastUrl.isEmpty()) {
                const QString url = m_lastUrl;
                m_lastUrl.clear();
                emit openUrl(url);
            }
        });
    }
}

void Notifier::notify(const QVariantMap &data)
{
    if (!m_tray) {
        return;
    }

    const QString title =
        data.value(QStringLiteral("title"), QStringLiteral("静水空间")).toString();
    const QString body = data.value(QStringLiteral("body")).toString();
    m_lastUrl = data.value(QStringLiteral("url")).toString();

    // 免打扰时保留地址（托盘菜单仍可查看），但不打断用户。
    if (m_muted) {
        return;
    }

    m_tray->showMessage(title, body, QSystemTrayIcon::Information, 6000);
}
