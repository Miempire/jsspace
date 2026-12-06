#pragma once

#include <functional>
#include <string>

#include "include/cef_app.h"
#include "include/wrapper/cef_message_router.h"

/// CEF 进程级应用：浏览器进程里的命令行开关，渲染进程里的查询路由。
///
/// 同一个对象既传给 CefExecuteProcess 也传给 CefInitialize：
/// - 浏览器进程调用 OnBeforeCommandLineProcessing 追加 Chromium 开关；
/// - 渲染进程通过 GetRenderProcessHandler 注册 CefMessageRouterRendererSide，
///   让网页里的 window.cefQuery 能回到浏览器进程。
class JSSpaceCefApp : public CefApp,
                      public CefRenderProcessHandler,
                      public CefBrowserProcessHandler
{
public:
    // ---- CefApp ----
    void OnBeforeCommandLineProcessing(
        const CefString &processType,
        CefRefPtr<CefCommandLine> commandLine) override;
    CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }

    // ---- CefBrowserProcessHandler ----
    /// 同一缓存目录只允许一个实例：再次启动时由已在运行的实例调用这里，
    /// 把主窗口重新唤到前台（默认行为会新建一个 Chrome 窗口，不适用本程序）。
    bool OnAlreadyRunningAppRelaunch(
        CefRefPtr<CefCommandLine> commandLine,
        const CefString &currentDirectory) override;

    void setRelaunchHandler(std::function<void(const std::string &commandLine)> handler)
    {
        relaunchHandler_ = std::move(handler);
    }

    /// 浏览器进程的 user-data-dir。新版 Chromium 在校验 --disable-web-security 时
    /// 要求命令行里必须有非默认的 --user-data-dir，否则会直接崩溃在 libcef 内。
    void setUserDataDir(const std::string &dir) { userDataDir_ = dir; }

    // ---- CefRenderProcessHandler ----
    void OnContextCreated(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefV8Context> context) override;
    void OnContextReleased(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefV8Context> context) override;
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefProcessId sourceProcess,
                                  CefRefPtr<CefProcessMessage> message) override;

private:
    CefRefPtr<CefMessageRouterRendererSide> rendererRouter_;
    std::function<void(const std::string &)> relaunchHandler_;
    std::string userDataDir_;

    IMPLEMENT_REFCOUNTING(JSSpaceCefApp);
};
