#pragma once

#include <QJsonObject>
#include <QPoint>
#include <QSize>
#include <QUrl>
#include <QWidget>

class JsspaceCefView;

/// 网页开放接口创建的自定义桌面窗口（也可用作桌宠窗口）。
///
/// 一个无边框、可置顶、可选鼠标穿透的独立窗口，内部用 JsspaceCefView 渲染网页内容。
/// 窗口本身不依赖主窗口，主窗口只负责创建/更新/关闭它。
class CustomWindow : public QWidget
{
    Q_OBJECT

public:
    struct Options
    {
        QString html;              // 直接提供的 HTML 内容
        QUrl url;                  // 或加载一个网址
        QPoint position = QPoint(-1, -1); // 屏幕坐标；无效时放在右下角
        QSize size = QSize(320, 320);
        bool frameless = true;
        bool alwaysOnTop = true;
        bool skipTaskbar = true;
        bool transparent = false;
        bool clickThrough = false;
    };

    CustomWindow(const QString &id, const Options &options, QWidget *parent = nullptr);
    ~CustomWindow() override;

    QString id() const { return m_id; }
    JsspaceCefView *view() const { return m_view; }

    /// 按网页传入的参数更新位置、大小、置顶与鼠标穿透。
    void applyUpdate(const QJsonObject &patch);
    QJsonObject state() const;

signals:
    /// 页面加载完成，主窗口可以注入开放接口桥接。
    void viewLoaded(JsspaceCefView *view);
    /// 窗口被关闭（用户点击关闭或接口调用），主窗口据此清理记录。
    void closed(const QString &id);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void applyAlwaysOnTop(bool on);
    void applyClickThrough(bool on);

    QString m_id;
    JsspaceCefView *m_view = nullptr;
    Options m_options;
};
