#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "cef_app.h"

#include "include/cef_command_line.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"

#include <cstdlib>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <string>

namespace {

/// 是否需要强制软件渲染。
///
/// 触发方式有两种：环境变量 JSSPACE_CEF_SOFTWARE（手工排查用），以及客户端检测到
/// WebGL 不可用后写入的标记文件（%LOCALAPPDATA%\JSSpace\JSSpace\gpu-software.flag）。
/// 标记文件保存写入时的 Unix 时间戳，默认只保留 7 天；旧版本写入的内容 "1" 会
/// 在本次启动时清理并重新尝试硬件加速，避免一次临时 GPU 故障永久锁死软件渲染。
bool softwareRenderingRequested()
{
    if (std::getenv("JSSPACE_CEF_SOFTWARE") != nullptr) {
        return true;
    }
    const char *localAppData = std::getenv("LOCALAPPDATA");
    if (localAppData == nullptr) {
        return false;
    }
    const std::string flagPath =
        std::string(localAppData) + "\\JSSpace\\JSSpace\\gpu-software.flag";
    std::ifstream flag(flagPath);
    if (!flag.good()) {
        return false;
    }
    std::string content;
    std::getline(flag, content);
    flag.close();
    const long long written = std::atoll(content.c_str());
    const long long now = static_cast<long long>(std::time(nullptr));
    const long long ttlSeconds = 7LL * 24 * 60 * 60;
    if (written > 0 && now - written < ttlSeconds) {
        return true;
    }
    // 旧格式 "1" 或过期标记：删除后本次按硬件加速启动；若 WebGL 仍失败，
    // 页面自检会重新写入新的时间戳标记。
    std::remove(flagPath.c_str());
    return false;
}

} // namespace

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
    // 显式打开硬件加速相关的渲染路径：GPU 光栅化与硬件视频解码。
    // 注意不要加 force-high-performance-gpu / enable-zero-copy：多显卡机器上
    // 存在虚拟显示器（GameViewer、模拟器等）时，这两个开关会让 Chromium 选中
    // 不可用的适配器或触发驱动路径异常，WebGL 上下文直接创建失败。
    const bool software = softwareRenderingRequested();
    if (!software) {
        // Windows 上存在多个虚拟显示适配器（GameViewer / MuMu / 虚拟显示器等）时，
        // 默认 D3D11 后端可能在 GPU 进程创建共享上下文时崩溃并退回 SwiftShader。
        // 优先使用 ANGLE OpenGL 后端走真实显卡；失败时仍由页面自检写入软件回退标记。
        commandLine->AppendSwitchWithValue("use-angle", "gl");
        commandLine->AppendSwitch("enable-gpu-rasterization");
        commandLine->AppendSwitch("enable-accelerated-video-decode");
    }

    // GPU 进程在部分虚拟机/老驱动上会在初始化阶段反复崩溃，而 Chromium 的媒体
    // 服务跑在 GPU 进程里，会连带导致网页内视频无法起播。多虚拟显示适配器环境
    // 曾导致默认 D3D11 后端在 GPU 进程创建共享上下文时崩溃；这里在非软件模式下
    // 使用 ANGLE OpenGL 后端。非沙箱运行，GPU 进程同样关闭沙箱，避免部分显卡驱动初始化失败。
    commandLine->AppendSwitch("disable-gpu-sandbox");
    commandLine->AppendSwitch("disable-gpu-watchdog");
    // Chromium 138+ 移除了 WebGL 的 SwiftShader 自动回退：没有可用 GPU 时
    // WebGL 上下文创建会直接失败。站内 3D/游戏页面需要 WebGL，显式允许
    // 软件渲染作为兜底（仅在硬件加速不可用时才生效）。
    commandLine->AppendSwitch("enable-unsafe-swiftshader");
    // 个别虚拟机/远程桌面/老驱动机器若出现花屏或闪退，可设置环境变量
    // JSSPACE_CEF_SOFTWARE=1 强制回到软件渲染；客户端检测到 WebGL 不可用时
    // 也会自动写入标记文件，下次启动直接走 SwiftShader。
    if (software) {
        commandLine->AppendSwitchWithValue("use-gl", "angle");
        commandLine->AppendSwitchWithValue("use-angle", "swiftshader");
    }

    // 窗口失焦/被遮挡时 Chromium 默认会降频甚至暂停渲染，
    // 桌宠、通知和音乐动画会因此卡顿，这里全部关闭后台节流。
    commandLine->AppendSwitch("disable-background-timer-throttling");
    commandLine->AppendSwitch("disable-renderer-backgrounding");
    commandLine->AppendSwitch("disable-backgrounding-occluded-windows");

    // 站内页面会调用第三方与局域网接口，放宽同源/跨域与混合内容限制。
    // 注意：新版 Chromium 要求启用 --disable-web-security 时必须同时指定
    // 非默认的 --user-data-dir。该开关由 CEF 依据 root_cache_path 自动追加，
    // 这里不能再自行添加，否则会出现两个取值不一致的 --user-data-dir。
    commandLine->AppendSwitch("disable-web-security");
    commandLine->AppendSwitch("disable-site-isolation-trials");
    commandLine->AppendSwitch("allow-running-insecure-content");

    // CEF 会在 --disable-features 中预先放入一批「初始化阶段会导致崩溃」的特性，
    // 其中包含 GlicActorUi（CEF issue #3982：Chrome 的 Actor UI 在嵌入场景下
    // 会拿到空 WebContents 并在创建浏览器时崩溃）。Chromium 对同名开关是
    // 后写覆盖先写，直接 AppendSwitchWithValue 会把这整份名单冲掉，因此必须
    // 读取现有值后追加，并显式保留 GlicActorUi 等关键项。
    std::string disableFeatures;
    if (commandLine->HasSwitch("disable-features")) {
        disableFeatures = commandLine->GetSwitchValue("disable-features").ToString();
    }
    if (!disableFeatures.empty()) {
        disableFeatures += ",";
    }
    disableFeatures +=
        "IsolateOrigins,site-per-process,BlockInsecurePrivateNetworkRequests,"
        "PrivateNetworkAccessSendPreflights,PrivateNetworkAccessRespectPreflightResults,"
        "GlicActorUi,AutofillActorMode,CalculateNativeWinOcclusion";
    commandLine->AppendSwitchWithValue("disable-features", disableFeatures);

    // 页面滚动条统一交给 Chromium 的覆盖式滚动条绘制：不占布局宽度、细窄半透明、悬停才显形，
    // 避免默认的粗灰 Windows 滚动条；站点页面自带 ::-webkit-scrollbar 样式时以页面样式为准。
    // 同样先读取已有的 enable-features 再追加，避免冲掉 CEF 预设的特性开关。
    std::string enableFeatures;
    if (commandLine->HasSwitch("enable-features")) {
        enableFeatures = commandLine->GetSwitchValue("enable-features").ToString();
    }
    auto appendFeature = [&enableFeatures](const char *feature) {
        const std::string wrapped = "," + enableFeatures + ",";
        if (wrapped.find(std::string(",") + feature + ",") == std::string::npos) {
            if (!enableFeatures.empty()) {
                enableFeatures += ",";
            }
            enableFeatures += feature;
        }
    };
    appendFeature("OverlayScrollbar");
    commandLine->AppendSwitchWithValue("enable-features", enableFeatures);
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
