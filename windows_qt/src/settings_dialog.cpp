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
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include "proxy/proxy_ui.h"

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
    notifyHint->setStyleSheet(QStringLiteral("color:#7c8ba1;font-size:12px"));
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
    downloadHint->setStyleSheet(QStringLiteral("color:#7c8ba1;font-size:12px"));
    downloadLayout->addWidget(downloadHint);
    outer->addWidget(downloadGroup);

    connect(browseButton, &QPushButton::clicked, this,
            &SettingsDialog::chooseDownloadDirectory);
    connect(openButton, &QPushButton::clicked, this,
            &SettingsDialog::openDownloadDirectory);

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
    bridgeHint->setStyleSheet(QStringLiteral("color:#7c8ba1;font-size:12px"));
    bridgeHint->setWordWrap(true);
    bridgeLayout->addWidget(bridgeHint);
    outer->addWidget(bridgeGroup);

    outer->addStretch(1);

    // ---- 底部按钮 ----
    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *cancelButton = new QPushButton(QStringLiteral("取消"), this);
    auto *saveButton = new QPushButton(QStringLiteral("保存"), this);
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
