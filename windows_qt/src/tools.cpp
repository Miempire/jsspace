#include "tools.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QSpinBox>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>

#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

/// 把字节数格式化为易读的大小。
QString formatBytes(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 2));
}

/// 将文本中的非 ASCII 字符转为 \\uXXXX 转义。
QString escapeUnicode(const QString &text)
{
    QString out;
    out.reserve(text.size() * 6);
    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        if (code < 0x80) {
            out += ch;
        } else {
            out += QStringLiteral("\\u");
            out += QString::number(code, 16).rightJustified(4, QChar('0')).toUpper();
        }
    }
    return out;
}

/// 还原 \\uXXXX 转义。
QString unescapeUnicode(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral("\\\\u([0-9a-fA-F]{4})"));
    QString out;
    int last = 0;
    auto it = pattern.globalMatch(text);
    while (it.hasNext()) {
        const auto match = it.next();
        out += text.mid(last, match.capturedStart() - last);
        out += QChar(static_cast<ushort>(match.captured(1).toUShort(nullptr, 16)));
        last = match.capturedEnd();
    }
    out += text.mid(last);
    return out;
}

} // namespace

QString decodeGbkBytes(const QByteArray &bytes)
{
#ifdef Q_OS_WIN
    if (bytes.isEmpty()) {
        return QString();
    }
    const int length = MultiByteToWideChar(936, 0, bytes.constData(), bytes.size(), nullptr, 0);
    if (length <= 0) {
        return QString::fromUtf8(bytes);
    }
    std::wstring buffer(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(936, 0, bytes.constData(), bytes.size(), buffer.data(), length);
    return QString::fromStdWString(buffer);
#else
    return QString::fromLocal8Bit(bytes);
#endif
}

QByteArray encodeGbkText(const QString &text)
{
#ifdef Q_OS_WIN
    if (text.isEmpty()) {
        return QByteArray();
    }
    const std::wstring wide = text.toStdWString();
    const int length = WideCharToMultiByte(936, 0, wide.c_str(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return QByteArray();
    }
    QByteArray out(length, '\0');
    WideCharToMultiByte(936, 0, wide.c_str(), static_cast<int>(wide.size()),
                        out.data(), length, nullptr, nullptr);
    return out;
#else
    return text.toLocal8Bit();
#endif
}

ImageCompressDialog::ImageCompressDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("图片压缩"));
    setMinimumWidth(460);

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    layout->setContentsMargins(18, 18, 18, 18);

    auto *sourceRow = new QHBoxLayout();
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setReadOnly(true);
    m_pathEdit->setPlaceholderText(QStringLiteral("请选择需要压缩的图片"));
    auto *browse = new QPushButton(QStringLiteral("浏览…"), this);
    sourceRow->addWidget(m_pathEdit, 1);
    sourceRow->addWidget(browse);
    layout->addLayout(sourceRow);

    m_infoLabel = new QLabel(QStringLiteral("尚未选择图片"), this);
    m_infoLabel->setWordWrap(true);
    layout->addWidget(m_infoLabel);

    auto *form = new QFormLayout();
    form->setSpacing(10);

    m_presetBox = new QComboBox(this);
    m_presetBox->addItem(QStringLiteral("保持原始尺寸"), 0);
    m_presetBox->addItem(QStringLiteral("长边不超过 1920"), 1920);
    m_presetBox->addItem(QStringLiteral("长边不超过 1280"), 1280);
    m_presetBox->addItem(QStringLiteral("长边不超过 800"), 800);
    m_presetBox->addItem(QStringLiteral("长边不超过 640"), 640);
    m_presetBox->addItem(QStringLiteral("自定义尺寸"), -1);
    m_presetBox->setCurrentIndex(1);
    form->addRow(QStringLiteral("目标尺寸"), m_presetBox);

    m_maxWidth = new QSpinBox(this);
    m_maxWidth->setRange(0, 20000);
    m_maxWidth->setSpecialValueText(QStringLiteral("不限制"));
    m_maxHeight = new QSpinBox(this);
    m_maxHeight->setRange(0, 20000);
    m_maxHeight->setSpecialValueText(QStringLiteral("不限制"));

    auto *sizeRow = new QHBoxLayout();
    sizeRow->addWidget(new QLabel(QStringLiteral("最大宽"), this));
    sizeRow->addWidget(m_maxWidth);
    sizeRow->addSpacing(12);
    sizeRow->addWidget(new QLabel(QStringLiteral("最大高"), this));
    sizeRow->addWidget(m_maxHeight);
    sizeRow->addStretch(1);
    form->addRow(QStringLiteral("自定义"), sizeRow);

    m_quality = new QSlider(Qt::Horizontal, this);
    m_quality->setRange(30, 100);
    m_quality->setValue(82);
    m_qualityLabel = new QLabel(QStringLiteral("82"), this);
    auto *qualityRow = new QHBoxLayout();
    qualityRow->addWidget(m_quality, 1);
    qualityRow->addWidget(m_qualityLabel);
    form->addRow(QStringLiteral("画质"), qualityRow);

    layout->addLayout(form);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_saveButton = new QPushButton(QStringLiteral("压缩并另存为…"), this);
    m_saveButton->setDefault(true);
    m_saveButton->setEnabled(false);
    auto *closeButton = new QPushButton(QStringLiteral("关闭"), this);
    buttons->addWidget(m_saveButton);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    connect(browse, &QPushButton::clicked, this, &ImageCompressDialog::chooseSource);
    connect(m_saveButton, &QPushButton::clicked, this, &ImageCompressDialog::compressAndSave);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_presetBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ImageCompressDialog::applyPreset);
    connect(m_quality, &QSlider::valueChanged, this, [this](int value) {
        m_qualityLabel->setText(QString::number(value));
    });

    applyPreset(m_presetBox->currentIndex());
}

void ImageCompressDialog::setSourceFile(const QString &path)
{
    m_source = path;
    m_pathEdit->setText(path);
    m_saveButton->setEnabled(!path.isEmpty());
    updateSourceInfo();
}

void ImageCompressDialog::chooseSource()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择图片"), QString(),
        QStringLiteral("图片文件 (*.jpg *.jpeg *.png *.webp *.bmp *.gif *.avif)"));
    if (!path.isEmpty()) {
        setSourceFile(path);
    }
}

void ImageCompressDialog::updateSourceInfo()
{
    QImageReader reader(m_source);
    const QSize size = reader.size();
    const qint64 bytes = QFileInfo(m_source).size();
    if (!size.isValid()) {
        m_infoLabel->setText(QStringLiteral("无法读取图片信息：%1").arg(reader.errorString()));
        return;
    }
    m_infoLabel->setText(QStringLiteral("原图 %1×%2 · %3")
                             .arg(size.width())
                             .arg(size.height())
                             .arg(formatBytes(bytes)));
}

void ImageCompressDialog::applyPreset(int index)
{
    const int edge = m_presetBox->itemData(index).toInt();
    if (edge > 0) {
        m_maxWidth->setValue(edge);
        m_maxHeight->setValue(edge);
        m_maxWidth->setEnabled(false);
        m_maxHeight->setEnabled(false);
    } else if (edge == 0) {
        m_maxWidth->setValue(0);
        m_maxHeight->setValue(0);
        m_maxWidth->setEnabled(false);
        m_maxHeight->setEnabled(false);
    } else {
        if (m_maxWidth->value() == 0 && m_maxHeight->value() == 0) {
            m_maxWidth->setValue(1920);
        }
        m_maxWidth->setEnabled(true);
        m_maxHeight->setEnabled(true);
    }
}

void ImageCompressDialog::compressAndSave()
{
    if (m_source.isEmpty()) {
        return;
    }
    QImageReader reader(m_source);
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (image.isNull()) {
        m_infoLabel->setText(QStringLiteral("读取失败：%1").arg(reader.errorString()));
        return;
    }

    const QSize original = image.size();
    const int maxWidth = m_maxWidth->value();
    const int maxHeight = m_maxHeight->value();
    if (maxWidth > 0 || maxHeight > 0) {
        const double limitW = maxWidth > 0 ? static_cast<double>(maxWidth) / original.width() : 1.0;
        const double limitH = maxHeight > 0 ? static_cast<double>(maxHeight) / original.height() : 1.0;
        const double scale = qMin(1.0, qMin(limitW, limitH));
        if (scale < 1.0) {
            const QSize target(qMax(1, qRound(original.width() * scale)),
                               qMax(1, qRound(original.height() * scale)));
            image = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }

    const QFileInfo info(m_source);
    const QString suggested = info.dir().filePath(
        info.completeBaseName() + QStringLiteral("-compressed.jpg"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存压缩图片"), suggested,
        QStringLiteral("JPEG 图片 (*.jpg *.jpeg);;PNG 图片 (*.png);;WebP 图片 (*.webp)"));
    if (path.isEmpty()) {
        return;
    }

    const QString suffix = QFileInfo(path).suffix().toLower();
    QString format = QStringLiteral("JPEG");
    if (suffix == QStringLiteral("png")) {
        format = QStringLiteral("PNG");
    } else if (suffix == QStringLiteral("webp")) {
        format = QStringLiteral("WEBP");
    }
    // JPEG 不支持透明通道，先铺一层白底避免透明区域变黑。
    if (format == QStringLiteral("JPEG") && image.hasAlphaChannel()) {
        QImage canvas(image.size(), QImage::Format_RGB32);
        canvas.fill(Qt::white);
        QPainter painter(&canvas);
        painter.drawImage(0, 0, image);
        painter.end();
        image = canvas;
    }

    const int quality = format == QStringLiteral("PNG") ? 100 : m_quality->value();
    QImageWriter writer(path, format.toLatin1());
    if (format != QStringLiteral("PNG")) {
        writer.setQuality(quality);
    }
    if (!writer.write(image)) {
        m_infoLabel->setText(QStringLiteral("保存失败：%1").arg(writer.errorString()));
        return;
    }

    const qint64 originalBytes = info.size();
    const qint64 savedBytes = QFileInfo(path).size();
    const int percent = originalBytes > 0
                            ? static_cast<int>(qRound(savedBytes * 100.0 / originalBytes))
                            : 0;
    m_infoLabel->setText(QStringLiteral("已保存 %1×%2 · %3（原图 %4，体积 %5%）")
                             .arg(image.width())
                             .arg(image.height())
                             .arg(formatBytes(savedBytes))
                             .arg(formatBytes(originalBytes))
                             .arg(percent));
}

EncodingToolDialog::EncodingToolDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("编码转换"));
    resize(620, 520);

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(10);
    layout->setContentsMargins(18, 18, 18, 18);

    m_modeBox = new QComboBox(this);
    m_modeBox->addItem(QStringLiteral("文本 → Base64"), 0);
    m_modeBox->addItem(QStringLiteral("Base64 → 文本"), 1);
    m_modeBox->addItem(QStringLiteral("文本 → URL 编码"), 2);
    m_modeBox->addItem(QStringLiteral("URL 编码 → 文本"), 3);
    m_modeBox->addItem(QStringLiteral("文本 → Unicode 转义"), 4);
    m_modeBox->addItem(QStringLiteral("Unicode 转义 → 文本"), 5);
    m_modeBox->addItem(QStringLiteral("文本 → 十六进制"), 6);
    m_modeBox->addItem(QStringLiteral("十六进制 → 文本"), 7);
    m_modeBox->addItem(QStringLiteral("UTF-8 文本 → GBK 字节（HEX）"), 8);
    m_modeBox->addItem(QStringLiteral("GBK 字节（HEX）→ UTF-8 文本"), 9);
    layout->addWidget(m_modeBox);

    m_input = new QPlainTextEdit(this);
    m_input->setPlaceholderText(QStringLiteral("在此输入需要转换的内容"));
    layout->addWidget(new QLabel(QStringLiteral("输入"), this));
    layout->addWidget(m_input, 1);

    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    m_output->setPlaceholderText(QStringLiteral("转换结果"));
    layout->addWidget(new QLabel(QStringLiteral("输出"), this));
    layout->addWidget(m_output, 1);

    auto *buttons = new QHBoxLayout();
    auto *convertButton = new QPushButton(QStringLiteral("转换"), this);
    convertButton->setDefault(true);
    auto *swapButton = new QPushButton(QStringLiteral("结果移到输入"), this);
    auto *copyButton = new QPushButton(QStringLiteral("复制结果"), this);
    auto *closeButton = new QPushButton(QStringLiteral("关闭"), this);
    buttons->addWidget(convertButton);
    buttons->addWidget(swapButton);
    buttons->addWidget(copyButton);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    connect(convertButton, &QPushButton::clicked, this, &EncodingToolDialog::convert);
    connect(swapButton, &QPushButton::clicked, this, &EncodingToolDialog::swapTexts);
    connect(copyButton, &QPushButton::clicked, this, [this]() {
        m_output->selectAll();
        m_output->copy();
        m_output->moveCursor(QTextCursor::End);
    });
    connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
}

void EncodingToolDialog::convert()
{
    const QString input = m_input->toPlainText();
    QString output;
    switch (m_modeBox->currentData().toInt()) {
    case 0:
        output = QString::fromLatin1(input.toUtf8().toBase64());
        break;
    case 1:
        output = QString::fromUtf8(QByteArray::fromBase64(input.trimmed().toLatin1()));
        break;
    case 2:
        output = QString::fromLatin1(QUrl::toPercentEncoding(input));
        break;
    case 3:
        output = QUrl::fromPercentEncoding(input.toUtf8());
        break;
    case 4:
        output = escapeUnicode(input);
        break;
    case 5:
        output = unescapeUnicode(input);
        break;
    case 6:
        output = QString::fromLatin1(input.toUtf8().toHex().toUpper());
        break;
    case 7: {
        QString cleaned = input;
        cleaned.remove(QRegularExpression(QStringLiteral("\\s+")));
        output = QString::fromUtf8(QByteArray::fromHex(cleaned.toLatin1()));
        break;
    }
    case 8:
        output = QString::fromLatin1(encodeGbkText(input).toHex().toUpper());
        break;
    case 9: {
        QString cleaned = input;
        cleaned.remove(QRegularExpression(QStringLiteral("\\s+")));
        output = decodeGbkBytes(QByteArray::fromHex(cleaned.toLatin1()));
        break;
    }
    default:
        break;
    }
    m_output->setPlainText(output);
}

void EncodingToolDialog::swapTexts()
{
    const QString result = m_output->toPlainText();
    if (result.isEmpty()) {
        return;
    }
    m_input->setPlainText(result);
    m_output->clear();
}
