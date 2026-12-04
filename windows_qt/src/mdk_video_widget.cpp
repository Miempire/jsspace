#include "mdk_video_widget.h"

#ifdef JSSPACE_HAS_MDK

#include "mdk/Player.h"

#include <QTimer>

#include <cstdint>

struct MdkVideoWidget::Impl
{
    std::shared_ptr<mdk::Player> player;
    QTimer *ticker = nullptr;
    QUrl url;
    bool muted = false;
    float volume = 0.8f;
};

MdkVideoWidget::MdkVideoWidget(QWidget *parent)
    : QOpenGLWidget(parent)
    , d(new Impl)
{
    d->player = std::make_shared<mdk::Player>();
    d->player->setVolume(d->volume);
    d->player->setMute(d->muted);
    // 用固定节拍重绘，paintGL 里让 MDK 把最新一帧画到当前 FBO；
    // 不依赖 MDK 的回调签名，兼容不同版本的 SDK。
    d->ticker = new QTimer(this);
    d->ticker->setInterval(16);
    connect(d->ticker, &QTimer::timeout, this, [this]() { update(); });
}

MdkVideoWidget::~MdkVideoWidget()
{
    if (d->ticker) {
        d->ticker->stop();
    }
    if (!d->player) {
        return;
    }
    makeCurrent();
    d->player->setState(mdk::State::Stopped);
    d->player->setVideoSurfaceSize(-1, -1);
    doneCurrent();
    d->player.reset();
}

void MdkVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
}

void MdkVideoWidget::resizeGL(int width, int height)
{
    if (!d->player) {
        return;
    }
    const qreal dpr = devicePixelRatioF();
    d->player->setVideoSurfaceSize(int(width * dpr), int(height * dpr));
}

void MdkVideoWidget::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);
    if (d->player) {
        d->player->renderVideo();
    }
}

void MdkVideoWidget::open(const QUrl &url)
{
    d->url = url;
    if (d->player) {
        d->player->setMedia(url.toString().toUtf8().constData());
    }
}

void MdkVideoWidget::play()
{
    if (d->player) {
        d->player->setState(mdk::State::Playing);
    }
    if (d->ticker) {
        d->ticker->start();
    }
}

void MdkVideoWidget::pause()
{
    if (d->player) {
        d->player->setState(mdk::State::Paused);
    }
    if (d->ticker) {
        d->ticker->stop();
    }
    update();
}

void MdkVideoWidget::stop()
{
    if (d->player) {
        d->player->setState(mdk::State::Stopped);
    }
    if (d->ticker) {
        d->ticker->stop();
    }
    update();
}

void MdkVideoWidget::seek(qint64 ms)
{
    if (d->player) {
        d->player->seek(ms);
    }
    update();
}

void MdkVideoWidget::setVolume(float volume)
{
    d->volume = volume;
    if (d->player) {
        d->player->setVolume(volume);
    }
}

void MdkVideoWidget::setMute(bool mute)
{
    d->muted = mute;
    if (d->player) {
        d->player->setMute(mute);
    }
}

bool MdkVideoWidget::isPlaying() const
{
    return d->player && d->player->state() == mdk::State::Playing;
}

qint64 MdkVideoWidget::position() const
{
    return d->player ? static_cast<qint64>(d->player->position()) : 0;
}

qint64 MdkVideoWidget::duration() const
{
    return d->player ? static_cast<qint64>(d->player->mediaInfo().duration) : 0;
}

#else // !JSSPACE_HAS_MDK

struct MdkVideoWidget::Impl
{
};

MdkVideoWidget::MdkVideoWidget(QWidget *parent)
    : QOpenGLWidget(parent)
    , d(new Impl)
{
}

MdkVideoWidget::~MdkVideoWidget() = default;

void MdkVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
}

void MdkVideoWidget::resizeGL(int width, int height)
{
    Q_UNUSED(width);
    Q_UNUSED(height);
}

void MdkVideoWidget::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);
}

void MdkVideoWidget::open(const QUrl &url) { Q_UNUSED(url); }
void MdkVideoWidget::play() {}
void MdkVideoWidget::pause() {}
void MdkVideoWidget::stop() {}
void MdkVideoWidget::seek(qint64 ms) { Q_UNUSED(ms); }
void MdkVideoWidget::setVolume(float volume) { Q_UNUSED(volume); }
void MdkVideoWidget::setMute(bool mute) { Q_UNUSED(mute); }
bool MdkVideoWidget::isPlaying() const { return false; }
qint64 MdkVideoWidget::position() const { return 0; }
qint64 MdkVideoWidget::duration() const { return 0; }

#endif // JSSPACE_HAS_MDK
