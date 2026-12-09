#pragma once

#include <QByteArray>
#include <QString>

/// Live2DViewerEX `.lpk` 解密与导入。
///
/// 算法移植自 live2d-master（lpk-core）：
///   key = make_key(包id [+ workshop.file_id] + 条目名 [+ workshop.meta_data])
///   数据按 1024 字节分片，每片用同一 key 起始，逐字节：
///     k = ((2531011 + 214013 * k) >> 16) & 0xFFFF
///     out = (k & 0xFF) ^ byte
/// 解密后条目没有名字信息，按内容魔数还原扩展名，并把 model3.json 里的
/// 哈希引用改写成新文件名。
namespace LpkImport {

struct Result
{
    bool ok = false;
    QString error;
    QString modelDir;      ///< 导入后的模型目录
    QString modelJson;     ///< 模型描述文件绝对路径
    QString name;          ///< 模型名（目录名）
    int motions = 0;       ///< 动作条数
    int expressions = 0;   ///< 表情个数
    int textures = 0;      ///< 纹理张数
    QString log;           ///< 过程日志（排错用）
};

/// 把 .lpk 解密并导入到 targetRoot/name（name 为空时取包内模型名）。
/// overwrite 为 true 时覆盖已存在的同名目录。
Result importTo(const QString &lpkPath, const QString &targetRoot, const QString &name,
                bool overwrite);

/// 只解密一段数据（key 由包 id 与条目名算出），供测试与复用。
QByteArray decryptEntry(const QByteArray &data, quint32 key);

/// 由字符串生成密钥（与 Rust 版 make_key 低位一致）。
quint32 makeKey(const QString &text);

} // namespace LpkImport
