#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include "proxy_node.h"

/// 解析结果：成功的节点 + 每条失败记录的原因。
struct ProxyParseResult
{
    QList<ProxyNode> nodes;
    QStringList errors;

    bool ok() const { return !nodes.isEmpty(); }
    QString errorSummary() const { return errors.join(QLatin1Char('\n')); }
};

/// 解析单条分享链接：vmess / vless / trojan / ss / socks / http(s)。
/// 失败时返回无效节点，并通过 error 给出原因。
ProxyNode parseProxyLink(const QString &link, QString *error = nullptr);

/// 解析一段可能包含多条链接的文本（每行一条，# 开头的整行视为注释）。
ProxyParseResult parseProxyLinks(const QString &text);

/// 解析订阅原始内容：
///  - 整段 Base64（最常见）；
///  - 明文多行链接；
///  - 本程序导出的 {"nodes": [...]} JSON。
ProxyParseResult parseSubscriptionPayload(const QByteArray &payload);

/// 把节点还原成分享链接，便于导出或分享给其它客户端。
QString nodeToLink(const ProxyNode &node);

/// 容忍换行/缺失填充的 Base64 解码（同时支持 URL-Safe 变体）。
QByteArray decodeBase64Loose(const QString &text);

/// 标准 Base64 编码（带填充，便于直接写进链接）。
QString encodeBase64Loose(const QByteArray &bytes);

/// 从分享链接里推断节点显示名（# 后的片段，已做百分号解码）。
QString linkFragmentName(const QString &link);
