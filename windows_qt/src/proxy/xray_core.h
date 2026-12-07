#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include "proxy_node.h"

class QProcess;

/// Xray 内核封装。
///
/// 三件事：
///  1. 依据当前系统架构挑选匹配的内核（x64 / arm64），两者都随安装包分发；
///  2. 把节点 + 设置翻译成 Xray 的 JSON 配置；
///  3. 以子进程方式启动/停止内核，并把日志逐行抛给界面。
class XrayCore : public QObject
{
    Q_OBJECT

public:
    explicit XrayCore(QObject *parent = nullptr);
    ~XrayCore() override;

    /// 当前进程应使用的内核架构目录名：x64 或 arm64。
    static QString targetArchitecture();
    /// 内核所在目录；找不到返回空字符串。
    static QString resolveCoreDir();
    /// 内核可执行文件路径；找不到返回空字符串。
    static QString resolveCorePath();
    /// 配置文件与运行日志的存放目录（%AppData%/JSSpace/proxy）。
    static QString dataDir();

    /// 生成完整配置（UTF-8 JSON，不含 BOM）。失败时返回空并写入 error。
    static QByteArray buildConfig(const ProxyNode &node, const ProxySettings &settings,
                                  QString *error);

    bool start(const ProxyNode &node, const ProxySettings &settings, QString *error);
    void stop();

    bool isRunning() const;
    qint64 processId() const { return m_pid; }
    QString lastConfigPath() const { return m_configPath; }
    /// 读取内核版本（结果会缓存，失败返回空）。
    QString versionText();
    /// 内核文件被替换后清掉版本缓存。
    void clearVersionCache() { m_versionCache.clear(); }

signals:
    void logLine(const QString &line);
    void started();
    void stopped(int exitCode, const QString &reason);
    void failed(const QString &message);

private:
    void drainOutput(bool standardError);
    void handleFinished(int exitCode, int exitStatus);

    QProcess *m_process = nullptr;
    QString m_configPath;
    QString m_versionCache;
    QString m_lastErrorLine;
    bool m_starting = false;
    bool m_failedDuringStart = false;
    QString m_startMessage;
    qint64 m_pid = 0;
    bool m_stopping = false;
};
