#include "cef_view.h"
#include "miniapp_policy.h"
#include "miniapp_sport_bridge.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_cookie.h"
#include "include/cef_display_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_download_item.h"
#include "include/cef_frame.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_menu_model.h"
#include "include/cef_process_message.h"
#include "include/cef_request.h"
#include "include/cef_request_handler.h"
#include "include/cef_values.h"
#include "include/wrapper/cef_message_router.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QHash>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QJsonValue>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QVariant>

#include <exception>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "startup_trace.h"

namespace {

QString fromCef(const CefString &value)
{
    return QString::fromStdString(value.ToString());
}

QString fromCef(const cef_string_t &value)
{
    if (!value.str || value.length == 0) {
        return QString();
    }
    return QString::fromUtf16(reinterpret_cast<const char16_t *>(value.str),
                              static_cast<int>(value.length));
}

bool isHtmlPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("html") || suffix == QStringLiteral("htm")
           || suffix == QStringLiteral("xhtml");
}

} // namespace

/// 浏览器与渲染进程共享的页面状态。
///
/// 由 JsspaceCefView 和各个 CefClient 处理器共同持有，保证浏览器销毁前回调不会
/// 访问已析构的 QWidget：JsspaceCefView 析构时把 q 置空，处理器据此忽略后续事件。
struct ViewState : public CefBaseRefCounted
{
    explicit ViewState(JsspaceCefView *view)
        : q(view)
    {
    }

    JsspaceCefView *q = nullptr;
    CefRefPtr<CefBrowser> browser;
    std::unique_ptr<CefMessageRouterBrowserSide::Handler> handler;
    CefRefPtr<CefMessageRouterBrowserSide> router;

    QString pendingUrl;
    QString url;
    QString title;
    /// data: 页面（快照/错误页）对应的真实地址，用于仍按原站点地址展示。
    QString logicalUrl;
    /// 当前页面由 loadHtml 合成（data:/临时文件），不是真实导航。
    bool synthetic = false;

    bool loadFailed = false;
    bool cefFullscreen = false;
    bool appFullscreen = false;
    bool created = false;
    bool closing = false;
    bool miniAppMode = false;
    QUrl miniAppOrigin;

    int nextEvalId = 1;
    QHash<int, std::function<void(const QVariant &)>> pendingEvals;
    QHash<uint32_t, QString> downloadPaths;
    std::function<QString(uint, const QString &)> savePathProvider;

    void resizeBrowser()
    {
#ifdef Q_OS_WIN
        if (!q || !browser) {
            return;
        }
        const CefWindowHandle hwnd = browser->GetHost()->GetWindowHandle();
        if (!hwnd) {
            return;
        }
        const qreal dpr = q->devicePixelRatioF();
        const QSize size = q->size();
        const int width = qMax(1, qRound(size.width() * dpr));
        const int height = qMax(1, qRound(size.height() * dpr));
        // 窗口化渲染下由 CEF 子窗口的 WndProc 处理 WM_SIZE，这里按物理像素调整。
        browser->GetHost()->NotifyMoveOrResizeStarted();
        ::SetWindowPos(hwnd, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
#endif
    }

    IMPLEMENT_REFCOUNTING(ViewState);
};

namespace {

CefRefPtr<CefFrame> focusedFrame(ViewState *state)
{
    if (!state || !state->browser) {
        return nullptr;
    }
    return state->browser->GetFocusedFrame();
}

} // namespace

/// 浏览器进程侧的 window.cefQuery 处理器。
class BridgeHandler : public CefMessageRouterBrowserSide::Handler
{
public:
    explicit BridgeHandler(CefRefPtr<ViewState> state)
        : state_(std::move(state))
    {
    }

    bool OnQuery(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int64_t queryId,
                 const CefString &request,
                 bool persistent,
                 CefRefPtr<Callback> callback) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(frame);
        Q_UNUSED(queryId);
        Q_UNUSED(persistent);

        // 所有子框架都没有宿主桥接权限，包括 eval 回调通道。
        // 小程序视图仅保留宿主自己的 runJavaScript 求值回执。
        if (!frame || !frame->IsMain()) {
            return false;
        }
        QJsonParseError error{};
        const QJsonDocument doc =
            QJsonDocument::fromJson(QByteArray::fromStdString(request.ToString()), &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) {
            return false;
        }
        const QJsonObject payload = doc.object();
        const QString kind = payload.value(QStringLiteral("__jsspace")).toString();
        if (kind.isEmpty()) {
            return false;
        }

        if (kind == QLatin1String("eval")) {
            const int id = payload.value(QStringLiteral("id")).toInt();
            const QString evalError = payload.value(QStringLiteral("error")).toString();
            if (!evalError.isEmpty()) {
                startupTrace(QStringLiteral("cef eval error: %1").arg(evalError));
            }
            auto it = state_->pendingEvals.find(id);
            if (it != state_->pendingEvals.end()) {
                const auto callbackFn = it.value();
                state_->pendingEvals.erase(it);
                if (callbackFn) {
                    // 回调会操作 Qt 界面与网络对象。异常一旦穿过 CEF 回调边界就会以
                    // 0xe06d7363 直接终止进程（右键上传时曾出现），这里就地兜住。
                    try {
                        callbackFn(payload.value(QStringLiteral("result")).toVariant());
                    } catch (const std::exception &error) {
                        startupTrace(QStringLiteral("eval callback exception: %1")
                                         .arg(QString::fromUtf8(error.what())));
                    } catch (...) {
                        startupTrace(QStringLiteral("eval callback exception: unknown"));
                    }
                }
            }
            callback->Success(CefString());
            return true;
        }

        if (state_->miniAppMode) {
            if (!persistent && kind == QLatin1String("mini.sport")
                && sport_.handle(state_->q, state_->miniAppOrigin, QUrl(fromCef(frame->GetURL())),
                                 payload.value(QStringLiteral("method")).toString(),
                                 payload.value(QStringLiteral("params")).toObject(),
                                 [callback](const QJsonObject &result) {
                                     callback->Success(CefString(QJsonDocument(result)
                                         .toJson(QJsonDocument::Compact).toStdString()));
                                 })) {
                return true;
            }
            callback->Failure(403, "Mini app native bridge disabled");
            return true;
        }
        if (kind == QLatin1String("notify") || kind == QLatin1String("video")
            || kind == QLatin1String("app")) {
            // 开放接口只允许主框架调用，避免第三方 iframe 借用桥接能力。
            if (kind == QLatin1String("app") && !frame->IsMain()) {
                return false;
            }
            if (state_->q) {
                emit state_->q->bridgeMessage(
                    kind, payload.value(QStringLiteral("data")).toObject());
            }
            callback->Success(CefString());
            return true;
        }

        return false;
    }

    void OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         int64_t queryId) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(frame);
        Q_UNUSED(queryId);
    }

private:
    MiniAppSportBridge sport_;
    CefRefPtr<ViewState> state_;
};

/// 单个浏览器的客户端：把 CEF 事件转成 Qt 信号。
class ViewClient : public CefClient,
                   public CefLifeSpanHandler,
                   public CefLoadHandler,
                   public CefDisplayHandler,
                   public CefRequestHandler,
                   public CefKeyboardHandler,
                   public CefDownloadHandler,
                   public CefContextMenuHandler
{
public:
    explicit ViewClient(CefRefPtr<ViewState> state)
        : state_(std::move(state))
    {
    }

    // ---- CefClient ----
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
    CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
    CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }

    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefProcessId sourceProcess,
                                  CefRefPtr<CefProcessMessage> message) override
    {
        if (state_->router) {
            return state_->router->OnProcessMessageReceived(browser, frame, sourceProcess,
                                                            message);
        }
        return false;
    }

    // ---- CefLifeSpanHandler ----
    bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       int popupId,
                       const CefString &targetUrl,
                       const CefString &targetFrameName,
                       CefLifeSpanHandler::WindowOpenDisposition targetDisposition,
                       bool userGesture,
                       const CefPopupFeatures &popupFeatures,
                       CefWindowInfo &windowInfo,
                       CefRefPtr<CefClient> &client,
                       CefBrowserSettings &settings,
                       CefRefPtr<CefDictionaryValue> &extraInfo,
                       bool *noJavascriptAccess) override
    {
        Q_UNUSED(frame);
        Q_UNUSED(popupId);
        Q_UNUSED(targetFrameName);
        Q_UNUSED(targetDisposition);
        Q_UNUSED(userGesture);
        Q_UNUSED(popupFeatures);
        Q_UNUSED(windowInfo);
        Q_UNUSED(client);
        Q_UNUSED(settings);
        Q_UNUSED(extraInfo);
        Q_UNUSED(noJavascriptAccess);

        // 隔离视图不将 window.open 转交原生或主站浏览器。
        if (state_->miniAppMode) {
            return true;
        }
        // 站内链接在当前视图内导航，只有站外链接才交给系统浏览器。
        if (!targetUrl.empty()) {
            const QUrl target(QString::fromStdString(targetUrl.ToString()));
            QString currentHost;
            if (browser && browser->GetMainFrame()) {
                currentHost = QUrl(QString::fromStdString(
                                       browser->GetMainFrame()->GetURL().ToString()))
                                  .host();
            }
            if (!target.host().isEmpty() && target.host() == currentHost) {
                if (browser && browser->GetMainFrame()) {
                    browser->GetMainFrame()->LoadURL(targetUrl);
                }
            } else if (target.isValid()) {
                QDesktopServices::openUrl(target);
            }
        }
        return true;
    }

    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override
    {
        startupTrace(QStringLiteral("cef OnAfterCreated id=%1")
                         .arg(browser ? browser->GetIdentifier() : -1));
        state_->browser = browser;
        state_->resizeBrowser();
        // 网页内容默认持有键盘焦点，F11/Esc 等按键才能直达浏览器。
        if (state_->q && state_->q->isVisible()) {
            browser->GetHost()->SetFocus(true);
        }
    }

    bool DoClose(CefRefPtr<CefBrowser> browser) override
    {
        // 网页调用 window.close() 时不要让 CEF 把 WM_CLOSE 传给主窗口，
        // 直接强制关闭这个浏览器即可。
        if (browser && !state_->closing) {
            state_->closing = true;
            browser->GetHost()->CloseBrowser(true);
        }
        return true;
    }

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override
    {
        startupTrace(QStringLiteral("cef OnBeforeClose"));
        if (state_->router) {
            state_->router->OnBeforeClose(browser);
        }
        state_->browser = nullptr;
    }

    // ---- CefLoadHandler ----
    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                              bool isLoading,
                              bool canGoBack,
                              bool canGoForward) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(canGoBack);
        Q_UNUSED(canGoForward);
        startupTrace(QStringLiteral("cef loading=%1").arg(isLoading ? 1 : 0));
        if (!state_->q) {
            return;
        }
        emit state_->q->historyChanged();
        if (isLoading) {
            emit state_->q->loadStarted();
            emit state_->q->loadProgress(0);
        } else {
            emit state_->q->loadProgress(100);
            emit state_->q->loadFinished(!state_->loadFailed);
        }
    }

    void OnDocumentAvailableInMainFrame(
        CefRefPtr<CefBrowser> browser) override
    {
        Q_UNUSED(browser);
        if (!state_->q) {
            return;
        }
        // 文档已就绪：主窗口在这里注入 window.jsSpace，页面内联脚本即可检测到。
        emit state_->q->documentAvailable();
    }

    void OnLoadStart(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     TransitionType transitionType) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(transitionType);
        if (!frame || !frame->IsMain()) {
            return;
        }
        state_->loadFailed = false;
        const QString url = fromCef(frame->GetURL());
        startupTrace(QStringLiteral("cef loadStart %1").arg(url));
        if (state_->synthetic && url == state_->pendingUrl) {
            // loadHtml 合成的页面自身加载，地址仍按原站点地址展示。
            return;
        }
        // 合成页面里继续点击跳转后，恢复真实导航状态。
        state_->synthetic = false;
        state_->logicalUrl.clear();
        state_->url = url;
        if (state_->q) {
            emit state_->q->urlChanged(QUrl(url));
        }
    }

    void OnLoadError(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     ErrorCode errorCode,
                     const CefString &errorText,
                     const CefString &failedUrl) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(errorText);
        Q_UNUSED(failedUrl);
        if (!frame || !frame->IsMain()) {
            return;
        }
        startupTrace(QStringLiteral("cef loadError code=%1").arg(static_cast<int>(errorCode)));
        // 用户主动中止导航不算加载失败。
        if (errorCode == ERR_ABORTED) {
            return;
        }
        state_->loadFailed = true;
    }

    // ---- CefDisplayHandler ----
    void OnAddressChange(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         const CefString &url) override
    {
        Q_UNUSED(browser);
        if (!frame || !frame->IsMain()) {
            return;
        }
        QString current = fromCef(url);
        if (state_->synthetic && !state_->logicalUrl.isEmpty()) {
            current = state_->logicalUrl;
        }
        if (current == state_->url) {
            return;
        }
        state_->url = current;
        if (state_->q) {
            emit state_->q->urlChanged(QUrl(current));
        }
    }

    void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString &title) override
    {
        Q_UNUSED(browser);
        state_->title = fromCef(title);
        if (state_->q) {
            emit state_->q->titleChanged(state_->title);
        }
    }

    // 悬停链接时 Chromium 会给出目标地址，这里直接吞掉，避免窗口左下角
    // 出现半透明的链接地址状态条。
    void OnStatusMessage(CefRefPtr<CefBrowser> browser, const CefString &value) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(value);
    }

    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                          cef_log_severity_t level,
                          const CefString &message,
                          const CefString &source,
                          int line) override
    {
        Q_UNUSED(browser);
        startupTrace(QStringLiteral("js[%1] %2 (%3:%4)")
                         .arg(static_cast<int>(level))
                         .arg(fromCef(message), fromCef(source))
                         .arg(line));
        return false;
    }

    void OnLoadingProgressChange(CefRefPtr<CefBrowser> browser, double progress) override
    {
        Q_UNUSED(browser);
        if (state_->q) {
            emit state_->q->loadProgress(qBound(0, qRound(progress * 100.0), 100));
        }
    }

    void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) override
    {
        Q_UNUSED(browser);
        state_->cefFullscreen = fullscreen;
        if (state_->q) {
            emit state_->q->fullScreenChanged(fullscreen);
        }
    }

    // ---- CefRequestHandler ----
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefRequest> request,
                        bool userGesture,
                        bool isRedirect) override
    {
        Q_UNUSED(userGesture);
        Q_UNUSED(isRedirect);
        if (frame && frame->IsMain() && request) {
            const QUrl target(fromCef(request->GetURL()));
            if (state_->miniAppMode && !miniAppNavigationAllowed(state_->miniAppOrigin, target)) {
                return true;
            }
            if (target.isLocalFile() && isHtmlPath(target.toLocalFile())) {
                // 本地网页文件拖入窗口时，交给「我的网页」导入流程，而不是导航。
                // 导入流程可能弹出对话框，放到下一轮 Qt 事件循环，避免阻塞 CEF 回调。
                if (state_->q) {
                    JsspaceCefView *view = state_->q;
                    const QString path = target.toLocalFile();
                    QTimer::singleShot(0, view,
                                       [view, path]() { emit view->htmlFileDropped(path); });
                }
                return true;
            }
        }
        if (state_->router) {
            state_->router->OnBeforeBrowse(browser, frame);
        }
        return false;
    }

    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                   TerminationStatus status,
                                   int errorCode,
                                   const CefString &errorString) override
    {
        Q_UNUSED(status);
        Q_UNUSED(errorCode);
        Q_UNUSED(errorString);
        if (state_->router) {
            state_->router->OnRenderProcessTerminated(browser);
        }
    }

    // ---- CefKeyboardHandler ----
    bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                       const CefKeyEvent &event,
                       CefEventHandle osEvent,
                       bool *isKeyboardShortcut) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(osEvent);
        Q_UNUSED(isKeyboardShortcut);
        if (event.type != KEYEVENT_RAWKEYDOWN && event.type != KEYEVENT_KEYDOWN) {
            return false;
        }
        if (!state_->q) {
            return false;
        }
        // 网页子窗口持有焦点时 Qt 收不到按键，这里补上主窗口的导航快捷键。
        const bool alt = (event.modifiers & EVENTFLAG_ALT_DOWN) != 0;
        const bool ctrl = (event.modifiers & EVENTFLAG_CONTROL_DOWN) != 0;
        if (event.windows_key_code == VK_LEFT && alt) {
            state_->q->back();
            return true;
        }
        if (event.windows_key_code == VK_RIGHT && alt) {
            state_->q->forward();
            return true;
        }
        if (event.windows_key_code == VK_F5
            || (ctrl && event.windows_key_code == 'R')) {
            state_->q->reload();
            return true;
        }
        if (event.windows_key_code == VK_F11) {
            emit state_->q->toggleFullScreenRequested();
            return true;
        }
        // 网页视频全屏时把 Esc 交给页面自己退出，页面退出后再由
        // OnFullscreenModeChange 收掉窗口全屏；仅 F11 全屏时在此拦截。
        if (event.windows_key_code == VK_ESCAPE
            && state_->appFullscreen && !state_->cefFullscreen) {
            emit state_->q->escapePressed();
            return true;
        }
        return false;
    }

    // ---- CefDownloadHandler ----
    bool OnBeforeDownload(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefDownloadItem> downloadItem,
                          const CefString &suggestedName,
                          CefRefPtr<CefBeforeDownloadCallback> callback) override
    {
        Q_UNUSED(browser);
        if (state_->miniAppMode || !downloadItem || !callback) {
            return false;
        }
        const uint32_t id = downloadItem->GetId();
        const QString suggested = fromCef(suggestedName);
        const QString target = fromCef(downloadItem->GetURL().ToString());
        const QUrl downloadUrl(target);
        // http/https 下载改走原生分块续传，跨运营商丢包时支持断点重试；
        // blob: / data: 等无法用独立请求下载的仍然交给 CEF。
        if ((downloadUrl.scheme() == QLatin1String("http")
             || downloadUrl.scheme() == QLatin1String("https"))
            && state_->q && !target.isEmpty()) {
            emit state_->q->downloadRequested(target, suggested);
            return false;
        }
        QString path;
        if (state_->savePathProvider) {
            path = state_->savePathProvider(id, suggested);
        }
        if (path.isEmpty()) {
            // Alloy 模式返回 false 即取消下载。
            return false;
        }
        state_->downloadPaths.insert(id, path);
        callback->Continue(CefString(path.toStdString()), false);
        return true;
    }

    void OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefDownloadItem> downloadItem,
                           CefRefPtr<CefDownloadItemCallback> callback) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(callback);
        if (!downloadItem) {
            return;
        }
        const uint32_t id = downloadItem->GetId();
        if (!state_->downloadPaths.contains(id)) {
            return;
        }
        if (downloadItem->IsInProgress()) {
            if (state_->q) {
                emit state_->q->downloadProgress(id, downloadItem->GetReceivedBytes(),
                                                downloadItem->GetTotalBytes());
            }
            return;
        }
        const QString path = state_->downloadPaths.take(id);
        const bool ok = downloadItem->IsComplete() && !downloadItem->IsCanceled();
        QString reason;
        if (!ok) {
            reason = downloadItem->IsCanceled()
                         ? QStringLiteral("已取消")
                         : QStringLiteral("网络中断或文件写入失败");
        }
        if (state_->q) {
            emit state_->q->downloadFinished(id, path, ok, reason);
        }
    }

    // ---- CefContextMenuHandler ----
    void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             CefRefPtr<CefContextMenuParams> params,
                             CefRefPtr<CefMenuModel> model) override
    {
        Q_UNUSED(browser);
        Q_UNUSED(frame);
        if (model) {
            model->Clear();
        }
        if (!params || !state_->q) {
            return;
        }
        const int x = params->GetXCoord();
        const int y = params->GetYCoord();
        const bool editable = params->IsEditable();
        JsspaceCefView *view = state_->q;
        CefRefPtr<ViewState> keep = state_;
        // CEF 回调里直接弹 Qt 菜单会阻塞渲染，放到下一轮 Qt 事件循环。
        QTimer::singleShot(0, view, [keep, view, x, y, editable]() {
            if (!keep->q) {
                return;
            }
            emit view->contextMenuRequested(view->mapToGlobal(QPoint(x, y)), editable);
        });
    }

    IMPLEMENT_REFCOUNTING(ViewClient);

private:
    CefRefPtr<ViewState> state_;
};

/// 汇总 Cookie 并拼成请求头。
class CookieVisitor : public CefCookieVisitor
{
public:
    explicit CookieVisitor(std::function<void(const QString &)> callback)
        : callback_(std::move(callback))
    {
    }

    ~CookieVisitor() override { finish(); }

    bool Visit(const CefCookie &cookie, int count, int total, bool &deleteCookie) override
    {
        Q_UNUSED(deleteCookie);
        const QString name = fromCef(cookie.name);
        if (!name.isEmpty()) {
            parts_.append(name + QLatin1Char('=') + fromCef(cookie.value));
        }
        if (total > 0 && count + 1 >= total) {
            finish();
        }
        return true;
    }

private:
    void finish()
    {
        if (!callback_) {
            return;
        }
        auto callback = std::move(callback_);
        callback_(parts_.join(QStringLiteral("; ")));
    }

    std::function<void(const QString &)> callback_;
    QStringList parts_;

    IMPLEMENT_REFCOUNTING(CookieVisitor);
};

class JsspaceCefViewPrivate
{
public:
    explicit JsspaceCefViewPrivate(JsspaceCefView *owner)
        : state(new ViewState(owner))
    {
    }

    CefRefPtr<ViewState> state;
};

JsspaceCefView::JsspaceCefView(QWidget *parent)
    : QWidget(parent)
    , m_impl(std::make_unique<JsspaceCefViewPrivate>(this))
{
    setFocusPolicy(Qt::StrongFocus);
    // 提前创建原生窗口，CEF 浏览器直接挂在它下面渲染。
    setAttribute(Qt::WA_NativeWindow);
    setAutoFillBackground(false);
}

JsspaceCefView::~JsspaceCefView()
{
    startupTrace(QStringLiteral("cef view destructor"));
    closeBrowser();
}

void JsspaceCefView::ensureCreated()
{
    startupTrace(QStringLiteral("cef ensureCreated"));
    ViewState *state = m_impl->state.get();
    if (!state || state->created) {
        return;
    }
    state->created = true;

    const qreal dpr = devicePixelRatioF();
    CefWindowInfo windowInfo;
    windowInfo.SetAsChild(reinterpret_cast<CefWindowHandle>(winId()),
                          CefRect(0, 0, qMax(1, qRound(width() * dpr)),
                                  qMax(1, qRound(height() * dpr))));

    CefBrowserSettings settings;
    const QString initial = state->pendingUrl.isEmpty() ? QStringLiteral("about:blank")
                                                       : state->pendingUrl;

    state->router = CefMessageRouterBrowserSide::Create(CefMessageRouterConfig());
    state->handler.reset(new BridgeHandler(m_impl->state));
    state->router->AddHandler(state->handler.get(), false);

    CefRefPtr<CefDictionaryValue> extraInfo;
    CefBrowserHost::CreateBrowser(windowInfo, new ViewClient(m_impl->state),
                                  CefString(initial.toStdString()), settings, extraInfo,
                                  nullptr);
    startupTrace(QStringLiteral("cef CreateBrowser returned"));
}

void JsspaceCefView::load(const QUrl &url)
{
    ViewState *state = m_impl->state.get();
    if (!state) {
        return;
    }
    const QString target = url.toString();
    state->pendingUrl = target;
    state->url = target;
    state->logicalUrl.clear();
    state->synthetic = false;
    state->loadFailed = false;
    if (state->browser) {
        if (CefRefPtr<CefFrame> frame = state->browser->GetMainFrame()) {
            frame->LoadURL(CefString(target.toStdString()));
        }
    }
}

void JsspaceCefView::loadHtml(const QString &html, const QUrl &baseUrl)
{
    ViewState *state = m_impl->state.get();
    if (!state) {
        return;
    }
    QString page = html;
    const bool hasBase = baseUrl.isValid() && !baseUrl.isEmpty()
                         && baseUrl.scheme() != QStringLiteral("about");
    if (hasBase) {
        const QString tag = QStringLiteral("<base href=\"%1\">")
                                .arg(QString::fromUtf8(baseUrl.toEncoded()));
        const int head = page.indexOf(QStringLiteral("<head"), 0, Qt::CaseInsensitive);
        if (head >= 0) {
            const int end = page.indexOf(QLatin1Char('>'), head);
            if (end >= 0) {
                page.insert(end + 1, tag);
            } else {
                page.prepend(tag);
            }
        } else {
            page.prepend(tag);
        }
    }

    // data: 地址有 2MB 上限，超长快照改用临时文件，避免导航失败。
    const QByteArray encoded = page.toUtf8();
    QString target;
    if (encoded.size() <= 1500000) {
        target = QString::fromLatin1(QByteArray("data:text/html;base64,") + encoded.toBase64());
    } else {
        const QString path =
            QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                .filePath(QStringLiteral("jsspace-cached-page.html"));
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(encoded);
            file.close();
            target = QUrl::fromLocalFile(path).toString();
        } else {
            target = QString::fromLatin1(QByteArray("data:text/html;base64,")
                                         + encoded.toBase64());
        }
    }

    state->pendingUrl = target;
    state->url = target;
    state->loadFailed = false;
    state->synthetic = true;
    state->logicalUrl = hasBase ? baseUrl.toString() : QString();
    if (state->browser) {
        if (CefRefPtr<CefFrame> frame = state->browser->GetMainFrame()) {
            frame->LoadURL(CefString(target.toStdString()));
        }
    }
}

QUrl JsspaceCefView::url() const
{
    const ViewState *state = m_impl->state.get();
    if (!state) {
        return QUrl();
    }
    if (!state->logicalUrl.isEmpty()) {
        return QUrl(state->logicalUrl);
    }
    return QUrl(state->url.isEmpty() ? state->pendingUrl : state->url);
}

QString JsspaceCefView::title() const
{
    const ViewState *state = m_impl->state.get();
    return state ? state->title : QString();
}

bool JsspaceCefView::canGoBack() const
{
    const ViewState *state = m_impl->state.get();
    return state && state->browser && state->browser->CanGoBack();
}

bool JsspaceCefView::canGoForward() const
{
    const ViewState *state = m_impl->state.get();
    return state && state->browser && state->browser->CanGoForward();
}

void JsspaceCefView::back()
{
    ViewState *state = m_impl->state.get();
    if (state && state->browser && state->browser->CanGoBack()) {
        state->browser->GoBack();
    }
}

void JsspaceCefView::forward()
{
    ViewState *state = m_impl->state.get();
    if (state && state->browser && state->browser->CanGoForward()) {
        state->browser->GoForward();
    }
}

void JsspaceCefView::reload()
{
    ViewState *state = m_impl->state.get();
    if (!state || !state->browser) {
        return;
    }
    state->loadFailed = false;
    state->browser->Reload();
}

void JsspaceCefView::runJavaScript(const QString &script,
                            const std::function<void(const QVariant &)> &callback)
{
    ViewState *state = m_impl->state.get();
    if (!state || !state->browser) {
        return;
    }
    CefRefPtr<CefFrame> frame = state->browser->GetMainFrame();
    if (!frame) {
        return;
    }
    if (!callback) {
        frame->ExecuteJavaScript(CefString(script.toStdString()), CefString(), 0);
        return;
    }

    const int id = state->nextEvalId++;
    state->pendingEvals.insert(id, callback);

    // 站点响应头下发了 CSP，且 script-src 不含 'unsafe-eval'，因此页面上下文里
    // 的 eval 会被直接拒绝。这里把脚本当作表达式内联到执行体中（CEF 的
    // ExecuteJavaScript 不受页面 CSP 约束）；调用方传入的都是返回值的表达式，
    // 去掉末尾分号后才能安全放进括号。
    QString expr = script.trimmed();
    while (expr.endsWith(QLatin1Char(';'))) {
        expr.chop(1);
        expr = expr.trimmed();
    }
    const QByteArray idJson = QByteArray::number(id);
    const QString wrapper =
        QStringLiteral("(function(){var __r;try{__r=(") + expr
        + QStringLiteral(
              ");}catch(__err){try{if(typeof window.cefQuery==='function'){"
              "window.cefQuery({request:JSON.stringify({__jsspace:'eval',id:")
        + QString::fromLatin1(idJson)
        + QStringLiteral(
              ",result:null,error:String((__err&&__err.message)||__err)})});}"
              "}catch(__e0){}return;}"
              "try{if(typeof window.cefQuery!=='function'){return;}"
              "var __v;try{__v=JSON.parse(JSON.stringify(__r));}"
              "catch(__x){__v=String(__r);}"
              "window.cefQuery({request:JSON.stringify("
              "{__jsspace:'eval',id:")
        + QString::fromLatin1(idJson)
        + QStringLiteral(",result:__v===undefined?null:__v})});}catch(__e2){}})();");
    frame->ExecuteJavaScript(CefString(wrapper.toStdString()), CefString(), 0);
}

void JsspaceCefView::requestCookieHeader(const QUrl &url,
                                  const std::function<void(const QString &)> &callback)
{
    if (!callback) {
        return;
    }
    CefRefPtr<CefCookieManager> manager = CefCookieManager::GetGlobalManager(nullptr);
    if (!manager) {
        callback(QString());
        return;
    }
    // CefCookieVisitor 的回调在 CEF 的 IO 线程执行，而调用方会操作 Qt 界面与
    // QNetworkAccessManager（都归属主线程）。这里统一切回主线程再回调，
    // 否则右键上传会在跨线程访问界面对象时崩溃。
    // 投递到 qApp 而不是本控件：控件的存活只能在其所属线程上安全判断。
    QPointer<JsspaceCefView> self(this);
    CefRefPtr<CookieVisitor> visitor = new CookieVisitor(
        [self, callback](const QString &cookie) {
            QCoreApplication *app = QCoreApplication::instance();
            if (!app) {
                return;
            }
            QMetaObject::invokeMethod(
                app,
                [self, callback, cookie]() {
                    if (!self) {
                        return;
                    }
                    try {
                        callback(cookie);
                    } catch (const std::exception &error) {
                        startupTrace(QStringLiteral("cookie callback exception: %1")
                                         .arg(QString::fromUtf8(error.what())));
                    } catch (...) {
                        startupTrace(QStringLiteral("cookie callback exception: unknown"));
                    }
                },
                Qt::QueuedConnection);
        });
    // 访问结束（或没有 Cookie、访问被拒绝）后 manager 释放 visitor，由析构函数回调。
    manager->VisitUrlCookies(CefString(url.toString().toStdString()), true, visitor);
}

void JsspaceCefView::copySelection()
{
    if (CefRefPtr<CefFrame> frame = focusedFrame(m_impl->state.get())) {
        frame->Copy();
    }
}

void JsspaceCefView::cutSelection()
{
    if (CefRefPtr<CefFrame> frame = focusedFrame(m_impl->state.get())) {
        frame->Cut();
    }
}

void JsspaceCefView::paste()
{
    if (CefRefPtr<CefFrame> frame = focusedFrame(m_impl->state.get())) {
        frame->Paste();
    }
}

void JsspaceCefView::undo()
{
    if (CefRefPtr<CefFrame> frame = focusedFrame(m_impl->state.get())) {
        frame->Undo();
    }
}

void JsspaceCefView::selectAll()
{
    if (CefRefPtr<CefFrame> frame = focusedFrame(m_impl->state.get())) {
        frame->SelectAll();
    }
}

void JsspaceCefView::setAppFullScreen(bool on)
{
    if (m_impl->state) {
        m_impl->state->appFullscreen = on;
    }
}

void JsspaceCefView::setMiniAppMode(const QUrl &serverOrigin)
{
    // 必须在首次 show/load 之前调用，避免对活跃视图切换信任模型。
    if (m_impl->state->created) {
        return;
    }
    m_impl->state->miniAppMode = true;
    m_impl->state->miniAppOrigin = serverOrigin;
}

void JsspaceCefView::setDownloadPathProvider(
    const std::function<QString(uint, const QString &)> &provider)
{
    if (m_impl->state) {
        m_impl->state->savePathProvider = provider;
    }
}

void JsspaceCefView::closeBrowser()
{
    ViewState *state = m_impl->state.get();
    if (!state) {
        return;
    }
    state->q = nullptr;
    state->pendingEvals.clear();
    state->savePathProvider = nullptr;
    state->closing = true;
    if (state->browser) {
        state->browser->GetHost()->CloseBrowser(true);
        state->browser = nullptr;
        // 在原生父窗口销毁前给 CEF 几轮机会完成浏览器销毁。
        static bool pumping = false;
        if (!pumping) {
            pumping = true;
            for (int i = 0; i < 8; ++i) {
                CefDoMessageLoopWork();
            }
            pumping = false;
        }
    }
}

void JsspaceCefView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    ensureCreated();
    if (m_impl->state) {
        m_impl->state->resizeBrowser();
    }
}

void JsspaceCefView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_impl->state) {
        m_impl->state->resizeBrowser();
    }
}

void JsspaceCefView::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    ViewState *state = m_impl->state.get();
    if (state && state->browser) {
        state->browser->GetHost()->SetFocus(true);
    }
}
