#include "crash_handler.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>

#ifdef Q_OS_WIN
// CaptureStackBackTrace 需要 Vista+ 的 winbase 声明。
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

QString localAppDataDir()
{
    QString base = qEnvironmentVariable("LOCALAPPDATA");
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/AppData/Local");
    }
    const QString dir = base + QStringLiteral("/JSSpace");
    QDir().mkpath(dir);
    return dir;
}

QString crashFilePath()
{
    return localAppDataDir() + QStringLiteral("/crash.txt");
}

/// 异常码翻译成人话，常见几个足够定位方向。
QString describeCode(DWORD code)
{
    switch (code) {
    case 0xC0000005:
        return QStringLiteral("ACCESS_VIOLATION（读写非法地址）");
    case 0xC000001D:
        return QStringLiteral("ILLEGAL_INSTRUCTION");
    case 0xC0000094:
        return QStringLiteral("INT_DIVIDE_BY_ZERO");
    case 0xC00000FD:
        return QStringLiteral("STACK_OVERFLOW");
    case 0xC0000374:
        return QStringLiteral("HEAP_CORRUPTION");
    case 0xC0000409:
        return QStringLiteral("STACK_BUFFER_OVERRUN（/GS 或 __fastfail）");
    case 0x80000003:
        return QStringLiteral("BREAKPOINT");
    case 0xC0000006:
        return QStringLiteral("IN_PAGE_ERROR（内存映射读取失败）");
    default:
        return QStringLiteral("0x%1").arg(code, 8, 16, QLatin1Char('0'));
    }
}

#ifdef Q_OS_WIN
QString describeAddress(void *address)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || !info.AllocationBase) {
        return QStringLiteral("0x%1 (未知模块)")
            .arg(reinterpret_cast<quintptr>(address), 0, 16);
    }
    auto module = static_cast<HMODULE>(info.AllocationBase);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    const quintptr offset = reinterpret_cast<quintptr>(address)
                            - reinterpret_cast<quintptr>(module);
    return QStringLiteral("%1+0x%2")
        .arg(QString::fromWCharArray(path),
             QString::number(offset, 16));
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS *info)
{
    QStringList lines;
    lines << QStringLiteral("== JSSpace crash ==")
          << QStringLiteral("time: %1")
                 .arg(QDateTime::currentDateTime().toString(Qt::ISODate));

    if (info && info->ExceptionRecord) {
        const EXCEPTION_RECORD *record = info->ExceptionRecord;
        lines << QStringLiteral("code: %1").arg(describeCode(record->ExceptionCode))
              << QStringLiteral("flags: 0x%1").arg(record->ExceptionFlags, 0, 16)
              << QStringLiteral("address: %1")
                     .arg(describeAddress(record->ExceptionAddress));
        if (record->NumberParameters > 0) {
            QStringList params;
            for (DWORD i = 0; i < record->NumberParameters && i < 4; ++i) {
                params << QStringLiteral("0x%1")
                              .arg(static_cast<quintptr>(record->ExceptionInformation[i]), 0, 16);
            }
            lines << QStringLiteral("parameters: %1").arg(params.join(QStringLiteral(", ")));
        }
    }

    void *frames[32] = {};
    const USHORT count = CaptureStackBackTrace(0, 32, frames, nullptr);
    lines << QStringLiteral("stack(%1):").arg(count);
    for (USHORT i = 0; i < count; ++i) {
        lines << QStringLiteral("  #%1 %2").arg(i).arg(describeAddress(frames[i]));
    }

    QFile file(crashFilePath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(lines.join(QLatin1Char('\n')).toUtf8());
        file.close();
    }
    // 让系统按未处理异常收尾，不再弹「程序已停止工作」之外的额外对话框。
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

} // namespace

void installCrashHandler()
{
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter(crashFilter);
#endif
}

QString crashLogDir()
{
    return localAppDataDir();
}
