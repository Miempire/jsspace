#include "resumable_download.h"

#include <QFile>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <algorithm>

namespace {

constexpr int kTransferTimeoutMs = 30000;

}

ResumableDownload::ResumableDownload(QObject *parent)
    : QObject(parent)
{
}

void ResumableDownload::start(const QUrl &url, const QString &path, const QString &cookie)
{
    m_url = url;
    m_path = path;
    m_cookie = cookie.toUtf8();

    QNetworkRequest request(m_url);
    if (!m_cookie.isEmpty()) {
        request.setRawHeader("Cookie", m_cookie);
    }
    // 禁用压缩，避免 Content-Length 与 Range 偏移对不上。
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("Range", "bytes=0-0");
    request.setTransferTimeout(kTransferTimeoutMs);

    m_probe = m_net.get(request);
    connect(m_probe, &QNetworkReply::metaDataChanged, this, [this]() { handleProbe(); });
    connect(m_probe, &QNetworkReply::finished, this, [this]() {
        if (m_probeHandled) {
            return;
        }
        // 探测阶段就断流：直接退回单流重试。
        m_probeHandled = true;
        cleanupProbe();
        startPlain();
    });
}

void ResumableDownload::cleanupProbe()
{
    if (!m_probe) {
        return;
    }
    m_probe->disconnect(this);
    m_probe->deleteLater();
    m_probe = nullptr;
}

void ResumableDownload::handleProbe()
{
    if (m_probeHandled || !m_probe) {
        return;
    }
    m_probeHandled = true;

    const int status =
        m_probe->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray type =
        m_probe->header(QNetworkRequest::ContentTypeHeader).toByteArray().toLower();
    if (type.contains("text/html")) {
        cleanupProbe();
        fail(QStringLiteral("登录状态已失效，请重新登录后再试"));
        return;
    }
    if (status == 206) {
        const QByteArray range = m_probe->rawHeader("Content-Range");
        const int slash = range.lastIndexOf('/');
        if (slash > 0) {
            m_total = range.mid(slash + 1).trimmed().toLongLong();
        }
        m_ranged = m_total > kMinSegment;
    } else if (status == 200) {
        m_total = m_probe->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        m_ranged = false;
    }
    m_probe->abort();
    cleanupProbe();

    if (m_ranged && m_total > kMinSegment) {
        startSegments();
    } else {
        startPlain();
    }
}

void ResumableDownload::startSegments()
{
    int count = static_cast<int>((m_total + kMinSegment - 1) / kMinSegment);
    count = std::clamp(count, 1, kMaxSegments);
    const qint64 per = (m_total + count - 1) / count;

    m_replies.assign(count, nullptr);
    m_starts.resize(count);
    m_positions.resize(count);
    m_ends.resize(count);
    m_attempts.fill(0, count);
    m_done.fill(false, count);
    for (int i = 0; i < count; ++i) {
        m_starts[i] = i * per;
        m_positions[i] = i * per;
        m_ends[i] = std::min(m_total - 1, (i + 1) * per - 1);
    }

    if (!m_file) {
        m_file = new QFile(m_path + QStringLiteral(".downloading"), this);
    }
    if (m_file->isOpen()) {
        m_file->close();
    }
    if (!m_file->open(QIODevice::WriteOnly)) {
        fail(QStringLiteral("无法写入目标文件"));
        return;
    }
    m_file->resize(m_total);

    for (int i = 0; i < count; ++i) {
        startSegment(i);
    }
    emit progress(0, m_total);
}

void ResumableDownload::startSegment(int index)
{
    if (m_finished || index < 0 || index >= m_positions.size()) {
        return;
    }
    if (m_positions[index] > m_ends[index]) {
        m_done[index] = true;
        return;
    }

    QNetworkRequest request(m_url);
    if (!m_cookie.isEmpty()) {
        request.setRawHeader("Cookie", m_cookie);
    }
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader(
        "Range",
        QStringLiteral("bytes=%1-%2").arg(m_positions[index]).arg(m_ends[index]).toUtf8());
    request.setTransferTimeout(kTransferTimeoutMs);

    QNetworkReply *reply = m_net.get(request);
    m_replies[index] = reply;
    const int i = index;

    connect(reply, &QNetworkReply::readyRead, this, [this, i]() {
        QNetworkReply *current = m_replies.value(i);
        if (!current || !m_file || m_finished) {
            return;
        }
        const qint64 remaining = m_ends[i] - m_positions[i] + 1;
        if (remaining <= 0) {
            return;
        }
        QByteArray data = current->readAll();
        if (data.isEmpty()) {
            return;
        }
        if (static_cast<qint64>(data.size()) > remaining) {
            data = data.left(static_cast<int>(remaining));
        }
        if (!m_file->seek(m_positions[i])) {
            return;
        }
        m_file->write(data);
        m_positions[i] += data.size();
        emit progress(receivedBytes(), m_total);
    });

    connect(reply, &QNetworkReply::finished, this, [this, i, reply]() {
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        m_replies[i] = nullptr;
        reply->deleteLater();
        if (m_finished) {
            return;
        }
        if (m_positions[i] > m_ends[i]) {
            m_done[i] = true;
            if (std::all_of(m_done.begin(), m_done.end(), [](bool done) { return done; })) {
                finishOk();
            }
            return;
        }
        if (status == 200) {
            // 服务端忽略了 Range，只能改单流下载。
            switchToPlain();
            return;
        }
        retrySegmentLater(i);
    });
}

void ResumableDownload::retrySegmentLater(int index)
{
    if (m_finished) {
        return;
    }
    ++m_attempts[index];
    if (m_attempts[index] > kMaxRetries) {
        fail(QStringLiteral("网络连接反复中断，已重试 %1 次").arg(kMaxRetries));
        return;
    }
    const int delaySeconds = std::min(12, 1 << m_attempts[index]);
    QTimer::singleShot(delaySeconds * 1000, this, [this, index]() { startSegment(index); });
}

void ResumableDownload::switchToPlain()
{
    for (QNetworkReply *reply : m_replies) {
        if (!reply) {
            continue;
        }
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_replies.clear();
    m_starts.clear();
    m_positions.clear();
    m_ends.clear();
    m_done.clear();
    if (m_file) {
        m_file->close();
    }
    startPlain();
}

void ResumableDownload::startPlain()
{
    if (m_finished) {
        return;
    }
    if (!m_file) {
        m_file = new QFile(m_path + QStringLiteral(".downloading"), this);
    }
    if (m_file->isOpen()) {
        m_file->close();
    }
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QStringLiteral("无法写入目标文件"));
        return;
    }

    QNetworkRequest request(m_url);
    if (!m_cookie.isEmpty()) {
        request.setRawHeader("Cookie", m_cookie);
    }
    request.setRawHeader("Accept-Encoding", "identity");
    request.setTransferTimeout(kTransferTimeoutMs);

    QNetworkReply *reply = m_net.get(request);
    m_replies.assign(1, reply);

    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (!m_file || m_finished) {
            return;
        }
        const QByteArray data = reply->readAll();
        if (data.isEmpty()) {
            return;
        }
        m_file->write(data);
        if (m_total <= 0) {
            m_total = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        }
        emit progress(m_file->pos(), m_total);
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QNetworkReply::NetworkError error = reply->error();
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!m_replies.isEmpty()) {
            m_replies[0] = nullptr;
        }
        reply->deleteLater();
        if (m_finished) {
            return;
        }
        if (error == QNetworkReply::NoError && status < 400) {
            finishOk();
            return;
        }
        retryPlainLater();
    });
}

void ResumableDownload::retryPlainLater()
{
    if (m_finished) {
        return;
    }
    ++m_plainAttempts;
    if (m_plainAttempts > 3) {
        fail(QStringLiteral("网络连接反复中断，请稍后重试"));
        return;
    }
    if (m_file && m_file->isOpen()) {
        m_file->close();
    }
    if (m_file) {
        m_file->remove();
    }
    const int delaySeconds = std::min(10, 1 << m_plainAttempts);
    QTimer::singleShot(delaySeconds * 1000, this, [this]() { startPlain(); });
}

void ResumableDownload::finishOk()
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    if (m_file) {
        m_file->close();
    }
    const QString temp = m_path + QStringLiteral(".downloading");
    QFile::remove(m_path);
    if (!QFile::rename(temp, m_path)) {
        emit failed(QStringLiteral("保存文件失败"));
        return;
    }
    emit finished(m_path);
}

void ResumableDownload::fail(const QString &reason)
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    for (QNetworkReply *reply : m_replies) {
        if (reply) {
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
    }
    m_replies.clear();
    if (m_file) {
        m_file->close();
        m_file->remove();
    }
    emit failed(reason);
}

qint64 ResumableDownload::receivedBytes() const
{
    qint64 total = 0;
    for (int i = 0; i < m_positions.size() && i < m_starts.size(); ++i) {
        total += m_positions[i] - m_starts[i];
    }
    return total;
}
