#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "cef_app.h"

#include "include/cef_command_line.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"

void JSSpaceCefApp::OnBeforeCommandLineProcessing(
    const CefString &processType,
    CefRefPtr<CefCommandLine> commandLine)
{
    if (!commandLine) {
        return;
    }
    // 渲染/GPU 等子进程继承浏览器进程的命令行，这里只处理浏览器进程。
    if (!processType.empty()) {
        return;
    }

    // 视频自动播放与硬件解码：对齐原 Qt WebEngine 的启动参数。
    if (!commandLine->HasSwitch("autoplay-policy")) {
        commandLine->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
    }
    commandLine->AppendSwitch("ignore-gpu-blocklist");
    commandLine->AppendSwitch("enable-gpu-rasterization");
    commandLine->AppendSwitch("enable-zero-copy");
    commandLine->AppendSwitch("enable-accelerated-video-decode");
    // 非沙箱运行，GPU 进程同样关闭沙箱，避免部分显卡驱动初始化失败。
    commandLine->AppendSwitch("disable-gpu-sandbox");
    commandLine->AppendSwitch("disable-gpu-watchdog");

    // 站内页面会调用第三方与局域网接口，放宽同源/跨域与混合内容限制。
    // 注意：新版 Chromium 要求启用 --disable-web-security 时必须同时指定
    // 非默认的 --user-data-dir，否则会在初始化阶段直接崩溃。
    if (!userDataDir_.empty() && !commandLine->HasSwitch("user-data-dir")) {
        commandLine->AppendSwitchWithValue("user-data-dir", userDataDir_);
    }
    commandLine->AppendSwitch("disable-web-security");
    commandLine->AppendSwitch("disable-site-isolation-trials");
    commandLine->AppendSwitch("allow-running-insecure-content");
    commandLine->AppendSwitchWithValue(
        "disable-features",
        "IsolateOrigins,site-per-process,BlockInsecurePrivateNetworkRequests,"
        "PrivateNetworkAccessSendPreflights,PrivateNetworkAccessRespectPreflightResults");
}

bool JSSpaceCefApp::OnAlreadyRunningAppRelaunch(
    CefRefPtr<CefCommandLine> commandLine,
    const CefString &currentDirectory)
{
    (void)currentDirectory;
    // 运行中的实例收到「再次启动」的请求：把新进程的完整命令行交给主窗口，
    // 既用于唤醒窗口，也用于处理资源管理器右键传来的 --shell-action。
    if (relaunchHandler_) {
        const std::string raw =
            commandLine ? commandLine->GetCommandLineString().ToString() : std::string();
        relaunchHandler_(raw);
        return true;
    }
    return false;
}

void JSSpaceCefApp::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                     CefRefPtr<CefFrame> frame,
                                     CefRefPtr<CefV8Context> context)
{
    if (!rendererRouter_) {
        // 浏览器进程与渲染进程必须使用同一套配置，这里都用默认的 cefQuery。
        rendererRouter_ = CefMessageRouterRendererSide::Create(CefMessageRouterConfig());
    }
    if (rendererRouter_) {
        rendererRouter_->OnContextCreated(browser, frame, context);
    }
}

void JSSpaceCefApp::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefRefPtr<CefV8Context> context)
{
    if (rendererRouter_) {
        rendererRouter_->OnContextReleased(browser, frame, context);
    }
}

bool JSSpaceCefApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                             CefRefPtr<CefFrame> frame,
                                             CefProcessId sourceProcess,
                                             CefRefPtr<CefProcessMessage> message)
{
    if (rendererRouter_) {
        return rendererRouter_->OnProcessMessageReceived(browser, frame, sourceProcess, message);
    }
    return false;
}
