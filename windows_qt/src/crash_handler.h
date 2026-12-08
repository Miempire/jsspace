#pragma once

#include <QString>

/// 安装进程级「未处理异常」过滤器。
///
/// Live2D / OpenGL 的崩溃基本是访问冲突（0xC0000005），C++ 异常接不住，
/// 进程会直接没了。这里在崩溃瞬间把异常码、出错模块与调用栈地址写进
/// %LOCALAPPDATA%\JSSpace\crash.txt，至少能判断是哪个模块炸的。
void installCrashHandler();

/// 排查日志目录（%LOCALAPPDATA%\JSSpace），crash.txt 与 live2d.log 都在这里。
QString crashLogDir();
