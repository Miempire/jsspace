#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QLineEdit;

/// 托盘菜单「设置」打开的客户端设置窗口。
///
/// 目前包含：
///  - 网页通知开关；
///  - 下载目录；
///  - 网页私有开放接口总开关（系统信息、桌面窗口、桌宠等，默认开启）。
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    bool notificationsEnabled() const;
    bool bridgeEnabled() const;
    QString downloadDirectory() const;

private:
    void chooseDownloadDirectory();
    void openDownloadDirectory();

    QCheckBox *m_notifications = nullptr;
    QCheckBox *m_bridge = nullptr;
    QLineEdit *m_downloadDir = nullptr;
};
