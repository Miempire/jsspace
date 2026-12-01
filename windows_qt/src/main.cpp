#include <QApplication>
#include <QCoreApplication>

#include "main_window.h"

int main(int argc, char *argv[])
{
    // Qt WebEngine 要求共享 OpenGL 上下文，必须在 QApplication 之前设置。
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    QCoreApplication::setOrganizationName(QStringLiteral("JSSpace"));
    QCoreApplication::setApplicationName(QStringLiteral("JSSpace"));

    QApplication app(argc, argv);
    QApplication::setApplicationDisplayName(QStringLiteral("静水空间"));
    // 关闭窗口时隐藏到托盘，程序继续在后台接收通知。
    QApplication::setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.show();

    return app.exec();
}
