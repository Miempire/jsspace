#pragma once

#include <QMap>
#include <QSize>
#include <QString>
#include <QStringList>

class Live2DModelImpl;

/// 写一行 Live2D 排查日志（数据目录下的 live2d.log）。
/// 引擎里的崩溃多为访问冲突、没有异常可捕获，日志用来定位阶段。
void live2dTraceLog(const QString &message);

/// 创建窗口前粗检模型包：moc3 与所有纹理是否齐全。
/// 返回空字符串表示通过，否则是给用户看的原因。
QString live2dValidatePackage(const QString &modelJsonPath);

/// Live2D Cubism 模型的加载、更新与绘制封装。
///
/// 只负责模型本身，不涉及窗口与 Qt 交互；所有 OpenGL 调用都要求调用方
/// 已经 makeCurrent（见 Live2DCanvas）。
class Live2DModel
{
public:
    Live2DModel();
    ~Live2DModel();

    Live2DModel(const Live2DModel &) = delete;
    Live2DModel &operator=(const Live2DModel &) = delete;

    /// 加载 model3.json（含 moc3、纹理、动作、表情、物理、姿势）。
    /// 必须在 OpenGL 上下文已就绪后调用。
    bool load(const QString &modelJsonPath, int width, int height, QString *error);
    /// 释放模型相关资源，同样要求上下文已就绪。
    void release();

    bool isLoaded() const;
    void resize(int width, int height);
    QSize canvasSize() const;
    /// 诊断用：可绘制网格数（-1 表示模型未加载）。
    int drawableCount() const;
    int textureCount() const;
    /// 模型文件名（不含路径）。
    QString modelName() const;

    /// 推进一帧动画并更新模型参数，deltaTimeSeconds 单位为秒。
    void update(float deltaTimeSeconds);
    /// 使用当前矩阵绘制模型。
    void draw();

    // ---- 动作与表情 ----
    /// 播放动作；index 小于 0 表示随机。priority：0 无 / 1 待机 / 2 普通 / 3 强制。
    bool playMotion(const QString &group, int index, int priority);
    /// 形如 "Idle:2" 的动作组列表。
    QStringList motionGroups() const;
    QStringList expressions() const;
    bool setExpression(const QString &name);
    void setRandomExpression();

    // ---- 视线、参数与口型 ----
    void setLookAt(float x, float y);
    void setParameter(const QString &id, float value, float weight);
    float parameter(const QString &id) const;
    void resetParameters();
    /// 口型开合值（0-1），小于 0 表示恢复由动作控制。
    void setLipSync(float value);

private:
    Live2DModelImpl *m_impl = nullptr;
};
