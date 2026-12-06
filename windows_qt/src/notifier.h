#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class QSystemTrayIcon;

/// 网页通知桥接：网页经 cefQuery 发来 notify 消息后弹出系统通知。
class Notifier : public QObject
{
    Q_OBJECT

public:
    explicit Notifier(QSystemTrayIcon *tray, QObject *parent = nullptr);

    /// 免打扰开关：静音后仍记录最近通知地址，但不弹出系统提示。
    void setMuted(bool muted) { m_muted = muted; }

signals:
    void openUrl(const QString &url);

public slots:
    void notify(const QVariantMap &data);

private:
    QSystemTrayIcon *m_tray = nullptr;
    QString m_lastUrl;
    bool m_muted = false;
};
