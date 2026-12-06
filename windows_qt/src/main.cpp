#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QStyleFactory>
#include <QTimer>

#include <string>

#include "cef_app.h"
#include "main_window.h"
#include "shell_integration.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <wchar.h>
#endif

namespace {

constexpr char kUserAgent[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/158.0.0.0 Safari/537.36 JSSpaceClient/1.6.4";

/// 启动阶段诊断日志：CEF 初始化期间崩溃时，靠它定位停在哪一步。
void startupTrace(const QString &message)
{
    const QString dir =
        qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/JSSpace/JSSpace");
    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/startup.log"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        file.write(QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8());
        file.write(" ");
        file.write(message.toUtf8());
        file.write("\n");
    }
}

/// 单实例的本地套接字名，按用户区分，避免同一台机器上的不同用户互相阻挡。
QString instanceName()
{
    return QStringLiteral("JSSpaceClient-%1").arg(qEnvironmentVariable("USERNAME"));
}

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // 安装/卸载时由安装程序调用，只处理右键菜单，不启动客户端。
    if (wcsstr(GetCommandLineW(), L"--remove-shell-integration") != nullptr) {
        ShellIntegration::remove();
        return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--install-shell-integration") != nullptr) {
        ShellIntegration::install();
        return 0;
    }
#endif

    // CEF 子进程（渲染进程/GPU 进程等）复用同一个可执行文件：
    // 必须在 Qt 初始化之前处理，避免无谓地启动图形界面。
#ifdef Q_OS_WIN
    const HINSTANCE instance = GetModuleHandle(nullptr);
    CefMainArgs mainArgs(instance);
#else
    CefMainArgs mainArgs(argc, argv);
#endif
    CefRefPtr<JSSpaceCefApp> cefApp = new JSSpaceCefApp();
    startupTrace(QStringLiteral("before CefExecuteProcess"));
    const int processCode = CefExecuteProcess(mainArgs, cefApp, nullptr);
    startupTrace(QStringLiteral("after CefExecuteProcess code=%1").arg(processCode));
    if (processCode >= 0) {
        return processCode;
    }

    QCoreApplication::setOrganizationName(QStringLiteral("JSSpace"));
    QCoreApplication::setApplicationName(QStringLiteral("JSSpace"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1.6.4"));

    QApplication app(argc, argv);
    // Fusion 样式对自定义样式表支持最完整，保证圆角与配色一致。
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setApplicationDisplayName(QStringLiteral("静水空间"));
    // 关闭窗口时隐藏到托盘，程序继续在后台接收通知。
    QApplication::setQuitOnLastWindowClosed(false);

    // ---- 单实例 ----
    // 已有实例在运行时，把本次命令行（可能带右键菜单动作）转发给它并退出。
    // 这样双击、右键菜单都不会启动第二个客户端。
    QLocalSocket instanceSocket;
    instanceSocket.connectToServer(instanceName());
    if (instanceSocket.waitForConnected(300)) {
        const QByteArray payload =
            QCoreApplication::arguments().join(QLatin1Char('\n')).toUtf8();
        instanceSocket.write(payload);
        instanceSocket.flush();
        instanceSocket.waitForBytesWritten(500);
        instanceSocket.disconnectFromServer();
        return 0;
    }

    QLocalServer instanceServer;
    instanceServer.listen(instanceName()); // 失败时由 CEF 的单实例机制兜底

    // 写入资源管理器右键菜单（旧版菜单）；Win11 新版菜单由 MSIX 包提供。
    ShellIntegration::install();

    // 浏览器缓存/登录态放在用户数据目录，保证 Cookie 持久化。
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dataDir);
    const std::string cachePath = (dataDir + QStringLiteral("/cef")).toStdString();
    cefApp->setUserDataDir(cachePath);

    CefSettings settings;
    settings.no_sandbox = 1;
    // 不使用 CEF 自带的阻塞消息循环，由下面的 QTimer 驱动。
    settings.external_message_pump = 1;
    settings.persist_session_cookies = 1;
    settings.log_severity = LOGSEVERITY_INFO;
    // 与客户端深色背景一致，避免首帧闪白。
    settings.background_color = 0xFF0B1220;
    CefString(&settings.log_file).FromString((dataDir + QStringLiteral("/cef.log")).toStdString());
    // cache_path 必须是 root_cache_path 的子目录，两者不能指向同一层。
    CefString(&settings.cache_path).FromString(cachePath);
    CefString(&settings.root_cache_path).FromString(dataDir.toStdString());
    CefString(&settings.locale).FromString(std::string("zh-CN"));
    CefString(&settings.user_agent).FromString(std::string(kUserAgent));

    startupTrace(QStringLiteral("before CefInitialize"));
    const bool cefReady = CefInitialize(mainArgs, settings, cefApp, nullptr);
    startupTrace(QStringLiteral("after CefInitialize ok=%1").arg(cefReady));
    if (!cefReady) {
        // 同一缓存目录只允许一个实例：再次启动时 CEF 会把参数转交给已在运行的
        // 实例并让本进程提前退出，这里安静结束，不要弹出错误提示。
        return 0;
    }

    // 把 CEF 的消息循环挂到 Qt 事件循环上。
    // 对话框等嵌套事件循环会再次触发本定时器，用标志位避免重入 CefDoMessageLoopWork。
    QTimer cefPump;
    cefPump.setInterval(8);
    QObject::connect(&cefPump, &QTimer::timeout, []() {
        static bool pumping = false;
        if (pumping) {
            return;
        }
        pumping = true;
        CefDoMessageLoopWork();
        pumping = false;
    });
    cefPump.start();

    int code = 0;
    {
        startupTrace(QStringLiteral("before MainWindow"));
        MainWindow window;
        startupTrace(QStringLiteral("after MainWindow"));

        // 第二个实例通过本地套接字把命令行转交过来：唤醒窗口并执行右键菜单动作。
        QObject::connect(&instanceServer, &QLocalServer::newConnection, &window,
                         [&instanceServer, &window]() {
            while (QLocalSocket *socket = instanceServer.nextPendingConnection()) {
                QObject::connect(socket, &QLocalSocket::disconnected, socket,
                                 &QObject::deleteLater);
                QByteArray payload = socket->readAll();
                if (payload.isEmpty() && socket->waitForReadyRead(300)) {
                    payload = socket->readAll();
                }
                const QStringList args = QString::fromUtf8(payload).split(
                    QLatin1Char('\n'), Qt::SkipEmptyParts);
                window.showNormal();
                window.raise();
                window.activateWindow();
                if (args.size() > 1) {
                    window.showShellAction(args);
                }
                socket->disconnectFromServer();
            }
        });

        // 用户再次双击启动时，由运行中的实例把窗口唤到前台；
        // 同时处理资源管理器右键传来的 --shell-action。
        // 用 QPointer 防止退出阶段仍有排队的回调访问已销毁的窗口。
        const QPointer<MainWindow> windowGuard(&window);
        cefApp->setRelaunchHandler([windowGuard](const std::string &raw) {
            if (!windowGuard) {
                return;
            }
            const QStringList args = QProcess::splitCommand(QString::fromStdString(raw));
            QMetaObject::invokeMethod(
                windowGuard.data(),
                [windowGuard, args]() {
                    if (!windowGuard) {
                        return;
                    }
                    windowGuard->show();
                    windowGuard->raise();
                    windowGuard->activateWindow();
                    windowGuard->showShellAction(args);
                },
                Qt::QueuedConnection);
        });
        // 开机自启时附带 --tray，登录后只驻留托盘，不弹出主窗口。
        if (!QCoreApplication::arguments().contains(QStringLiteral("--tray"))) {
            window.show();
        }

        // 冷启动时也可能带着右键菜单参数，等窗口创建完成后再执行。
        const QStringList startupArgs = QCoreApplication::arguments();
        QTimer::singleShot(0, &window,
                           [&window, startupArgs]() { window.showShellAction(startupArgs); });
        code = app.exec();
        // 退出时先解除回调用，避免浏览器销毁期间再次触发窗口操作。
        cefApp->setRelaunchHandler(nullptr);
        instanceServer.close();
        // 窗口在这里析构，浏览器随之关闭。
    }

    cefPump.stop();
    // 给 CEF 几轮机会完成浏览器销毁的收尾，再退出内核。
    for (int i = 0; i < 30; ++i) {
        QCoreApplication::processEvents();
        CefDoMessageLoopWork();
    }
    CefShutdown();
    return code;
}
