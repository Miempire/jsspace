#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QLineEdit;
class QRadioButton;

/// 托盘菜单「设置」打开的客户端设置窗口。
///
/// 目前包含：
///  - 网页通知开关；
///  - 视频播放引擎（CEF 网页内播放 / MDK 原生播放）；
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
    /// 返回 "cef"（默认，网页内播放）或 "mdk"（原生播放器）。
    QString videoEngine() const;
    /// 音频分轨是否使用显卡加速。
    bool stemGpu() const;

private:
    void chooseDownloadDirectory();
    void openDownloadDirectory();

    QCheckBox *m_notifications = nullptr;
    QCheckBox *m_bridge = nullptr;
    QLineEdit *m_downloadDir = nullptr;
    QRadioButton *m_videoCef = nullptr;
    QRadioButton *m_videoMdk = nullptr;
    QCheckBox *m_stemGpu = nullptr;
};
