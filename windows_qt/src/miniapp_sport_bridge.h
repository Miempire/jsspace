#pragma once

#include "miniapp_policy.h"
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSharedPointer>
#include <QStringList>
#include <utility>
#include <QTimer>
#include <QUrl>
#include <functional>

class MiniAppSportBridge final
{
public:
    using Reply = std::function<void(const QJsonObject &)>;

    bool handle(QWidget *owner, const QUrl &origin, const QUrl &page,
                const QString &method, const QJsonObject &params, Reply reply)
    {
        static const QRegularExpression route(QStringLiteral("^/MiniApps/Run/dev-[a-f0-9]{32}$"));
        if (!owner || !miniAppNavigationAllowed(origin, page)
            || page.scheme() != QStringLiteral("https")
            || !route.match(page.path()).hasMatch()) {
            return false;
        }
        if (method == QStringLiteral("capabilities")) {
            reply({{"version", 1}, {"pickGpx", true}, {"http", true}});
            return true;
        }
        if (method == QStringLiteral("http")) {
            handleHttp(owner, params, std::move(reply));
            return true;
        }
        if (method != QStringLiteral("pickGpx") || !owner->isVisible() || !owner->isActiveWindow()) {
            return false;
        }
        if (m_picker) {
            reply({{"error", "busy"}});
            return true;
        }
        auto *dialog = new QFileDialog(owner, QStringLiteral("向小程序 %1 提供所选的 GPX 轨迹").arg(page.fileName()));
        m_picker = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setFileMode(QFileDialog::ExistingFile);
        dialog->setNameFilter(QStringLiteral("GPS Exchange (*.gpx)"));
        QObject::connect(dialog, &QDialog::finished, dialog, [dialog, reply](int result) {
            if (result != QDialog::Accepted) {
                reply({{"error", "cancelled"}});
                return;
            }
            const QFileInfo info(dialog->selectedFiles().value(0));
            constexpr qint64 limit = 4 * 1024 * 1024;
            if (!info.isFile() || info.isSymLink() || info.suffix().toLower() != QStringLiteral("gpx")
                || info.size() > limit || info.absoluteFilePath().startsWith(QStringLiteral("//"))) {
                reply({{"error", "invalid_file"}});
                return;
            }
            QFile file(info.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly)) {
                reply({{"error", "read_failed"}});
                return;
            }
            const QByteArray bytes = file.read(limit + 1);
            if (bytes.isEmpty() || bytes.size() > limit || file.error() != QFileDevice::NoError) {
                reply({{"error", "invalid_file"}});
                return;
            }
            reply({{"name", info.fileName()}, {"text", QString::fromUtf8(bytes)}});
        });
        dialog->open();
        return true;
    }

private:
    void handleHttp(QWidget *owner, const QJsonObject &params, Reply reply)
    {
        const QString rawUrl = params.value(QStringLiteral("url")).toString();
        const QUrl url(rawUrl);
        static const QStringList allowedHosts = {
            QStringLiteral("run.gxapp.iydsj.com"),
            QStringLiteral("discovery.gxapp.iydsj.com"),
            QStringLiteral("gcaptcha4.geetest.com"),
            QStringLiteral("static.geetest.com"),
            QStringLiteral("restapi.amap.com"),
        };
        if (!url.isValid() || url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0
            || !allowedHosts.contains(url.host().toLower())) {
            reply({{"error", "http_blocked"}});
            return;
        }
        const QString method = params.value(QStringLiteral("method")).toString(QStringLiteral("GET")).toUpper();
        if (method != QStringLiteral("GET") && method != QStringLiteral("POST")) {
            reply({{"error", "http_failed"}});
            return;
        }
        const QString bodyText = params.value(QStringLiteral("body")).toString();
        if (bodyText.toUtf8().size() > 2 * 1024 * 1024) {
            reply({{"error", "http_too_large"}});
            return;
        }

        auto *nam = new QNetworkAccessManager(owner);
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        const QJsonObject headers = params.value(QStringLiteral("headers")).toObject();
        int headerCount = 0;
        for (auto it = headers.constBegin(); it != headers.constEnd(); ++it) {
            if (++headerCount > 64) {
                nam->deleteLater();
                reply({{"error", "http_failed"}});
                return;
            }
            const QString name = it.key().trimmed();
            const QString value = it.value().toString();
            if (name.isEmpty() || name.contains(QLatin1Char('\r')) || name.contains(QLatin1Char('\n'))
                || value.contains(QLatin1Char('\r')) || value.contains(QLatin1Char('\n'))) {
                nam->deleteLater();
                reply({{"error", "http_failed"}});
                return;
            }
            const QString lower = name.toLower();
            if (lower == QStringLiteral("host") || lower == QStringLiteral("content-length")
                || lower == QStringLiteral("connection") || lower == QStringLiteral("transfer-encoding")) {
                continue;
            }
            request.setRawHeader(name.toUtf8(), value.toUtf8());
        }
        if (!request.hasRawHeader("Accept")) request.setRawHeader("Accept", "application/json, */*");

        QNetworkReply *networkReply = method == QStringLiteral("GET")
            ? nam->get(request)
            : nam->post(request, bodyText.toUtf8());
        auto called = QSharedPointer<bool>::create(false);
        constexpr qint64 maxResponseBytes = 4 * 1024 * 1024;
        QTimer::singleShot(30000, networkReply, [networkReply]() {
            if (networkReply && networkReply->isRunning()) networkReply->abort();
        });
        QObject::connect(networkReply, &QNetworkReply::finished, networkReply,
                         [networkReply, nam, reply, called]() {
            if (*called) return;
            *called = true;
            QJsonObject result;
            const int status = networkReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (networkReply->error() != QNetworkReply::NoError && status == 0) {
                const int code = static_cast<int>(networkReply->error());
                const bool timeout = code == static_cast<int>(QNetworkReply::TimeoutError)
                    || code == static_cast<int>(QNetworkReply::OperationCanceledError);
                result.insert(QStringLiteral("error"), timeout ? QStringLiteral("http_timeout") : QStringLiteral("http_failed"));
                reply(result);
                networkReply->deleteLater();
                nam->deleteLater();
                return;
            }
            const QByteArray bytes = networkReply->readAll();
            if (bytes.size() > maxResponseBytes) {
                result.insert(QStringLiteral("error"), QStringLiteral("http_too_large"));
                reply(result);
                networkReply->deleteLater();
                nam->deleteLater();
                return;
            }
            const QString contentType = networkReply->header(QNetworkRequest::ContentTypeHeader).toString();
            result.insert(QStringLiteral("status"), status);
            result.insert(QStringLiteral("contentType"), contentType);
            if (contentType.startsWith(QStringLiteral("image/"), Qt::CaseInsensitive)
                || contentType.contains(QStringLiteral("octet-stream"), Qt::CaseInsensitive)) {
                result.insert(QStringLiteral("base64"), QString::fromLatin1(bytes.toBase64()));
            } else {
                result.insert(QStringLiteral("body"), QString::fromUtf8(bytes));
            }
            reply(result);
            networkReply->deleteLater();
            nam->deleteLater();
        });
    }

    QPointer<QFileDialog> m_picker;
};
