#include "video_player.h"

#include "mdk_video_widget.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#ifndef JSSPACE_HAS_MDK
#include <QAudioOutput>
#include <QMediaPlayer>
#include <QVideoWidget>
#endif

namespace {
QString formatTime(qint64 milliseconds)
{
    if (milliseconds <= 0) {
        return QStringLiteral("0:00");
    }
    const qint64 total = milliseconds / 1000;
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}
} // namespace

VideoPlayerDialog::VideoPlayerDialog(QWidget *parent)
    : QDialog(parent, Qt::Window)
{
    setWindowTitle(QStringLiteral("视频播放"));
    setMinimumSize(720, 460);
    resize(1000, 620);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

#ifdef JSSPACE_HAS_MDK
    m_video = new MdkVideoWidget(this);
    m_video->setMinimumHeight(360);
#else
    m_video = new QVideoWidget(this);
    m_video->setMinimumHeight(360);
    m_video->setStyleSheet(QStringLiteral("background:#000"));
#endif
    outer->addWidget(m_video, 1);

    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("videoBar"));
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(16, 10, 16, 10);
    row->setSpacing(10);

    m_title = new QLabel(bar);
    m_title->setObjectName(QStringLiteral("videoTitle"));
    m_title->setMinimumWidth(120);
    row->addWidget(m_title);

    m_playButton = new QPushButton(QStringLiteral("▶"), bar);
    m_playButton->setObjectName(QStringLiteral("videoPlay"));
    m_playButton->setFixedSize(34, 34);
    m_playButton->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_playButton);

    m_seek = new QSlider(Qt::Horizontal, bar);
    m_seek->setObjectName(QStringLiteral("videoSeek"));
    m_seek->setRange(0, 0);
    m_seek->setFixedHeight(20);
    m_seek->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_seek, 1);

    m_time = new QLabel(QStringLiteral("0:00 / 0:00"), bar);
    m_time->setObjectName(QStringLiteral("videoTime"));
    m_time->setMinimumWidth(96);
    m_time->setAlignment(Qt::AlignCenter);
    row->addWidget(m_time);

    auto *volumeLabel = new QLabel(QStringLiteral("音量"), bar);
    volumeLabel->setObjectName(QStringLiteral("videoMuted"));
    row->addWidget(volumeLabel);

    m_volume = new QSlider(Qt::Horizontal, bar);
    m_volume->setObjectName(QStringLiteral("videoVolume"));
    m_volume->setRange(0, 100);
    m_volume->setValue(80);
    m_volume->setFixedWidth(84);
    m_volume->setFixedHeight(20);
    m_volume->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_volume);

    auto *fullButton = new QPushButton(QStringLiteral("全屏"), bar);
    fullButton->setObjectName(QStringLiteral("videoGhost"));
    fullButton->setCursor(Qt::PointingHandCursor);

    auto *closeButton = new QPushButton(QStringLiteral("关闭"), bar);
    closeButton->setObjectName(QStringLiteral("videoGhost"));
    closeButton->setCursor(Qt::PointingHandCursor);

    row->addWidget(fullButton);
    row->addWidget(closeButton);
    outer->addWidget(bar);

    setStyleSheet(QStringLiteral(
        "QDialog{background:#0b1220}"
        "#videoBar{background:#0f1d31;border-top:1px solid rgba(148,163,184,.18)}"
        "#videoTitle{color:#e2e8f0;font-size:13px;font-weight:600}"
        "#videoTime{color:#94a3b8;font-size:11px}"
        "#videoMuted{color:#64748b;font-size:11px}"
        "#videoPlay{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 #2dd4bf,stop:1 #0ea5e9);color:#04211f;border:none;border-radius:17px;"
        "font-size:13px;font-weight:700}"
        "#videoGhost{background:#17263c;border:1px solid rgba(148,163,184,.24);"
        "color:#cbd5e1;font-size:12px;border-radius:8px;padding:6px 12px}"
        "#videoGhost:hover{background:#1e3350;border-color:#38bdf8}"
        "#videoSeek::groove:horizontal{height:4px;background:rgba(148,163,184,.24);"
        "border-radius:2px}"
        "#videoSeek::sub-page:horizontal{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #38bdf8);border-radius:2px}"
        "#videoSeek::add-page:horizontal{background:transparent}"
        "#videoSeek::handle:horizontal{width:12px;height:12px;margin:-4px 0;"
        "border-radius:6px;background:#2dd4bf}"
        "#videoVolume::groove:horizontal{height:4px;background:rgba(148,163,184,.24);"
        "border-radius:2px}"
        "#videoVolume::sub-page:horizontal{background:#2dd4bf;border-radius:2px}"
        "#videoVolume::add-page:horizontal{background:transparent}"
        "#videoVolume::handle:horizontal{width:10px;height:10px;margin:-3px 0;"
        "border-radius:5px;background:#94a3b8}"));

    connect(m_playButton, &QPushButton::clicked, this, &VideoPlayerDialog::togglePlayback);
    connect(fullButton, &QPushButton::clicked, this, [this]() {
        if (isFullScreen()) {
            showNormal();
        } else {
            showFullScreen();
        }
    });
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(m_seek, &QSlider::sliderPressed, this, [this]() {
        m_seeking = true;
    });
    connect(m_seek, &QSlider::sliderReleased, this, [this]() {
        m_seeking = false;
#ifdef JSSPACE_HAS_MDK
        if (m_video) {
            m_video->seek(m_seek->value());
        }
#else
        m_player->setPosition(m_seek->value());
#endif
    });
    connect(m_seek, &QSlider::sliderMoved, this, [this](int value) {
#ifdef JSSPACE_HAS_MDK
        const qint64 total = m_video ? m_video->duration() : 0;
#else
        const qint64 total = m_player->duration();
#endif
        m_time->setText(formatTime(value) + QStringLiteral(" / ") + formatTime(total));
    });
    connect(m_volume, &QSlider::valueChanged, this, [this](int value) {
#ifdef JSSPACE_HAS_MDK
        if (m_video) {
            m_video->setVolume(value / 100.0f);
        }
#else
        m_audio->setVolume(value / 100.0);
#endif
    });

#ifdef JSSPACE_HAS_MDK
    m_tick = new QTimer(this);
    m_tick->setInterval(200);
    connect(m_tick, &QTimer::timeout, this, [this]() {
        if (!m_video) {
            return;
        }
        const qint64 duration = m_video->duration();
        const qint64 position = m_video->position();
        if (duration > 0) {
            m_seek->setRange(0, static_cast<int>(duration));
        }
        if (!m_seeking) {
            m_seek->setValue(static_cast<int>(position));
        }
        m_time->setText(formatTime(position) + QStringLiteral(" / ") + formatTime(duration));
        updatePlayButton();
        // 播放到结尾：保留最后一帧，通知系统媒体面板停止。
        if (!m_finished && duration > 0 && position >= duration - 400
            && !m_video->isPlaying()) {
            m_finished = true;
            emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, true);
        }
    });
    m_tick->start();

    // 加载超时兜底：长时间没有时长/进度说明 HLS 或编码不被支持，先试原始文件，再退回网页播放。
    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, [this]() {
        if (!m_video) {
            m_watchdog->stop();
            return;
        }
        if (m_video->duration() > 0 || m_video->position() > 0) {
            m_watchdog->stop();
            return;
        }
        if (++m_watchdogSeconds < 15) {
            return;
        }
        m_watchdog->stop();
        if (!m_fallbackTried) {
            const QUrl fallback = directFileUrl(m_url);
            if (fallback.isValid() && fallback != m_url) {
                m_fallbackTried = true;
                m_url = fallback;
                m_video->open(fallback);
                m_video->play();
                m_watchdogSeconds = 0;
                m_watchdog->start();
                return;
            }
        }
        emit playFailed();
        hide();
        m_video->stop();
        emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, false);
    });

    connect(this, &QDialog::finished, this, [this](int) {
        if (m_watchdog) {
            m_watchdog->stop();
        }
        if (m_video) {
            m_video->stop();
        }
        m_started = false;
        emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, false);
    });
#else
    m_audio = new QAudioOutput(this);
    m_audio->setVolume(0.8);
    m_player = new QMediaPlayer(this);
    m_player->setAudioOutput(m_audio);
    m_player->setVideoOutput(m_video);

    connect(m_player, &QMediaPlayer::durationChanged, this, [this](qint64 duration) {
        m_seek->setRange(0, static_cast<int>(qMax<qint64>(0, duration)));
    });
    connect(m_player, &QMediaPlayer::positionChanged, this, [this](qint64 position) {
        if (!m_seeking) {
            m_seek->setValue(static_cast<int>(position));
        }
        m_time->setText(formatTime(position) + QStringLiteral(" / ")
                        + formatTime(m_player->duration()));
    });
    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                m_playButton->setText(state == QMediaPlayer::PlayingState
                                          ? QStringLiteral("⏸")
                                          : QStringLiteral("▶"));
                emit mediaStateChanged(m_mediaTitle, m_mediaArtist,
                                       state == QMediaPlayer::PlayingState, true);
            });
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error error, const QString &message) {
                Q_UNUSED(message);
                if (error == QMediaPlayer::NoError) {
                    return;
                }
                // HLS 播放失败时退回原始文件，多一层编解码兼容。
                if (!m_fallbackTried) {
                    const QUrl fallback = directFileUrl(m_url);
                    if (fallback.isValid() && fallback != m_url) {
                        m_fallbackTried = true;
                        m_url = fallback;
                        m_player->setSource(fallback);
                        m_player->play();
                        return;
                    }
                }
                emit playFailed();
                hide();
                m_player->stop();
                // stop() 会再触发一次播放状态变更，这里最后统一标记为结束。
                emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, false);
            });
    connect(this, &QDialog::finished, this, [this](int) {
        m_player->stop();
        emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, false);
    });
#endif
}

VideoPlayerDialog::~VideoPlayerDialog() = default;

void VideoPlayerDialog::play(const QUrl &url, const QString &title,
                             const QString &artist)
{
    if (!url.isValid()) {
        return;
    }
    const QString shown = title.isEmpty() ? QStringLiteral("视频播放") : title;
    setWindowTitle(shown);
    m_title->setText(shown);
    m_mediaTitle = shown;
    m_mediaArtist = artist;

#ifdef JSSPACE_HAS_MDK
    if (m_url == url && m_started && m_video && m_video->isPlaying()) {
        show();
        raise();
        activateWindow();
        return;
    }
    m_url = url;
    m_fallbackTried = false;
    m_finished = false;
    m_seek->setRange(0, 0);
    m_time->setText(QStringLiteral("0:00 / 0:00"));
    m_video->open(url);
    m_video->play();
    m_started = true;
    m_watchdogSeconds = 0;
    if (m_watchdog) {
        m_watchdog->start();
    }
    show();
    raise();
    activateWindow();
    updatePlayButton();
    emit mediaStateChanged(m_mediaTitle, m_mediaArtist, true, true);
#else
    if (m_url == url && m_player->source() == url
        && m_player->playbackState() != QMediaPlayer::StoppedState) {
        show();
        raise();
        activateWindow();
        return;
    }

    m_url = url;
    m_fallbackTried = false;
    m_seek->setRange(0, 0);
    m_player->setSource(url);
    m_player->play();
    show();
    raise();
    activateWindow();
    emit mediaStateChanged(m_mediaTitle, m_mediaArtist, true, true);
#endif
}

void VideoPlayerDialog::stopPlayback()
{
#ifdef JSSPACE_HAS_MDK
    if (m_watchdog) {
        m_watchdog->stop();
    }
    if (m_video) {
        m_video->stop();
    }
    m_started = false;
    updatePlayButton();
#else
    m_player->stop();
#endif
    emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, false);
}

void VideoPlayerDialog::togglePlayback()
{
#ifdef JSSPACE_HAS_MDK
    if (!m_video) {
        return;
    }
    if (m_video->isPlaying()) {
        m_video->pause();
        emit mediaStateChanged(m_mediaTitle, m_mediaArtist, false, true);
    } else if (m_url.isValid()) {
        const qint64 duration = m_video->duration();
        // 播放结束后再点播放，从头开始。
        if (duration > 0 && m_video->position() >= duration - 400) {
            m_video->seek(0);
        }
        m_video->play();
        m_finished = false;
        emit mediaStateChanged(m_mediaTitle, m_mediaArtist, true, true);
    }
    updatePlayButton();
#else
    if (m_player->playbackState() == QMediaPlayer::PlayingState) {
        m_player->pause();
    } else if (m_player->source().isValid()) {
        m_player->play();
    }
#endif
}

void VideoPlayerDialog::updatePlayButton()
{
#ifdef JSSPACE_HAS_MDK
    const bool playing = m_video && m_video->isPlaying();
#else
    const bool playing = m_player && m_player->playbackState() == QMediaPlayer::PlayingState;
#endif
    if (m_playButton) {
        m_playButton->setText(playing ? QStringLiteral("⏸") : QStringLiteral("▶"));
    }
}

QUrl VideoPlayerDialog::directFileUrl(const QUrl &url)
{
    static const QRegularExpression pattern(QStringLiteral("/media/hls/([^/]+)/"));
    const QRegularExpressionMatch match = pattern.match(url.path());
    if (!match.hasMatch()) {
        return {};
    }
    QUrl result = url;
    result.setPath(QStringLiteral("/media/file/") + match.captured(1));
    return result;
}
