#pragma once

#include <QDialog>
#include <QString>
#include <QUrl>

class QLabel;
class QPushButton;
class QSlider;
class QTimer;
class MdkVideoWidget;

#ifndef JSSPACE_HAS_MDK
class QAudioOutput;
class QMediaPlayer;
class QVideoWidget;
#endif

/// 原生视频播放窗口：WebEngine 缺少部分编解码能力时接管网页视频。
/// 优先使用 mdk-sdk 解码渲染，未启用时退回 Qt Multimedia。
class VideoPlayerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit VideoPlayerDialog(QWidget *parent = nullptr);
    ~VideoPlayerDialog() override;

    void play(const QUrl &url, const QString &title,
              const QString &artist = QString());
    void stopPlayback();
    /// 供系统媒体键切换播放/暂停。
    void togglePlayback();

signals:
    void playFailed();
    void mediaStateChanged(const QString &title, const QString &artist, bool playing,
                           bool active);

private:
    static QUrl directFileUrl(const QUrl &url);

    void updatePlayButton();

    QLabel *m_title = nullptr;
    QLabel *m_time = nullptr;
    QPushButton *m_playButton = nullptr;
    QSlider *m_seek = nullptr;
    QSlider *m_volume = nullptr;
    QUrl m_url;
    QString m_mediaTitle;
    QString m_mediaArtist;
    bool m_seeking = false;
    bool m_fallbackTried = false;

#ifdef JSSPACE_HAS_MDK
    MdkVideoWidget *m_video = nullptr;
    QTimer *m_tick = nullptr;
    QTimer *m_watchdog = nullptr;
    int m_watchdogSeconds = 0;
    bool m_started = false;
    bool m_finished = false;
#else
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
    QVideoWidget *m_video = nullptr;
#endif
};
