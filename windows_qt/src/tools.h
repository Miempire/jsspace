#pragma once

#include <QByteArray>
#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QSpinBox;

/// 按 GBK（代码页 936）解码字节，失败时退回 UTF-8。
QString decodeGbkBytes(const QByteArray &bytes);

/// 把文本编码为 GBK 字节。
QByteArray encodeGbkText(const QString &text);

/// 图片压缩到指定尺寸的小工具。
class ImageCompressDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ImageCompressDialog(QWidget *parent = nullptr);

    void setSourceFile(const QString &path);

private:
    void chooseSource();
    void compressAndSave();
    void updateSourceInfo();
    void applyPreset(int index);

    QString m_source;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_infoLabel = nullptr;
    QComboBox *m_presetBox = nullptr;
    QSpinBox *m_maxWidth = nullptr;
    QSpinBox *m_maxHeight = nullptr;
    QSlider *m_quality = nullptr;
    QLabel *m_qualityLabel = nullptr;
    QPushButton *m_saveButton = nullptr;
};

/// 简单的编码转换工具：Base64 / URL / Unicode / 十六进制 / UTF-8 与 GBK。
class EncodingToolDialog : public QDialog
{
    Q_OBJECT

public:
    explicit EncodingToolDialog(QWidget *parent = nullptr);

private:
    void convert();
    void swapTexts();

    QComboBox *m_modeBox = nullptr;
    QPlainTextEdit *m_input = nullptr;
    QPlainTextEdit *m_output = nullptr;
};
