#pragma once

#include <QDialog>
#include <QString>
#include <QUrl>

#include <atomic>

class QAudioOutput;
class QCheckBox;
class QLabel;
class QMediaPlayer;
class QProgressBar;
class QPushButton;
class QSlider;
class QTimer;
class QFutureWatcherBase;

/// 本机 AI 分轨窗口：人声 / 伴奏两轨，可试听并导出 WAV / MP3。
class StemDialog : public QDialog
{
    Q_OBJECT

public:
    StemDialog(const QString &title, const QUrl &remoteUrl, QWidget *parent = nullptr);
    StemDialog(const QString &title, const QString &localPath, QWidget *parent = nullptr);
    ~StemDialog() override;

signals:
    /// 分轨结果开始播放，外部可据此暂停网页音乐 / 本机音乐。
    void playbackStarted();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct Result {
        bool ok = false;
        QString error;
        QString vocalsPath;
        QString instPath;
        QString provider;
        QString gpuError;
    };

    void setupUi();
    void beginDownload();
    void onDownloadProgress(qint64 received, qint64 total);
    void onDownloadFinished();
    void beginSeparation(const QString &path);
    void setStage(const QString &text, int percent);
    void onFinished(const Result &result);
    void buildResultUi();
    void togglePlay();
    void updateTransport();
    void applyVolume();
    void exportStems(bool mp3);

    QString m_title;
    QUrl m_remoteUrl;
    QString m_localPath;
    QString m_sourcePath;
    QString m_workDir;

    QLabel *m_stage = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QWidget *m_resultBox = nullptr;
    QPushButton *m_playButton = nullptr;
    QSlider *m_seek = nullptr;
    QLabel *m_time = nullptr;
    QSlider *m_vocalsVolume = nullptr;
    QSlider *m_instVolume = nullptr;
    QCheckBox *m_vocalsMute = nullptr;
    QCheckBox *m_instMute = nullptr;
    QLabel *m_hint = nullptr;

    QMediaPlayer *m_vocalsPlayer = nullptr;
    QAudioOutput *m_vocalsOutput = nullptr;
    QMediaPlayer *m_instPlayer = nullptr;
    QAudioOutput *m_instOutput = nullptr;
    QTimer *m_tick = nullptr;
    QFutureWatcherBase *m_watcher = nullptr;

    QString m_vocalsPath;
    QString m_instPath;
    bool m_playing = false;
    bool m_seeking = false;
    bool m_done = false;
    int m_durationMs = 0;
    std::atomic_bool m_cancelFlag{false};
};
