#include "pet_window.h"

#include <QAbstractAnimation>
#include <QAudioOutput>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonValue>
#include <QLabel>
#include <QMediaPlayer>
#include <QMouseEvent>
#include <QMovie>
#include <QMoveEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScreen>
#include <QTimer>
#include <QUrl>
#include <QVariantAnimation>

#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

/// 把网页传入的缓动名称转换成 Qt 的曲线，默认使用平滑的缓入缓出。
QEasingCurve easingFor(const QString &name)
{
    const QString key = name.toLower();
    if (key == QStringLiteral("linear")) {
        return QEasingCurve(QEasingCurve::Linear);
    }
    if (key == QStringLiteral("easein") || key == QStringLiteral("in")) {
        return QEasingCurve(QEasingCurve::InCubic);
    }
    if (key == QStringLiteral("easeout") || key == QStringLiteral("out")) {
        return QEasingCurve(QEasingCurve::OutCubic);
    }
    if (key == QStringLiteral("bounce")) {
        return QEasingCurve(QEasingCurve::OutBounce);
    }
    return QEasingCurve(QEasingCurve::InOutCubic);
}

} // namespace

/// 桌宠气泡：独立置顶小窗口，不抢焦点、不接收鼠标。
class PetBubble : public QWidget
{
public:
    explicit PetBubble()
        : QWidget(nullptr)
    {
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                       | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);

        m_label = new QLabel(this);
        m_label->setTextFormat(Qt::PlainText);
        m_label->setAlignment(Qt::AlignCenter);
        m_label->setWordWrap(true);
    }

    void setText(const QString &text, const QJsonObject &style)
    {
        QString background = QStringLiteral("rgba(20,28,45,235)");
        QString color = QStringLiteral("#eaf3ff");
        int fontSize = 13;
        int radius = 12;
        if (style.contains(QStringLiteral("background"))) {
            background = style.value(QStringLiteral("background")).toString(background);
        }
        if (style.contains(QStringLiteral("color"))) {
            color = style.value(QStringLiteral("color")).toString(color);
        }
        if (style.contains(QStringLiteral("fontSize"))) {
            fontSize = style.value(QStringLiteral("fontSize")).toInt(fontSize);
        }
        if (style.contains(QStringLiteral("radius"))) {
            radius = style.value(QStringLiteral("radius")).toInt(radius);
        }
        const QString css =
            QStringLiteral("background:%1;color:%2;border-radius:%3px;"
                           "padding:10px 14px;font-size:%4px;")
                .arg(background)
                .arg(color)
                .arg(qBound(0, radius, 40))
                .arg(qBound(8, fontSize, 48));
        m_label->setStyleSheet(css);
        m_label->setText(text);

        const QFontMetrics metrics(m_label->font());
        const int maxWidth = 280;
        const int textWidth = metrics.horizontalAdvance(text);
        if (textWidth > maxWidth - 28) {
            m_label->setFixedWidth(maxWidth);
        } else {
            m_label->setFixedWidth(qMax(48, textWidth + 30));
        }
        m_label->adjustSize();
        resize(m_label->size());
        m_label->move(0, 0);
    }

private:
    QLabel *m_label = nullptr;
};

PetWindow::PetWindow(const QString &id, const Options &options, QWidget *parent)
    : QWidget(parent)
    , m_id(id)
    , m_baseSize(options.size)
    , m_fps(qBound(1, options.fps, 60))
    , m_loop(options.loop)
    , m_draggable(options.draggable)
    , m_clickThrough(options.clickThrough)
    , m_alwaysOnTop(options.alwaysOnTop)
{
    Qt::WindowFlags flags = options.skipTaskbar ? Qt::Tool : Qt::Window;
    if (options.frameless) {
        flags |= Qt::FramelessWindowHint;
    }
    if (options.alwaysOnTop) {
        flags |= Qt::WindowStaysOnTopHint;
    }
    // 点击桌宠时不要抢走主窗口/网页的输入焦点。
    flags |= Qt::WindowDoesNotAcceptFocus;
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setObjectName(QStringLiteral("jsspacePetWindow_") + id);
    setMouseTracking(true);

    m_hitbox = options.hitbox;
    if (m_baseSize.width() <= 0 || m_baseSize.height() <= 0) {
        m_baseSize = QSize(200, 200);
    }
    resize(m_baseSize);

    if (options.position.x() >= 0 && options.position.y() >= 0) {
        move(clampToScreen(options.position));
    } else if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect area = screen->availableGeometry();
        move(area.right() - m_baseSize.width() - 40,
             area.bottom() - m_baseSize.height() - 40);
    }

    if (!options.frames.isEmpty()) {
        m_frames.reserve(options.frames.size());
        for (const QString &path : options.frames) {
            const QPixmap pixmap(path);
            if (!pixmap.isNull()) {
                m_frames.append(pixmap);
            }
        }
    } else if (!options.image.isEmpty()) {
        if (QFileInfo(options.image).suffix().compare(QStringLiteral("gif"),
                                                      Qt::CaseInsensitive)
            == 0) {
            m_movie = new QMovie(options.image, QByteArray(), this);
            if (m_movie->isValid()) {
                connect(m_movie, &QMovie::frameChanged, this, [this](int) { update(); });
                m_movie->start();
            } else {
                delete m_movie;
                m_movie = nullptr;
            }
        } 
        if (!m_movie) {
            const QPixmap pixmap(options.image);
            if (!pixmap.isNull()) {
                m_frames.append(pixmap);
            }
        }
    }
    startFrameTimer();

    applyClickThrough(options.clickThrough);
    show();
}

PetWindow::~PetWindow()
{
    delete m_bubble;
    m_bubble = nullptr;
}

QJsonObject PetWindow::state() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), m_id);
    object.insert(QStringLiteral("mode"), QStringLiteral("sprite"));
    object.insert(QStringLiteral("x"), x());
    object.insert(QStringLiteral("y"), y());
    object.insert(QStringLiteral("width"), width());
    object.insert(QStringLiteral("height"), height());
    object.insert(QStringLiteral("visible"), isVisible());
    object.insert(QStringLiteral("alwaysOnTop"), m_alwaysOnTop);
    object.insert(QStringLiteral("clickThrough"), m_clickThrough);
    return object;
}

void PetWindow::applyUpdate(const QJsonObject &patch)
{
    const bool hasX = patch.contains(QStringLiteral("x"));
    const bool hasY = patch.contains(QStringLiteral("y"));
    if (hasX || hasY) {
        const QPoint target(hasX ? patch.value(QStringLiteral("x")).toInt() : x(),
                            hasY ? patch.value(QStringLiteral("y")).toInt() : y());
        move(clampToScreen(target));
    }

    const bool hasWidth = patch.contains(QStringLiteral("width"));
    const bool hasHeight = patch.contains(QStringLiteral("height"));
    if (hasWidth || hasHeight) {
        m_baseSize.setWidth(hasWidth ? patch.value(QStringLiteral("width")).toInt()
                                     : m_baseSize.width());
        m_baseSize.setHeight(hasHeight ? patch.value(QStringLiteral("height")).toInt()
                                       : m_baseSize.height());
        m_baseSize.setWidth(qMax(16, m_baseSize.width()));
        m_baseSize.setHeight(qMax(16, m_baseSize.height()));
        resize(m_baseSize);
    }

    if (patch.contains(QStringLiteral("alwaysOnTop"))) {
        applyAlwaysOnTop(patch.value(QStringLiteral("alwaysOnTop")).toBool());
    }
    if (patch.contains(QStringLiteral("clickThrough"))) {
        applyClickThrough(patch.value(QStringLiteral("clickThrough")).toBool());
    }
    if (patch.contains(QStringLiteral("visible"))) {
        if (patch.value(QStringLiteral("visible")).toBool()) {
            show();
        } else {
            if (m_bubble) {
                m_bubble->hide();
            }
            hide();
        }
    }
}

void PetWindow::setFrames(const QStringList &frames, int fps, bool loop)
{
    m_fps = qBound(1, fps > 0 ? fps : 8, 60);
    m_loop = loop;
    m_frames.clear();
    for (const QString &path : frames) {
        const QPixmap pixmap(path);
        if (!pixmap.isNull()) {
            m_frames.append(pixmap);
        }
    }
    m_frameIndex = 0;
    startFrameTimer();
    update();
}

void PetWindow::defineAnimation(const QString &name, const QStringList &frames, int fps,
                                bool loop)
{
    QJsonObject object;
    QJsonArray list;
    for (const QString &path : frames) {
        list.append(path);
    }
    object.insert(QStringLiteral("frames"), list);
    object.insert(QStringLiteral("fps"), fps > 0 ? fps : m_fps);
    object.insert(QStringLiteral("loop"), loop);
    m_animations.insert(name, object);
}

bool PetWindow::playAnimation(const QString &name)
{
    const auto it = m_animations.constFind(name);
    if (it == m_animations.constEnd()) {
        return false;
    }
    const QJsonObject object = it.value();
    QStringList frames;
    const QJsonArray list = object.value(QStringLiteral("frames")).toArray();
    for (const QJsonValue value : list) {
        frames.append(value.toString());
    }
    setFrames(frames, object.value(QStringLiteral("fps")).toInt(m_fps),
              object.value(QStringLiteral("loop")).toBool(true));
    return true;
}

void PetWindow::moveToPoint(const QPoint &target, int duration, const QString &easing)
{
    if (duration <= 0) {
        move(target);
        return;
    }
    stopMotion();
    auto *anim = new QPropertyAnimation(this, "pos", this);
    anim->setDuration(duration);
    anim->setEasingCurve(easingFor(easing));
    anim->setStartValue(pos());
    anim->setEndValue(target);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PetWindow::moveByDelta(int dx, int dy, int duration, const QString &easing)
{
    moveToPoint(pos() + QPoint(dx, dy), duration, easing);
}

void PetWindow::jump(int height, int duration)
{
    stopMotion();
    const QPoint base = pos();
    const int distance = qBound(10, height > 0 ? height : 60, 800);
    auto *anim = new QVariantAnimation(this);
    anim->setDuration(qMax(120, duration));
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    connect(anim, &QVariantAnimation::valueChanged, this,
            [this, base, distance](const QVariant &value) {
                const qreal t = value.toReal();
                const qreal offset = -distance * 4.0 * t * (1.0 - t);
                move(base.x(), base.y() + qRound(offset));
            });
    connect(anim, &QVariantAnimation::finished, this, [this, base]() { move(base); });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PetWindow::shake(int intensity, int duration)
{
    stopMotion();
    const QPoint base = pos();
    const int distance = qBound(2, intensity > 0 ? intensity : 8, 200);
    auto *anim = new QVariantAnimation(this);
    anim->setDuration(qMax(120, duration));
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    connect(anim, &QVariantAnimation::valueChanged, this,
            [this, base, distance](const QVariant &value) {
                const qreal t = value.toReal();
                const qreal offset =
                    distance * std::sin(t * 6.0 * 3.141592653589793) * (1.0 - t);
                move(base.x() + qRound(offset), base.y());
            });
    connect(anim, &QVariantAnimation::finished, this, [this, base]() { move(base); });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PetWindow::scaleTo(qreal factor, int duration)
{
    const qreal from = m_scale;
    const qreal to = qBound(0.1, factor, 10.0);
    if (duration <= 0) {
        m_scale = to;
        update();
        return;
    }
    stopMotion();
    auto *anim = new QVariantAnimation(this);
    anim->setDuration(duration);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(anim, &QVariantAnimation::valueChanged, this,
            [this, from, to](const QVariant &value) {
                m_scale = from + (to - from) * value.toReal();
                update();
            });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PetWindow::fadeTo(qreal opacity, int duration)
{
    const qreal from = windowOpacity();
    const qreal to = qBound(0.0, opacity, 1.0);
    if (duration <= 0) {
        setWindowOpacity(to);
        return;
    }
    auto *anim = new QVariantAnimation(this);
    anim->setDuration(duration);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    connect(anim, &QVariantAnimation::valueChanged, this,
            [this, from, to](const QVariant &value) {
                setWindowOpacity(from + (to - from) * value.toReal());
            });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void PetWindow::showBubble(const QString &text, int duration, const QJsonObject &style)
{
    if (text.isEmpty()) {
        if (m_bubble) {
            m_bubble->hide();
        }
        return;
    }
    if (!m_bubble) {
        m_bubble = new PetBubble();
    }
    m_bubble->setText(text, style);
    m_bubble->show();
    updateBubblePosition();

    if (!m_bubbleTimer) {
        m_bubbleTimer = new QTimer(this);
        m_bubbleTimer->setSingleShot(true);
        connect(m_bubbleTimer, &QTimer::timeout, this, [this]() {
            if (m_bubble) {
                m_bubble->hide();
            }
        });
    }
    m_bubbleTimer->start(duration > 0 ? duration : 3000);
}

void PetWindow::setHitbox(const QRect &hitbox)
{
    m_hitbox = hitbox;
}

void PetWindow::setClickThrough(bool on)
{
    applyClickThrough(on);
}

void PetWindow::setFollowCursor(bool enabled, int offsetX, int offsetY)
{
    if (!m_followTimer) {
        m_followTimer = new QTimer(this);
        m_followTimer->setInterval(33);
        connect(m_followTimer, &QTimer::timeout, this, [this]() {
            const QPoint target = QCursor::pos() + m_followOffset;
            const QPoint current = pos();
            const QPoint delta = target - current;
            if (qAbs(delta.x()) <= 1 && qAbs(delta.y()) <= 1) {
                return;
            }
            // 逐帧靠近，形成平滑跟随而不是瞬移。
            move(current + QPoint(delta.x() / 5, delta.y() / 5));
        });
    }
    m_followOffset = QPoint(offsetX, offsetY);
    if (enabled) {
        stopMotionTimers();
        m_followTimer->start();
    } else {
        m_followTimer->stop();
    }
}

void PetWindow::patrol(int left, int right, int speed)
{
    const int lo = qMin(left, right);
    const int hi = qMax(left, right);
    if (hi - lo < 8) {
        return;
    }
    m_patrolLeft = lo;
    m_patrolRight = hi;
    m_patrolSpeed = qBound(4, speed > 0 ? speed : 60, 2000);
    if (!m_patrolTimer) {
        m_patrolTimer = new QTimer(this);
        m_patrolTimer->setInterval(30);
        connect(m_patrolTimer, &QTimer::timeout, this, [this]() {
            const int step = qMax(1, m_patrolSpeed * 30 / 1000);
            int next = x() + qRound(m_patrolDirection * step);
            if (next <= m_patrolLeft) {
                next = m_patrolLeft;
                m_patrolDirection = 1.0;
            } else if (next >= m_patrolRight) {
                next = m_patrolRight;
                m_patrolDirection = -1.0;
            }
            move(next, y());
        });
    }
    if (m_followTimer) {
        m_followTimer->stop();
    }
    m_patrolTimer->start();
}

void PetWindow::stopMotion()
{
    stopMotionTimers();
    const QList<QAbstractAnimation *> animations = findChildren<QAbstractAnimation *>();
    for (QAbstractAnimation *animation : animations) {
        animation->stop();
        animation->deleteLater();
    }
}

void PetWindow::stopMotionTimers()
{
    if (m_followTimer) {
        m_followTimer->stop();
    }
    if (m_patrolTimer) {
        m_patrolTimer->stop();
    }
}

void PetWindow::playSound(const QString &path, qreal volume, bool loop)
{
    if (path.isEmpty()) {
        return;
    }
    if (!m_player) {
        m_player = new QMediaPlayer(this);
        m_audio = new QAudioOutput(this);
        m_player->setAudioOutput(m_audio);
    }
    m_audio->setVolume(qBound(0.0, volume, 1.0));
    m_player->setLoops(loop ? QMediaPlayer::Infinite : 1);
    m_player->setSource(QUrl::fromLocalFile(path));
    m_player->play();
}

void PetWindow::stopSound()
{
    if (m_player) {
        m_player->stop();
    }
}

void PetWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

    QPixmap frame;
    if (m_movie && m_movie->state() == QMovie::Running) {
        frame = m_movie->currentPixmap();
    } else if (!m_frames.isEmpty()) {
        frame = m_frames.at(qBound(0, m_frameIndex, int(m_frames.size()) - 1));
    }

    if (frame.isNull()) {
        // 没有可用素材时给一个半透明占位，避免窗口完全不可见。
        painter.setPen(QPen(QColor(255, 255, 255, 170), 2));
        painter.setBrush(QColor(46, 108, 180, 130));
        painter.drawEllipse(rect().adjusted(3, 3, -3, -3));
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("PET"));
        return;
    }

    painter.save();
    painter.translate(rect().center());
    painter.scale(m_scale, m_scale);
    painter.translate(-rect().center());

    QSize target = frame.size();
    target.scale(size(), Qt::KeepAspectRatio);
    const QRect destination(QPoint((width() - target.width()) / 2,
                                   (height() - target.height()) / 2),
                            target);
    painter.drawPixmap(destination, frame);
    painter.restore();
}

void PetWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !hitTest(event->position().toPoint())) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragActive = m_draggable;
    m_dragMoved = false;
    m_dragOrigin = pos();
    m_dragStart = event->globalPosition().toPoint();
    event->accept();
}

void PetWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragActive) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QPoint delta = event->globalPosition().toPoint() - m_dragStart;
    if (!m_dragMoved && delta.manhattanLength() >= 4) {
        m_dragMoved = true;
        emitEvent(QStringLiteral("dragstart"));
    }
    if (m_dragMoved) {
        move(m_dragOrigin + delta);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_lastDragEventMs >= 50) {
            m_lastDragEventMs = now;
            QJsonObject extra;
            extra.insert(QStringLiteral("x"), x());
            extra.insert(QStringLiteral("y"), y());
            emitEvent(QStringLiteral("dragmove"), extra);
        }
    }
    event->accept();
}

void PetWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_dragActive) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    m_dragActive = false;
    if (m_dragMoved) {
        emitEvent(QStringLiteral("dragend"));
        m_dragMoved = false;
    } else {
        QJsonObject extra;
        extra.insert(QStringLiteral("x"), event->position().x());
        extra.insert(QStringLiteral("y"), event->position().y());
        emitEvent(QStringLiteral("click"), extra);
    }
    event->accept();
}

void PetWindow::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !hitTest(event->position().toPoint())) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    QJsonObject extra;
    extra.insert(QStringLiteral("x"), event->position().x());
    extra.insert(QStringLiteral("y"), event->position().y());
    emitEvent(QStringLiteral("dblclick"), extra);
    event->accept();
}

void PetWindow::contextMenuEvent(QContextMenuEvent *event)
{
    if (!hitTest(event->pos())) {
        QWidget::contextMenuEvent(event);
        return;
    }
    QJsonObject extra;
    extra.insert(QStringLiteral("x"), event->pos().x());
    extra.insert(QStringLiteral("y"), event->pos().y());
    extra.insert(QStringLiteral("screenX"), event->globalPos().x());
    extra.insert(QStringLiteral("screenY"), event->globalPos().y());
    emitEvent(QStringLiteral("contextmenu"), extra);
    event->accept();
}

void PetWindow::enterEvent(QEnterEvent *event)
{
    emitEvent(QStringLiteral("enter"));
    QWidget::enterEvent(event);
}

void PetWindow::leaveEvent(QEvent *event)
{
    emitEvent(QStringLiteral("leave"));
    QWidget::leaveEvent(event);
}

void PetWindow::moveEvent(QMoveEvent *event)
{
    QWidget::moveEvent(event);
    updateBubblePosition();
}

void PetWindow::closeEvent(QCloseEvent *event)
{
    if (m_bubble) {
        m_bubble->hide();
    }
    stopSound();
    emit closed(m_id);
    event->accept();
    deleteLater();
}

QPoint PetWindow::clampToScreen(const QPoint &point) const
{
    QScreen *screen = QGuiApplication::screenAt(point);
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return point;
    }
    const QRect area = screen->availableGeometry();
    QPoint target = point;
    const int maxX = qMax(area.left(), area.right() - width() + 1);
    const int maxY = qMax(area.top(), area.bottom() - height() + 1);

    // 网页多半按物理像素算坐标；150% 缩放下会被当成逻辑像素，
    // 窗口直接落到可见区域之外。这里按 DPR 折算一次再判断。
    if (target.x() > maxX || target.y() > maxY) {
        const qreal dpr = screen->devicePixelRatio();
        if (dpr > 1.0) {
            const QPoint scaled(qRound(target.x() / dpr), qRound(target.y() / dpr));
            if (scaled.x() <= maxX && scaled.y() <= maxY) {
                target = scaled;
            }
        }
    }

    target.setX(qBound(area.left(), target.x(), maxX));
    target.setY(qBound(area.top(), target.y(), maxY));
    return target;
}

bool PetWindow::hitTest(const QPoint &point) const
{
    if (m_hitbox.isEmpty()) {
        return true;
    }
    return m_hitbox.contains(point);
}

void PetWindow::applyAlwaysOnTop(bool on)
{
    if (m_alwaysOnTop == on) {
        return;
    }
    m_alwaysOnTop = on;
    // 修改窗口标志会隐藏窗口，需要重新显示。
    setWindowFlag(Qt::WindowStaysOnTopHint, on);
    show();
}

void PetWindow::applyClickThrough(bool on)
{
    m_clickThrough = on;
    setAttribute(Qt::WA_TransparentForMouseEvents, on);
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    LONG_PTR style = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if (on) {
        style |= WS_EX_TRANSPARENT;
    } else {
        style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    }
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
#endif
}

void PetWindow::startFrameTimer()
{
    if (!m_frameTimer) {
        m_frameTimer = new QTimer(this);
        connect(m_frameTimer, &QTimer::timeout, this, [this]() {
            if (m_frames.size() <= 1) {
                m_frameTimer->stop();
                return;
            }
            ++m_frameIndex;
            if (m_frameIndex >= m_frames.size()) {
                if (m_loop) {
                    m_frameIndex = 0;
                } else {
                    m_frameIndex = m_frames.size() - 1;
                    m_frameTimer->stop();
                }
            }
            update();
        });
    }
    if (m_frames.size() <= 1) {
        m_frameTimer->stop();
        return;
    }
    m_frameTimer->setInterval(qMax(16, 1000 / m_fps));
    m_frameTimer->start();
}

void PetWindow::emitEvent(const QString &type, const QJsonObject &extra)
{
    QJsonObject data = extra;
    data.insert(QStringLiteral("id"), m_id);
    emit petEvent(m_id, type, data);
}

void PetWindow::updateBubblePosition()
{
    if (!m_bubble || !m_bubble->isVisible()) {
        return;
    }
    QRect area;
    if (QScreen *screen = QGuiApplication::screenAt(frameGeometry().center())) {
        area = screen->availableGeometry();
    } else if (QScreen *primary = QGuiApplication::primaryScreen()) {
        area = primary->availableGeometry();
    }

    int bx = x() + (width() - m_bubble->width()) / 2;
    int by = y() - m_bubble->height() - 6;
    if (!area.isNull()) {
        if (by < area.top()) {
            by = y() + height() + 6;
        }
        bx = qBound(area.left(), bx, area.right() - m_bubble->width());
        by = qBound(area.top(), by, area.bottom() - m_bubble->height());
    }
    m_bubble->move(bx, by);
}
