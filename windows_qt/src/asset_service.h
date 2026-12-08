#pragma once

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

class QNetworkAccessManager;
class QWidget;

/// 桌宠素材服务：负责本地素材的导入、缓存、列表、删除，以及从外部域名下载。
///
/// 所有素材都存放在客户端数据目录的 pet-assets 下（图片 image/、声音 audio/），
/// 网页只能拿到该目录内的本地绝对路径，避免开放任意文件读取能力。
class AssetService : public QObject
{
    Q_OBJECT

public:
    /// 下载完成回调：ok=false 时 error 为中文原因。
    using DownloadCallback =
        std::function<void(bool ok, const QJsonObject &result, const QString &error)>;

    explicit AssetService(QObject *parent = nullptr);

    QString rootDir() const;
    QString typeDir(const QString &type) const;

    /// 列出素材：type 为空表示全部，否则为 image / audio。
    QJsonObject list(const QString &type) const;

    /// 通过文件对话框选择并导入素材，返回导入后的本地绝对路径。
    QStringList pick(QWidget *parent, const QString &type, bool multiple, QString *error);

    /// 从外部地址下载素材（首次访问某个域名会弹窗询问用户）。
    void download(const QString &url, const QString &name, const QString &type,
                  QWidget *parent, DownloadCallback done);

    /// 删除指定素材（名称或素材目录内的路径）。
    bool removeAsset(const QString &name, QString *error);

    /// Live2D 模型存放目录（数据目录下的 live2d-assets）。
    QString modelRootDir() const;
    /// 已下载并校验通过的模型目录名。
    QStringList modelNames() const;
    /// 按模型名查找已下载模型的 model3.json，找不到返回空。
    QString findModelJson(const QString &name) const;
    /// 下载 .zip 模型包，解压并校验后保存到模型目录，返回 { name, dir }。
    void downloadModel(const QString &url, const QString &name, QWidget *parent,
                       DownloadCallback done);
    /// 删除已下载的模型目录。
    bool removeModel(const QString &name, QString *error);

    /// 把网页传来的名称/路径解析成素材目录内的本地绝对路径。
    bool resolveLocal(const QString &value, QString *fullPath) const;

private:
    /// 按扩展名推断素材类型（无成员依赖，下载回调里也能直接调用）。
    static QString typeFromSuffix(const QString &suffix);
    bool suffixAllowed(const QString &type, const QString &suffix) const;
    bool isAllowedHost(const QString &host) const;
    void allowHost(const QString &host);
    QString uniquePath(const QString &dir, const QString &base, const QString &suffix) const;
    QString sanitizeBase(const QString &name) const;

    QNetworkAccessManager *m_network = nullptr;
    /// 正在下载的目标路径：未写完的文件不能当缓存复用。
    QSet<QString> m_downloading;
};
