#include "stem_dialog.h"

#include <QApplication>
#include <QAudioOutput>
#include <QCheckBox>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaPlayer>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <QtConcurrent/QtConcurrent>

#include <memory>

#include "../proxy/proxy_ui.h"
#include "stem_audio.h"
#include "stem_separator.h"

namespace {

QString formatTime(int milliseconds)
{
    if (milliseconds <= 0) {
        return QStringLiteral("0:00");
    }
    const int total = milliseconds / 1000;
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}

QString safeFileName(const QString &name)
{
    QString value = name.trimmed();
    if (value.isEmpty()) {
        value = QStringLiteral("音频");
    }
    static const QString invalid = QStringLiteral("\\/:*?\"<>|");
    for (const QChar ch : invalid) {
        value.replace(ch, QLatin1Char('_'));
    }
    return value.left(60);
}

}

StemDialog::StemDialog(const QString &title, const QUrl &remoteUrl, QWidget *parent)
    : QDialog(parent)
    , m_title(title)
    , m_remoteUrl(remoteUrl)
{
    setupUi();
    QTimer::singleShot(0, this, [this]() {
        if (m_remoteUrl.isValid()) {
            beginDownload();
        } else {
            Result result;
            result.error = QStringLiteral("没有可用的音频地址");
            onFinished(result);
        }
    });
}

StemDialog::StemDialog(const QString &title, const QString &localPath, QWidget *parent)
    : QDialog(parent)
    , m_title(title)
    , m_localPath(localPath)
{
    setupUi();
    QTimer::singleShot(0, this, [this]() { beginSeparation(m_localPath); });
}

StemDialog::~StemDialog()
{
    m_cancelFlag = true;
    if (m_watcher && !m_watcher->isFinished()) {
        m_watcher->waitForFinished();
    }
    if (m_tick) {
        m_tick->stop();
    }
    if (m_vocalsPlayer) {
        m_vocalsPlayer->stop();
    }
    if (m_instPlayer) {
        m_instPlayer->stop();
    }
}

void StemDialog::closeEvent(QCloseEvent *event)
{
    m_cancelFlag = true;
    if (m_watcher && !m_watcher->isFinished()) {
        m_watcher->waitForFinished();
    }
    QDialog::closeEvent(event);
}

void StemDialog::setupUi()
{
    setWindowTitle(m_title.isEmpty() ? QStringLiteral("AI 分轨")
                                     : QStringLiteral("AI 分轨 · %1").arg(m_title));
    applyProxyTheme(this);
    setMinimumWidth(560);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 18, 20, 18);
    outer->setSpacing(12);

    auto *head = new QLabel(m_title.isEmpty() ? QStringLiteral("音频分轨") : m_title, this);
    QFont headFont = head->font();
    headFont.setPointSizeF(headFont.pointSizeF() + 2.0);
    headFont.setBold(true);
    head->setFont(headFont);
    outer->addWidget(head);

    m_hint = new QLabel(
        QStringLiteral("全部计算在本机完成，音频不会上传。分轨结果只写入本机临时目录。"),
        this);
    m_hint->setObjectName(QStringLiteral("hint"));
    m_hint->setWordWrap(true);
    outer->addWidget(m_hint);

    m_stage = new QLabel(QStringLiteral("准备中…"), this);
    outer->addWidget(m_stage);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    outer->addWidget(m_progress);

    auto *actionRow = new QHBoxLayout();
    actionRow->addStretch(1);
    m_cancelButton = new QPushButton(QStringLiteral("取消"), this);
    actionRow->addWidget(m_cancelButton);
    outer->addLayout(actionRow);
    connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
        m_cancelFlag = true;
        reject();
    });

    m_resultBox = new QWidget(this);
    outer->addWidget(m_resultBox);
    outer->addStretch(1);

    buildResultUi();
    m_resultBox->hide();
}

void StemDialog::buildResultUi()
{
    auto *layout = new QVBoxLayout(m_resultBox);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto *transport = new QHBoxLayout();
    m_playButton = new QPushButton(QStringLiteral("播放"), m_resultBox);
    m_playButton->setObjectName(QStringLiteral("primary"));
    m_playButton->setFixedWidth(96);
    transport->addWidget(m_playButton);

    m_seek = new QSlider(Qt::Horizontal, m_resultBox);
    m_seek->setRange(0, 0);
    transport->addWidget(m_seek, 1);

    m_time = new QLabel(QStringLiteral("0:00 / 0:00"), m_resultBox);
    m_time->setMinimumWidth(92);
    m_time->setAlignment(Qt::AlignCenter);
    transport->addWidget(m_time);
    layout->addLayout(transport);

    auto makeTrackRow = [this](const QString &name, QSlider **volume, QCheckBox **mute) {
        auto *row = new QHBoxLayout();
        auto *label = new QLabel(name, m_resultBox);
        label->setFixedWidth(52);
        row->addWidget(label);
        *volume = new QSlider(Qt::Horizontal, m_resultBox);
        (*volume)->setRange(0, 100);
        (*volume)->setValue(100);
        row->addWidget(*volume, 1);
        *mute = new QCheckBox(QStringLiteral("静音"), m_resultBox);
        row->addWidget(*mute);
        return row;
    };
    layout->addLayout(makeTrackRow(QStringLiteral("人声"), &m_vocalsVolume, &m_vocalsMute));
    layout->addLayout(makeTrackRow(QStringLiteral("伴奏"), &m_instVolume, &m_instMute));

    auto *exportRow = new QHBoxLayout();
    auto *exportWav = new QPushButton(QStringLiteral("导出 WAV"), m_resultBox);
    auto *exportMp3 = new QPushButton(QStringLiteral("导出 MP3"), m_resultBox);
    auto *openDir = new QPushButton(QStringLiteral("打开临时目录"), m_resultBox);
    exportRow->addWidget(exportWav);
    exportRow->addWidget(exportMp3);
    exportRow->addStretch(1);
    exportRow->addWidget(openDir);
    layout->addLayout(exportRow);

    m_vocalsPlayer = new QMediaPlayer(this);
    m_vocalsOutput = new QAudioOutput(this);
    m_vocalsPlayer->setAudioOutput(m_vocalsOutput);
    m_instPlayer = new QMediaPlayer(this);
    m_instOutput = new QAudioOutput(this);
    m_instPlayer->setAudioOutput(m_instOutput);
    m_vocalsOutput->setVolume(0.9);
    m_instOutput->setVolume(0.9);

    m_tick = new QTimer(this);
    m_tick->setInterval(120);
    connect(m_tick, &QTimer::timeout, this, &StemDialog::updateTransport);

    connect(m_playButton, &QPushButton::clicked, this, &StemDialog::togglePlay);
    connect(m_seek, &QSlider::sliderPressed, this, [this]() { m_seeking = true; });
    connect(m_seek, &QSlider::sliderReleased, this, [this]() {
        m_seeking = false;
        if (m_vocalsPlayer && m_instPlayer) {
            const qint64 target = m_seek->value();
            m_vocalsPlayer->setPosition(target);
            m_instPlayer->setPosition(target);
        }
    });
    connect(m_vocalsPlayer, &QMediaPlayer::durationChanged, this, [this](qint64 duration) {
        m_durationMs = static_cast<int>(duration);
        if (m_seek) {
            m_seek->setRange(0, m_durationMs);
        }
    });
    connect(m_vocalsVolume, &QSlider::valueChanged, this, &StemDialog::applyVolume);
    connect(m_instVolume, &QSlider::valueChanged, this, &StemDialog::applyVolume);
    connect(m_vocalsMute, &QCheckBox::toggled, this, &StemDialog::applyVolume);
    connect(m_instMute, &QCheckBox::toggled, this, &StemDialog::applyVolume);
    connect(exportWav, &QPushButton::clicked, this, [this]() { exportStems(false); });
    connect(exportMp3, &QPushButton::clicked, this, [this]() { exportStems(true); });
    connect(openDir, &QPushButton::clicked, this, [this]() {
        if (!m_workDir.isEmpty()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_workDir));
        }
    });
}

void StemDialog::setStage(const QString &text, int percent)
{
    if (m_stage) {
        m_stage->setText(text);
    }
    if (m_progress) {
        m_progress->setValue(qBound(0, percent, 100));
    }
}

void StemDialog::beginDownload()
{
    setStage(QStringLiteral("正在下载音频…"), 0);
    auto *network = new QNetworkAccessManager(this);
    QNetworkRequest request(m_remoteUrl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = network->get(request);
    connect(reply, &QNetworkReply::downloadProgress, this, &StemDialog::onDownloadProgress);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            Result result;
            result.error = QStringLiteral("下载音频失败：%1").arg(reply->errorString());
            onFinished(result);
            return;
        }
        const QByteArray data = reply->readAll();
        if (data.isEmpty()) {
            Result result;
            result.error = QStringLiteral("下载到的音频为空");
            onFinished(result);
            return;
        }
        QString suffix = QFileInfo(m_remoteUrl.path()).suffix().toLower();
        const QStringList audioSuffixes = {QStringLiteral("mp3"), QStringLiteral("wav"),
                                           QStringLiteral("flac"), QStringLiteral("m4a"),
                                           QStringLiteral("aac"), QStringLiteral("ogg"),
                                           QStringLiteral("opus")};
        if (!audioSuffixes.contains(suffix)) {
            const QString type =
                reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
            if (type.contains(QStringLiteral("mpeg"))) {
                suffix = QStringLiteral("mp3");
            } else if (type.contains(QStringLiteral("flac"))) {
                suffix = QStringLiteral("flac");
            } else if (type.contains(QStringLiteral("wav"))) {
                suffix = QStringLiteral("wav");
            } else if (type.contains(QStringLiteral("mp4")) || type.contains(QStringLiteral("aac"))) {
                suffix = QStringLiteral("m4a");
            } else if (type.contains(QStringLiteral("ogg")) || type.contains(QStringLiteral("opus"))) {
                suffix = QStringLiteral("ogg");
            } else {
                suffix = QStringLiteral("mp3");
            }
        }
        if (m_workDir.isEmpty()) {
            m_workDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                        + QStringLiteral("/jsspace-stem/")
                        + QString::fromLatin1(
                              QCryptographicHash::hash((m_remoteUrl.toString() + m_title).toUtf8(),
                                                       QCryptographicHash::Md5)
                                  .toHex());
            QDir().mkpath(m_workDir);
        }
        const QString path = m_workDir + QStringLiteral("/source.") + suffix;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            Result result;
            result.error = QStringLiteral("无法写入临时文件");
            onFinished(result);
            return;
        }
        file.write(data);
        file.close();
        beginSeparation(path);
    });
}

void StemDialog::onDownloadProgress(qint64 received, qint64 total)
{
    if (total <= 0) {
        setStage(QStringLiteral("正在下载音频…"), 0);
        return;
    }
    const int percent = static_cast<int>(
        qBound<qint64>(0, received * 20 / total, qint64(20)));
    setStage(QStringLiteral("正在下载音频… %1%").arg(static_cast<int>(received * 100 / total)),
             percent);
}

void StemDialog::beginSeparation(const QString &path)
{
    if (m_workDir.isEmpty()) {
        // 缓存按文件指纹（路径 + 大小 + 修改时间）分目录，同一首歌不必重复计算。
        const QFileInfo info(path);
        const QString stamp = QStringLiteral("%1|%2|%3")
                                  .arg(info.absoluteFilePath())
                                  .arg(info.size())
                                  .arg(info.lastModified().toMSecsSinceEpoch());
        m_workDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                    + QStringLiteral("/jsspace-stem/")
                    + QString::fromLatin1(
                          QCryptographicHash::hash(stamp.toUtf8(), QCryptographicHash::Md5).toHex());
    }
    QDir().mkpath(m_workDir);

    // 命中旧结果时直接复用，省掉解码与推理。
    const QString cachedVocals = m_workDir + QStringLiteral("/vocals.wav");
    const QString cachedInst = m_workDir + QStringLiteral("/instrumental.wav");
    if (QFileInfo(cachedVocals).size() > 1024 && QFileInfo(cachedInst).size() > 1024) {
        setStage(QStringLiteral("正在载入上次的分轨结果…"), 96);
        Result cached;
        cached.ok = true;
        cached.vocalsPath = cachedVocals;
        cached.instPath = cachedInst;
        cached.provider = QStringLiteral("缓存");
        onFinished(cached);
        return;
    }

    if (!stem::MdxSeparator::engineAvailable()) {
        Result result;
        result.error = QStringLiteral("当前构建未内置分轨引擎，请更新到最新版本");
        onFinished(result);
        return;
    }
    const QString modelPath = stem::MdxSeparator::defaultModelPath();
    if (!QFileInfo::exists(modelPath)) {
        Result result;
        result.error = QStringLiteral("缺少分轨模型文件：%1").arg(modelPath);
        onFinished(result);
        return;
    }

    setStage(QStringLiteral("正在解码音频…"), 22);
    stem::AudioClip clip;
    QString decodeError;
    {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool decoded = stem::decodeAudio(path, &clip, &decodeError);
        QApplication::restoreOverrideCursor();
        if (!decoded) {
            Result result;
            result.error = decodeError.isEmpty() ? QStringLiteral("音频解码失败") : decodeError;
            onFinished(result);
            return;
        }
    }
    if (clip.samples.size() / 2 > 44100LL * 720) {
        Result result;
        result.error = QStringLiteral("音频超过 12 分钟，本机分轨会占用过多内存，请先裁剪");
        onFinished(result);
        return;
    }

    setStage(QStringLiteral("正在加载分轨模型…"), 28);

    auto *watcher = new QFutureWatcher<Result>(this);
    m_watcher = watcher;
    connect(watcher, &QFutureWatcher<Result>::finished, this,
            [this, watcher]() { onFinished(watcher->result()); });

    const QString outDir = m_workDir;
    const bool useGpu = QSettings().value(QStringLiteral("stem/gpu"), true).toBool();
    std::vector<float> mix = std::move(clip.samples);
    std::atomic_bool *cancel = &m_cancelFlag;
    watcher->setFuture(QtConcurrent::run([this, outDir, modelPath, useGpu, cancel,
                                          mix = std::move(mix)]() {
        Result result;
        stem::MdxSeparator separator;
        QString error;
        if (!separator.load(modelPath, useGpu, &error)) {
            result.error = error;
            return result;
        }
        std::vector<float> vocals;
        auto lastReported = std::make_shared<int>(-1);
        auto provider = std::make_shared<QString>(separator.activeProvider());
        auto progress = [this, lastReported, provider](int percent) {
            if (*lastReported == percent) {
                return;
            }
            *lastReported = percent;
            QMetaObject::invokeMethod(
                this,
                [this, percent, provider]() {
                    setStage(QStringLiteral("AI 分轨中 %1%（%2）").arg(percent).arg(*provider),
                             28 + percent * 66 / 100);
                },
                Qt::QueuedConnection);
        };
        if (!separator.separate(mix, progress, cancel, &vocals, &error)) {
            result.error = error;
            result.gpuError = separator.gpuError();
            return result;
        }
        result.provider = separator.activeProvider();
        result.gpuError = separator.gpuError();

        std::vector<float> inst(mix.size(), 0.0f);
        for (size_t i = 0; i < mix.size(); ++i) {
            inst[i] = mix[i] - vocals[i];
        }
        const long long frames = static_cast<long long>(mix.size() / 2);
        result.vocalsPath = outDir + QStringLiteral("/vocals.wav");
        result.instPath = outDir + QStringLiteral("/instrumental.wav");
        if (!stem::writeWav16(result.vocalsPath, vocals.data(), frames, 44100, 2, &error)
            || !stem::writeWav16(result.instPath, inst.data(), frames, 44100, 2, &error)) {
            result.error = error;
            return result;
        }
        result.ok = true;
        return result;
    }));
}

void StemDialog::onFinished(const Result &result)
{
    m_done = result.ok;
    if (!result.ok) {
        setStage(QStringLiteral("分轨失败"), 0);
        if (m_progress) {
            m_progress->hide();
        }
        if (m_cancelButton) {
            m_cancelButton->setText(QStringLiteral("关闭"));
        }
        QMessageBox::warning(this, QStringLiteral("AI 分轨"), result.error);
        return;
    }

    m_vocalsPath = result.vocalsPath;
    m_instPath = result.instPath;
    const bool accelerated = result.provider == QLatin1String("DirectML");
    if (result.provider == QLatin1String("缓存")) {
        setStage(QStringLiteral("分轨完成（复用本地缓存，未重新计算）"), 100);
    } else {
        setStage(accelerated ? QStringLiteral("分轨完成（DirectML 显卡加速）")
                             : QStringLiteral("分轨完成（CPU 计算）"),
                 100);
    }
    if (m_hint && !result.gpuError.isEmpty()) {
        m_hint->setText(QStringLiteral("显卡加速未生效，已使用 CPU：%1").arg(result.gpuError));
    }
    if (m_cancelButton) {
        m_cancelButton->setText(QStringLiteral("关闭"));
    }
    if (m_resultBox) {
        m_resultBox->show();
    }
    if (m_vocalsPlayer) {
        m_vocalsPlayer->setSource(QUrl::fromLocalFile(m_vocalsPath));
    }
    if (m_instPlayer) {
        m_instPlayer->setSource(QUrl::fromLocalFile(m_instPath));
    }
    applyVolume();
    adjustSize();
}

void StemDialog::togglePlay()
{
    if (!m_vocalsPlayer || !m_instPlayer) {
        return;
    }
    if (m_playing) {
        m_vocalsPlayer->pause();
        m_instPlayer->pause();
        m_playing = false;
        if (m_tick) {
            m_tick->stop();
        }
        m_playButton->setText(QStringLiteral("播放"));
        return;
    }
    const qint64 position = m_seek ? m_seek->value() : 0;
    m_vocalsPlayer->setPosition(position);
    m_instPlayer->setPosition(position);
    // 双轨试听会接管声音输出，此时才需要暂停其它播放。
    emit playbackStarted();
    m_vocalsPlayer->play();
    m_instPlayer->play();
    m_playing = true;
    m_playButton->setText(QStringLiteral("暂停"));
    if (m_tick) {
        m_tick->start();
    }
}

void StemDialog::updateTransport()
{
    if (!m_vocalsPlayer || !m_seek) {
        return;
    }
    const qint64 position = m_vocalsPlayer->position();
    if (!m_seeking) {
        m_seek->setValue(static_cast<int>(position));
    }
    if (m_time) {
        m_time->setText(formatTime(static_cast<int>(position)) + QStringLiteral(" / ")
                        + formatTime(m_durationMs));
    }
    const bool playing = m_vocalsPlayer->playbackState() == QMediaPlayer::PlayingState;
    if (playing != m_playing) {
        m_playing = playing;
        m_playButton->setText(playing ? QStringLiteral("暂停")
                                      : QStringLiteral("播放"));
    }
    if (!playing) {
        m_tick->stop();
    }
}

void StemDialog::applyVolume()
{
    if (m_vocalsOutput && m_vocalsVolume) {
        m_vocalsOutput->setVolume(m_vocalsMute && m_vocalsMute->isChecked()
                                      ? 0.0
                                      : m_vocalsVolume->value() / 100.0);
    }
    if (m_instOutput && m_instVolume) {
        m_instOutput->setVolume(m_instMute && m_instMute->isChecked()
                                    ? 0.0
                                    : m_instVolume->value() / 100.0);
    }
}

void StemDialog::exportStems(bool mp3)
{
    if (m_vocalsPath.isEmpty() || m_instPath.isEmpty()) {
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择导出目录"),
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (dir.isEmpty()) {
        return;
    }
    const QString base = safeFileName(m_title);
    const QString vocalsTarget =
        QDir(dir).filePath(base + QStringLiteral("-人声.") + (mp3 ? "mp3" : "wav"));
    const QString instTarget =
        QDir(dir).filePath(base + QStringLiteral("-伴奏.") + (mp3 ? "mp3" : "wav"));

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    bool ok = true;
    if (!mp3) {
        QFile::remove(vocalsTarget);
        QFile::remove(instTarget);
        ok = QFile::copy(m_vocalsPath, vocalsTarget) && QFile::copy(m_instPath, instTarget);
        if (!ok) {
            error = QStringLiteral("无法写入导出文件");
        }
    } else {
        const QStringList sources = {m_vocalsPath, m_instPath};
        const QStringList targets = {vocalsTarget, instTarget};
        for (int i = 0; i < sources.size() && ok; ++i) {
            stem::AudioClip clip;
            if (!stem::decodeAudio(sources[i], &clip, &error)) {
                ok = false;
                break;
            }
            ok = stem::writeMp3(targets[i], clip.samples.data(),
                                static_cast<long long>(clip.samples.size() / 2), 44100, 2, 192,
                                &error);
        }
    }
    QApplication::restoreOverrideCursor();

    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
        return;
    }
    QMessageBox::information(this, QStringLiteral("导出完成"),
                             QStringLiteral("已导出到：\n%1").arg(dir));
}
