#pragma once

#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QString>
#include <QUrl>

#include <memory>

namespace mdk {
class Player;
}

/// 基于 mdk-sdk 的视频画面控件：解码、音视频同步和 GPU 渲染都交给 MDK，
/// Qt 只负责提供 OpenGL 上下文。未启用 MDK 时退化为空控件。
class MdkVideoWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT

public:
    explicit MdkVideoWidget(QWidget *parent = nullptr);
    ~MdkVideoWidget() override;

    void open(const QUrl &url);
    void play();
    void pause();
    void stop();
    void seek(qint64 ms);
    void setVolume(float volume);
    void setMute(bool mute);
    bool isPlaying() const;
    qint64 position() const;
    qint64 duration() const;

protected:
    void initializeGL() override;
    void resizeGL(int width, int height) override;
    void paintGL() override;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
