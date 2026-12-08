#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QOpenGLWidget>
#include <QString>
#include <QStringList>

#include "live2d_engine.h"
#include "../pet_window.h"

class QTimer;

/// Live2D 渲染画布。透明背景，按 60fps 推进模型动画。
class Live2DCanvas : public QOpenGLWidget
{
    Q_OBJECT

public:
    explicit Live2DCanvas(QWidget *parent = nullptr);
    ~Live2DCanvas() override;

    void setModelPath(const QString &path);
    bool isLoaded() const { return m_loaded; }
    QString errorString() const { return m_error; }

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
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int width, int height) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void loadModel();

    Live2DModel m_model;
    QString m_path;
    QString m_error;
    QTimer *m_timer = nullptr;
    QElapsedTimer m_clock;
    qint64 m_lastMs = 0;
    bool m_loaded = false;
    bool m_contextLost = false;
    bool m_paintLogged = false;
};

/// Live2D 桌宠窗口：透明置顶窗口 + OpenGL 画布。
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
};
