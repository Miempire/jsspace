#pragma once

#include <QObject>
#include <QString>

#include <memory>

/// 将当前播放的音频/视频同步到 Windows 系统媒体控制（SMTC）。
/// 音量浮层、媒体键提示等界面因此能显示歌曲名、作者与播放状态。
class MediaSession : public QObject
{
    Q_OBJECT

public:
    explicit MediaSession(QObject *parent = nullptr);
    ~MediaSession() override;

    /// 绑定原生窗口句柄；SMTC 必须先关联一个窗口才能创建。
    void initialize(void *nativeHandle);

    /// 同步播放状态；active 为 false 时收起系统媒体卡片。
    void update(const QString &title, const QString &artist, bool playing,
                bool active, bool video = false);

signals:
    void toggleRequested();
    void nextRequested();
    void previousRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
