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

signals:
    void openUrl(const QString &url);

public slots:
    void notify(const QVariantMap &data);

private:
    QSystemTrayIcon *m_tray = nullptr;
    QString m_lastUrl;
};
