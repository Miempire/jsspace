#pragma once

#include <QHash>
#include <QJsonObject>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QMovie;
class QTimer;
class QMediaPlayer;
class QAudioOutput;
class PetBubble;

/// 网页开放接口创建的桌宠精灵窗口（sprite 模式）。
///
/// 与 CustomWindow 不同，这里不嵌入 CEF，而是直接用 Qt 绘制图片/序列帧，
/// 因此可以真正做到窗口背景透明、逐像素贴图、平滑移动与特效动画。
class PetWindow : public QWidget
{
    Q_OBJECT

public:
    struct Options
    {
        QString image;                     // 单张图片（本地路径）
        QStringList frames;                // 序列帧（本地路径，按顺序播放）
        int fps = 8;
        bool loop = true;
        QPoint position = QPoint(-1, -1);  // 屏幕坐标；无效时放在右下角
        QSize size = QSize(200, 200);
        bool frameless = true;
        bool alwaysOnTop = true;
        bool skipTaskbar = true;
        bool clickThrough = false;
        bool draggable = true;
        QRect hitbox;                      // 可交互区域（窗口内坐标）；空表示整个窗口
    };

    PetWindow(const QString &id, const Options &options, QWidget *parent = nullptr);
    ~PetWindow() override;

    QString id() const { return m_id; }

    /// 当前窗口状态，字段与 CustomWindow::state 保持一致，并附带 mode。
    virtual QJsonObject state() const;
    /// 按网页传入的参数更新位置、大小、置顶、穿透与可见性。
    void applyUpdate(const QJsonObject &patch);

    // ---- 帧动画 ----
    void setFrames(const QStringList &frames, int fps, bool loop);
    void defineAnimation(const QString &name, const QStringList &frames, int fps, bool loop);
    bool playAnimation(const QString &name);

    // ---- 运动与特效 ----
    void moveToPoint(const QPoint &target, int duration, const QString &easing);
    void moveByDelta(int dx, int dy, int duration, const QString &easing);
    void jump(int height, int duration);
    void shake(int intensity, int duration);
    virtual void scaleTo(qreal factor, int duration);
    void fadeTo(qreal opacity, int duration);

    // ---- 互动 ----
    void showBubble(const QString &text, int duration, const QJsonObject &style);
    void setHitbox(const QRect &hitbox);
    void setClickThrough(bool on);
    void setFollowCursor(bool enabled, int offsetX, int offsetY);
    void patrol(int left, int right, int speed);
    void stopMotion();

    // ---- 声音 ----
    void playSound(const QString &path, qreal volume, bool loop);
    void stopSound();

signals:
    void closed(const QString &id);
    /// type: click / dblclick / contextmenu / dragstart / dragmove / dragend / enter / leave
    void petEvent(const QString &id, const QString &type, const QJsonObject &data);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    bool hitTest(const QPoint &point) const;
    /// 把目标位置夹到可见桌面内：网页常按物理像素给坐标，
    /// 150% 缩放下会被当成逻辑像素，窗口直接跑到屏幕外（表现为"看不见"）。
    QPoint clampToScreen(const QPoint &point) const;
    void applyAlwaysOnTop(bool on);
    void applyClickThrough(bool on);
    void startFrameTimer();
    void emitEvent(const QString &type, const QJsonObject &extra = QJsonObject());
    void stopMotionTimers();
    void updateBubblePosition();

    QString m_id;
    QSize m_baseSize = QSize(200, 200);
    QVector<QPixmap> m_frames;
    QHash<QString, QJsonObject> m_animations;
    QMovie *m_movie = nullptr;
    QTimer *m_frameTimer = nullptr;
    int m_frameIndex = 0;
    int m_fps = 8;
    bool m_loop = true;
    qreal m_scale = 1.0;
    QRect m_hitbox;
    bool m_draggable = true;
    bool m_dragActive = false;
    bool m_dragMoved = false;
    QPoint m_dragOrigin;
    QPoint m_dragStart;
    qint64 m_lastDragEventMs = 0;

    QTimer *m_followTimer = nullptr;
    QPoint m_followOffset;
    QTimer *m_patrolTimer = nullptr;
    int m_patrolLeft = 0;
    int m_patrolRight = 0;
    int m_patrolSpeed = 60;
    qreal m_patrolDirection = 1.0;

    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;

    PetBubble *m_bubble = nullptr;
    QTimer *m_bubbleTimer = nullptr;

    bool m_clickThrough = false;
    bool m_alwaysOnTop = true;
};
