#pragma once

#include <QDialog>
#include <QStringList>

class QAudioOutput;
class QLabel;
class QListWidget;
class QMediaPlayer;
class QPushButton;
class QSlider;
class QTimer;

/// 本地音乐窗口：扫描 / 添加本机音频，播放并可直接后台分轨试听。
class LocalMusicDialog : public QDialog
{
    Q_OBJECT

public:
    explicit LocalMusicDialog(QWidget *parent = nullptr);
    ~LocalMusicDialog() override;

signals:
    /// 开始播放本机音频，外部可据此暂停网页音乐，避免两路声音重叠。
    void playbackStarted();

private:
    void setupUi();
    void loadLibrary();
    void saveLibrary();
    void scanMusicFolder();
    void addFiles();
    void removeSelected();
    void playPath(const QString &path);
    void togglePlay();
    void nextTrack();
    void updateTransport();
    void openStem();
    void refreshHint();
    QString selectedPath() const;

    QListWidget *m_list = nullptr;
    QLabel *m_hint = nullptr;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_stemButton = nullptr;
    QSlider *m_seek = nullptr;
    QLabel *m_time = nullptr;
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_output = nullptr;
    QTimer *m_tick = nullptr;

    QStringList m_tracks;
    QString m_current;
    bool m_seeking = false;
};
