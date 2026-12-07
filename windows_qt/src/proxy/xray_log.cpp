#include "xray_log.h"

#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace {

/// 把内核打印的目标归一化成 host:port。
/// 可能出现的形态：http://host/path、https://host:443/x、tcp:host:port、
/// udp:1.1.1.1:53、//host:443（CONNECT）以及直接的 host:port。
QString normalizeDestination(const QString &raw, QString *network)
{
    QString text = raw.trimmed();
    if (network) {
        network->clear();
    }

    if (text.startsWith(QLatin1String("http://")) || text.startsWith(QLatin1String("https://"))) {
        const bool secure = text.startsWith(QLatin1String("https://"));
        const QUrl url(text);
        if (network) {
            *network = QStringLiteral("tcp");
        }
        QString host = url.host();
        int port = url.port();
        if (port <= 0) {
            port = secure ? 443 : 80;
        }
        if (host.isEmpty()) {
            return text;
        }
        return QStringLiteral("%1:%2").arg(host).arg(port);
    }

    if (text.startsWith(QLatin1String("tcp:"))) {
        if (network) {
            *network = QStringLiteral("tcp");
        }
        text = text.mid(4);
    } else if (text.startsWith(QLatin1String("udp:"))) {
        if (network) {
            *network = QStringLiteral("udp");
        }
        text = text.mid(4);
    } else if (text.startsWith(QLatin1String("//"))) {
        if (network) {
            *network = QStringLiteral("tcp");
        }
        text = text.mid(2);
    }
    return text;
}

} // namespace

bool parseXrayAccessLine(const QString &line, XrayAccessEvent *event)
{
    if (!event) {
        return false;
    }
    const QString trimmed = line.trimmed();
    if (!trimmed.contains(QLatin1String("accepted"))) {
        return false;
    }

    // 时间戳可选（个别版本不打时间），有就解析前 19 个字符；
    // 之后的微秒部分直接丢掉，只保留到秒。
    QString payload = trimmed;
    QDateTime stamp = QDateTime::currentDateTime();
    static const QRegularExpression stampPattern(
        QStringLiteral(R"(^(\d{4}/\d{2}/\d{2} \d{2}:\d{2}:\d{2})(?:\.\d+)?\s+)"));
    const auto stampMatch = stampPattern.match(payload);
    if (stampMatch.hasMatch()) {
        const QDateTime parsed = QDateTime::fromString(stampMatch.captured(1),
                                                       QStringLiteral("yyyy/MM/dd HH:mm:ss"));
        if (parsed.isValid()) {
            stamp = parsed;
        }
        payload = payload.mid(stampMatch.capturedLength()).trimmed();
    }

    static const QRegularExpression body(
        QStringLiteral(R"(^from\s+(.+?)\s+accepted\s+(.+?)\s+\[([^\]]+)\]\s*$)"));
    const auto match = body.match(payload);
    if (!match.hasMatch()) {
        return false;
    }

    QString network;
    const QString destination = normalizeDestination(match.captured(2), &network);

    const QString tags = match.captured(3);
    static const QRegularExpression separator(QStringLiteral("\\s*(?:>>|->)\\s*"));
    const QStringList parts = tags.split(separator, Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return false;
    }

    event->time = stamp;
    event->source = match.captured(1).trimmed();
    event->destination = destination;
    event->network = network;
    event->inbound = parts.value(0).trimmed();
    event->outbound = parts.value(1).trimmed();
    if (event->outbound.isEmpty()) {
        event->outbound = tags.trimmed();
    }
    return true;
}

QString describeOutbound(const QString &outbound, const QString &activeNodeName)
{
    if (outbound == QStringLiteral("proxy")) {
        return activeNodeName.isEmpty() ? QStringLiteral("代理") : activeNodeName;
    }
    if (outbound == QStringLiteral("direct")) {
        return QStringLiteral("直连");
    }
    if (outbound == QStringLiteral("block")) {
        return QStringLiteral("拦截");
    }
    return outbound;
}
