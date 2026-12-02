#include <QApplication>
#include <QCoreApplication>
#include <QStyleFactory>

#include "main_window.h"

int main(int argc, char *argv[])
{
    // Qt WebEngine 要求共享 OpenGL 上下文，必须在 QApplication 之前设置。
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    QCoreApplication::setOrganizationName(QStringLiteral("JSSpace"));
    QCoreApplication::setApplicationName(QStringLiteral("JSSpace"));

    // 视频与 3D 兼容：启用 GPU 光栅化、硬件解码，并允许自动播放。
    QByteArray chromium = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    if (!chromium.contains("--ignore-gpu-blocklist")) {
        chromium += " --ignore-gpu-blocklist --enable-gpu-rasterization --enable-zero-copy"
                    " --enable-accelerated-video-decode"
                    " --autoplay-policy=no-user-gesture-required";
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", chromium.trimmed());
    }

    QApplication app(argc, argv);
    // Fusion 样式对自定义样式表支持最完整，保证圆角与配色一致。
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setApplicationDisplayName(QStringLiteral("静水空间"));
    // 关闭窗口时隐藏到托盘，程序继续在后台接收通知。
    QApplication::setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.show();

    return app.exec();
}
