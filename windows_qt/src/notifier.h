#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class QSystemTrayIcon;

/// 网页通知桥接：通过 QWebChannel 暴露 `notify` 方法。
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

/// 网页视频桥接：通过 QWebChannel 暴露 `play` 方法。
class PlayerBridge : public QObject
{
    Q_OBJECT

public:
    explicit PlayerBridge(QObject *parent = nullptr) : QObject(parent) {}

signals:
    void playRequested(const QString &payload);

public slots:
    void play(const QString &payload) { emit playRequested(payload); }
};
