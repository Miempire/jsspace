#include "settings_dialog.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include "proxy/proxy_ui.h"
#include "stem/stem_separator.h"

namespace {

QString defaultDownloadDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    QDir().mkpath(dir);
    return dir;
}

QString savedDownloadDirectory()
{
    const QString saved =
        QSettings().value(QStringLiteral("download/dir")).toString().trimmed();
    if (!saved.isEmpty() && QDir(saved).exists()) {
        return saved;
    }
    return defaultDownloadDirectory();
}

} // namespace

SettingsDialog::SettingsDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("设置"));
    applyProxyTheme(this);
    setMinimumWidth(520);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 18, 20, 18);
    outer->setSpacing(14);

    // ---- 通知 ----
    auto *notifyGroup = new QGroupBox(QStringLiteral("通知"), this);
    auto *notifyLayout = new QVBoxLayout(notifyGroup);
    m_notifications =
        new QCheckBox(QStringLiteral("允许网页发送系统通知"), notifyGroup);
    m_notifications->setChecked(
        QSettings().value(QStringLiteral("notify/enabled"), true).toBool());
    notifyLayout->addWidget(m_notifications);
    auto *notifyHint = new QLabel(
        QStringLiteral("关闭后网页仍可调用通知接口，但不会弹出系统提示。"), notifyGroup);
    notifyHint->setObjectName(QStringLiteral("hint"));
    notifyHint->setWordWrap(true);
    notifyLayout->addWidget(notifyHint);
    outer->addWidget(notifyGroup);

    // ---- 下载 ----
    auto *downloadGroup = new QGroupBox(QStringLiteral("下载"), this);
    auto *downloadLayout = new QVBoxLayout(downloadGroup);
    auto *dirRow = new QHBoxLayout();
    m_downloadDir = new QLineEdit(savedDownloadDirectory(), downloadGroup);
    m_downloadDir->setReadOnly(false);
    dirRow->addWidget(m_downloadDir, 1);
    auto *browseButton = new QPushButton(QStringLiteral("浏览…"), downloadGroup);
    dirRow->addWidget(browseButton);
    auto *openButton = new QPushButton(QStringLiteral("打开"), downloadGroup);
    dirRow->addWidget(openButton);
    downloadLayout->addLayout(dirRow);
    auto *downloadHint =
        new QLabel(QStringLiteral("网页下载的文件会保存到这个目录。"), downloadGroup);
    downloadHint->setObjectName(QStringLiteral("hint"));
    downloadLayout->addWidget(downloadHint);
    outer->addWidget(downloadGroup);

    connect(browseButton, &QPushButton::clicked, this,
            &SettingsDialog::chooseDownloadDirectory);
    connect(openButton, &QPushButton::clicked, this,
            &SettingsDialog::openDownloadDirectory);

    // ---- 视频播放 ----
    auto *videoGroup = new QGroupBox(QStringLiteral("视频播放"), this);
    auto *videoLayout = new QVBoxLayout(videoGroup);
    m_videoCef = new QRadioButton(QStringLiteral("网页内播放（CEF，默认）"), videoGroup);
    m_videoMdk = new QRadioButton(QStringLiteral("原生播放器（MDK 硬件解码）"), videoGroup);
    const QString engine =
        QSettings().value(QStringLiteral("video/engine"), QStringLiteral("cef"))
            .toString();
    (engine == QStringLiteral("mdk") ? m_videoMdk : m_videoCef)->setChecked(true);
    videoLayout->addWidget(m_videoCef);
    videoLayout->addWidget(m_videoMdk);
    auto *videoHint = new QLabel(videoGroup);
#ifdef JSSPACE_HAS_MDK
    videoHint->setText(
        QStringLiteral("网页内播放由 CEF 解码；原生播放器用 MDK 硬解，"
                       "并接入系统媒体控制面板。"));
#else
    m_videoMdk->setEnabled(false);
    m_videoMdk->setText(QStringLiteral("原生播放器（本次构建未内置 MDK，不可用）"));
    m_videoCef->setChecked(true);
    videoHint->setText(
        QStringLiteral("本次构建未内置 MDK 视频内核，视频固定在网页内播放（CEF）。"));
#endif
    videoHint->setObjectName(QStringLiteral("hint"));
    videoHint->setWordWrap(true);
    videoLayout->addWidget(videoHint);
    outer->addWidget(videoGroup);

    // ---- 音频分轨 ----
    auto *stemGroup = new QGroupBox(QStringLiteral("音频分轨"), this);
    auto *stemLayout = new QVBoxLayout(stemGroup);
    m_stemGpu = new QCheckBox(
        QStringLiteral("使用显卡加速（DirectML，速度更快）"), stemGroup);
    m_stemGpu->setChecked(QSettings().value(QStringLiteral("stem/gpu"), false).toBool());
    if (!stem::MdxSeparator::gpuAvailable()) {
        m_stemGpu->setChecked(false);
        m_stemGpu->setEnabled(false);
        m_stemGpu->setText(QStringLiteral("使用显卡加速（当前系统不支持 DirectML）"));
    }
    stemLayout->addWidget(m_stemGpu);
    auto *stemHint = new QLabel(
        QStringLiteral("分轨在播放器内点「分轨」即可使用，运算全部在本机完成。"
                       "显卡加速失败时会自动回退到 CPU。"),
        stemGroup);
    stemHint->setObjectName(QStringLiteral("hint"));
    stemHint->setWordWrap(true);
    stemLayout->addWidget(stemHint);
    outer->addWidget(stemGroup);

    // ---- 开放接口 ----
    auto *bridgeGroup = new QGroupBox(QStringLiteral("网页开放接口"), this);
    auto *bridgeLayout = new QVBoxLayout(bridgeGroup);
    m_bridge = new QCheckBox(
        QStringLiteral("允许静水空间网页调用桌面开放接口（推荐）"), bridgeGroup);
    m_bridge->setChecked(QSettings().value(QStringLiteral("bridge/enabled"), true).toBool());
    bridgeLayout->addWidget(m_bridge);
    auto *bridgeHint = new QLabel(
        QStringLiteral("包含读取系统信息、打开文件/链接、创建桌面窗口与桌宠等私有接口。"
                       "接口说明见 windows_qt/开放接口.md。"),
        bridgeGroup);
    bridgeHint->setObjectName(QStringLiteral("hint"));
    bridgeHint->setWordWrap(true);
    bridgeLayout->addWidget(bridgeHint);
    outer->addWidget(bridgeGroup);

    outer->addStretch(1);

    // ---- 底部按钮 ----
    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *cancelButton = new QPushButton(QStringLiteral("取消"), this);
    auto *saveButton = new QPushButton(QStringLiteral("保存"), this);
    saveButton->setObjectName(QStringLiteral("primary"));
    saveButton->setDefault(true);
    buttons->addWidget(cancelButton);
    buttons->addWidget(saveButton);
    outer->addLayout(buttons);

    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(saveButton, &QPushButton::clicked, this, &QDialog::accept);
}

bool SettingsDialog::notificationsEnabled() const
{
    return m_notifications && m_notifications->isChecked();
}

bool SettingsDialog::bridgeEnabled() const
{
    return m_bridge && m_bridge->isChecked();
}

QString SettingsDialog::downloadDirectory() const
{
    if (!m_downloadDir) {
        return defaultDownloadDirectory();
    }
    const QString dir = m_downloadDir->text().trimmed();
    return dir.isEmpty() ? defaultDownloadDirectory() : dir;
}

QString SettingsDialog::videoEngine() const
{
    return (m_videoMdk && m_videoMdk->isChecked()) ? QStringLiteral("mdk")
                                                   : QStringLiteral("cef");
}

bool SettingsDialog::stemGpu() const
{
    return m_stemGpu && m_stemGpu->isEnabled() && m_stemGpu->isChecked();
}

void SettingsDialog::chooseDownloadDirectory()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择下载目录"), downloadDirectory());
    if (!dir.isEmpty()) {
        m_downloadDir->setText(QDir::toNativeSeparators(dir));
    }
}

void SettingsDialog::openDownloadDirectory()
{
    const QString dir = downloadDirectory();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}
