#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QString>

/// 启动阶段诊断日志：CEF 初始化或页面加载过程中崩溃时，用它定位最后执行的步骤。
/// 写入 %LOCALAPPDATA%\JSSpace\JSSpace\startup.log，带时间与进程号。
inline void startupTrace(const QString &message)
{
    const QString dir =
        qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/JSSpace/JSSpace");
    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/startup.log"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }
    file.write(QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8());
    file.write(" [");
    file.write(QByteArray::number(static_cast<qlonglong>(QCoreApplication::applicationPid())));
    file.write("] ");
    file.write(message.toUtf8());
    file.write("\n");
}
