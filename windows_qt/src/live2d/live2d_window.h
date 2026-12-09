#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "live2d_engine.h"
#include "../pet_window.h"

class QOpenGLContext;
class QOffscreenSurface;
class QOpenGLFramebufferObject;
class QTimer;

/// Live2D 渲染画布。
///
/// 不在窗口里挂 QOpenGLWidget：Windows 上层（WA_TranslucentBackground）窗口是
/// 分层窗口，Qt 不会把 GL 子控件的内容合成进去，表现为「窗口存在但看不见」。
/// 这里改成离屏 FBO 渲染 → 取回 QImage → QPainter 贴到窗口上，
/// 与精灵模式走同一条已验证可用的透明窗口路径。
class Live2DCanvas : public QWidget
{
    Q_OBJECT

public:
    explicit Live2DCanvas(QWidget *parent = nullptr);
    ~Live2DCanvas() override;

    void setModelPath(const QString &path);
    bool isLoaded() const { return m_loaded; }
    QString errorString() const { return m_error; }
    /// 最近一帧（物理像素，带 DPR）。由 Live2DWindow 负责贴到窗口上。
    const QImage &frame() const { return m_frame; }

    /// 渲染定时器是否在跑（存活看门狗用）。
    bool isRendering() const;
    /// 已加载但定时器停了就重新启动；窗口隐藏/切页后恢复用。
    void kick();

    bool playMotion(const QString &group, int index, int priority);
    QStringList motionGroups() const;
    QStringList expressions() const;
    bool setExpression(const QString &name, bool random);
    void setLookAt(float x, float y);
    void setParameter(const QString &id, float value, float weight);
    void setLipSync(float value);
    void resetParameters();
    QJsonObject info() const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    bool ensureGl();
    bool ensureFramebuffer();
    void loadModel();
    void renderFrame();
    void releaseGl();

    Live2DModel m_model;
    QString m_path;
    QString m_error;
    QOpenGLContext *m_context = nullptr;
    QOffscreenSurface *m_surface = nullptr;
    QOpenGLFramebufferObject *m_fbo = nullptr;
    QImage m_frame;
    QTimer *m_timer = nullptr;
    QTimer *m_watchdog = nullptr;
    QElapsedTimer m_clock;
    qint64 m_lastMs = 0;
    bool m_loaded = false;
    bool m_glReady = false;
    bool m_firstFrameLogged = false;
    bool m_frameDumped = false;
    bool m_probed = false;
    /// -1 未知、0 画到 FBO、1 画到默认帧缓冲（FBO 被 SDK 抢绑时的兜底）。
    int m_renderMode = -1;
};

/// Live2D 桌宠窗口：透明置顶窗口 + 离屏渲染的画布。
///
/// 交互（拖动、单击、气泡、声音、移动特效等）全部复用 PetWindow，
/// 这里只负责把画布铺满窗口并提供模型相关的接口。
class Live2DWindow : public PetWindow
{
    Q_OBJECT

public:
    Live2DWindow(const QString &id, const Options &options, const QString &modelJsonPath,
                 QWidget *parent = nullptr);
    ~Live2DWindow() override;

    QJsonObject state() const override;
    void scaleTo(qreal factor, int duration) override;

    Live2DCanvas *canvas() const { return m_canvas; }
    QString modelPath() const { return m_modelPath; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    Live2DCanvas *m_canvas = nullptr;
    QString m_modelPath;
    QSize m_baseSize;
    bool m_paintLogged = false;
};
