#pragma once

#include <QDialog>
#include <QUrl>

class QAudioOutput;
class QLabel;
class QMediaPlayer;
class QPushButton;
class QSlider;
class QVideoWidget;

/// 原生视频播放窗口：WebEngine 缺少部分编解码能力时接管网页视频。
class VideoPlayerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit VideoPlayerDialog(QWidget *parent = nullptr);
    ~VideoPlayerDialog() override;

    void play(const QUrl &url, const QString &title);
    void stopPlayback();

signals:
    void playFailed();

private:
    static QUrl directFileUrl(const QUrl &url);

    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
    QVideoWidget *m_video = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_time = nullptr;
    QPushButton *m_playButton = nullptr;
    QSlider *m_seek = nullptr;
    QSlider *m_volume = nullptr;
    QUrl m_url;
    bool m_seeking = false;
    bool m_fallbackTried = false;
};
