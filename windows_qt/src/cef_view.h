#pragma once

#include <QJsonObject>
#include <QPoint>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <functional>
#include <memory>

class QVariant;
class JsspaceCefViewPrivate;
struct ViewState;

/// 用 CEF（Chromium Embedded Framework）渲染网页的 QWidget 容器。
///
/// CEF 以原生子窗口方式渲染，窗口由本控件托管；对外只暴露 Qt 风格的接口，
/// 网页与原生之间的消息通过 CefMessageRouter（window.cefQuery）传递。
class JsspaceCefView : public QWidget
{
    Q_OBJECT

public:
    explicit JsspaceCefView(QWidget *parent = nullptr);
    ~JsspaceCefView() override;

    void load(const QUrl &url);
    /// 用 data: 地址展示一段 HTML；baseUrl 会写入 <base> 以保留相对链接。
    void loadHtml(const QString &html, const QUrl &baseUrl);

    QUrl url() const;
    QString title() const;

    bool canGoBack() const;
    bool canGoForward() const;
    void back();
    void forward();
    void reload();

    /// 执行脚本。提供 callback 时把脚本表达式的结果异步回传。
    void runJavaScript(const QString &script,
                       const std::function<void(const QVariant &)> &callback = nullptr);

    /// 读取指定地址可用的 Cookie，拼成请求头（name=value; ...）。
    void requestCookieHeader(const QUrl &url,
                             const std::function<void(const QString &)> &callback);

    void copySelection();
    void cutSelection();
    void paste();
    void undo();
    void selectAll();

    /// 主窗口全屏状态，用于在网页持有焦点时处理 Esc 退出全屏。
    void setAppFullScreen(bool on);

    /// 下载前询问保存路径；返回空字符串表示取消下载。
    void setDownloadPathProvider(
        const std::function<QString(uint id, const QString &suggested)> &provider);

    /// 小程序专用容器：创建浏览器前设置，关闭业务桥接、弹窗和下载，限定顶层路由。
    void setMiniAppMode(const QUrl &serverOrigin);

    /// 主动关闭浏览器；析构时自动调用。
    void closeBrowser();

signals:
    void loadStarted();
    /// 主框架文档已创建，可以安全执行脚本（比 loadStarted 更早且有效）。
    void documentAvailable();
    void loadProgress(int progress);
    void loadFinished(bool ok);
    void urlChanged(const QUrl &url);
    void titleChanged(const QString &title);
    void historyChanged();
    void fullScreenChanged(bool on);
    void toggleFullScreenRequested();
    void escapePressed();

    /// 网页桥接消息：kind 为 notify / video / app（开放接口调用）。
    void bridgeMessage(const QString &kind, const QJsonObject &data);

    void contextMenuRequested(const QPoint &globalPos, bool editable);
    void htmlFileDropped(const QString &path);

    void downloadProgress(uint id, qint64 received, qint64 total);
    void downloadFinished(uint id, const QString &path, bool ok, const QString &reason);
    /// 拦截到的网页下载（http/https）：交给原生分块续传下载器处理。
    void downloadRequested(const QString &url, const QString &suggestedName);

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;

private:
    friend struct ViewState;

    void ensureCreated();

    std::unique_ptr<JsspaceCefViewPrivate> m_impl;
};
