#pragma once

#include <QDateTime>
#include <QString>

/// 一条「谁访问了哪里、走了哪条出站」的访问记录。
///
/// 数据来源是内核 stdout 里的 access 日志，形如：
///   from 127.0.0.1:58713 accepted http://www.baidu.com/ [mixed-in >> proxy]
///   from DNS accepted udp:223.5.5.5:53 [dns-in -> direct]
/// 解析成结构体后，界面就能像 v2rayN 那样一行一条地展示。
struct XrayAccessEvent
{
    QDateTime time;
    QString source;      ///< 发起方，通常是 127.0.0.1:端口；内核自身解析显示 DNS
    QString destination; ///< 目标，已归一化成 host:port
    QString network;     ///< tcp / udp
    QString inbound;     ///< 入站 tag，例如 mixed-in / dns-in
    QString outbound;    ///< 出站 tag：proxy / direct / block
};

/// 解析一行内核日志；不是访问日志时返回 false（调用方按普通日志处理）。
bool parseXrayAccessLine(const QString &line, XrayAccessEvent *event);

/// 把出站 tag 翻译成人话：proxy 会把当前节点名带出来。
QString describeOutbound(const QString &outbound, const QString &activeNodeName);
