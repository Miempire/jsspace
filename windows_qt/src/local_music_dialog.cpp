#include "local_music_dialog.h"

#include <QAudioOutput>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMediaPlayer>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include "stem/stem_dialog.h"

namespace {

const QStringList kAudioFilters = {
    QStringLiteral("*.mp3"), QStringLiteral("*.wav"), QStringLiteral("*.flac"),
    QStringLiteral("*.m4a"), QStringLiteral("*.aac"), QStringLiteral("*.ogg"),
    QStringLiteral("*.opus"),
};

QString formatTime(qint64 milliseconds)
{
    if (milliseconds <= 0) {
        return QStringLiteral("0:00");
    }
    const qint64 total = milliseconds / 1000;
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}

QString displayName(const QString &path)
{
    return QFileInfo(path).completeBaseName();
}

} // namespace

LocalMusicDialog::LocalMusicDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("本地音乐"));
    resize(640, 520);
    setupUi();
    loadLibrary();
}

LocalMusicDialog::~LocalMusicDialog()
{
    if (m_tick) {
        m_tick->stop();
    }
    if (m_player) {
        m_player->stop();
    }
}

void LocalMusicDialog::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("本地音乐"), this);
    title->setStyleSheet(QStringLiteral("font-size:17px;font-weight:700;"));
    root->addWidget(title);

    m_hint = new QLabel(
        QStringLiteral("本机曲目只在你自己的设备上播放；分轨在本机完成，音频不会上传。"),
        this);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color:#64748b;font-size:12px;"));
    root->addWidget(m_hint);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setAlternatingRowColors(true);
    // 交替行必须显式给深色，否则会落回系统浅色调色板（偶数行发白）。
    m_list->setStyleSheet(QStringLiteral(
        "QListWidget{background:#0a1421;alternate-background-color:#0c1828;"
        "border:1px solid rgba(148,163,184,.18);border-radius:10px;color:#dbe6f2;"
        "selection-background-color:#14395c;outline:none;}"
        "QListWidget::item{padding:8px 10px;}"));
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        playPath(selectedPath());
    });
    root->addWidget(m_list, 1);

    auto *actions = new QHBoxLayout();
    actions->setSpacing(8);
    auto *scanButton = new QPushButton(QStringLiteral("扫描音乐目录"), this);
    auto *addButton = new QPushButton(QStringLiteral("添加文件…"), this);
    auto *removeButton = new QPushButton(QStringLiteral("从列表移除"), this);
    m_stemButton = new QPushButton(QStringLiteral("AI 分轨 / 试听"), this);
    actions->addWidget(scanButton);
    actions->addWidget(addButton);
    actions->addWidget(removeButton);
    actions->addStretch(1);
    actions->addWidget(m_stemButton);
    root->addLayout(actions);

    auto *transport = new QHBoxLayout();
    transport->setSpacing(10);
    m_playButton = new QPushButton(QStringLiteral("播放"), this);
    m_playButton->setMinimumWidth(76);
    m_seek = new QSlider(Qt::Horizontal, this);
    m_seek->setRange(0, 0);
    m_time = new QLabel(QStringLiteral("0:00 / 0:00"), this);
    m_time->setMinimumWidth(96);
    m_time->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    transport->addWidget(m_playButton);
    transport->addWidget(m_seek, 1);
    transport->addWidget(m_time);
    root->addLayout(transport);

    m_player = new QMediaPlayer(this);
    m_output = new QAudioOutput(this);
    m_output->setVolume(0.9f);
    m_player->setAudioOutput(m_output);

    connect(m_playButton, &QPushButton::clicked, this, [this]() { togglePlay(); });
    connect(scanButton, &QPushButton::clicked, this, [this]() { scanMusicFolder(); });
    connect(addButton, &QPushButton::clicked, this, [this]() { addFiles(); });
    connect(removeButton, &QPushButton::clicked, this, [this]() { removeSelected(); });
    connect(m_stemButton, &QPushButton::clicked, this, [this]() { openStem(); });
    connect(m_seek, &QSlider::sliderMoved, this, [this](int value) {
        m_seeking = true;
        m_player->setPosition(value);
        m_seeking = false;
    });
    connect(m_player, &QMediaPlayer::positionChanged, this,
            [this](qint64) { updateTransport(); });
    connect(m_player, &QMediaPlayer::durationChanged, this,
            [this](qint64) { updateTransport(); });
    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                m_playButton->setText(state == QMediaPlayer::PlayingState
                                          ? QStringLiteral("暂停")
                                          : QStringLiteral("播放"));
            });
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia) {
                    nextTrack();
                }
            });
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &message) {
                if (message.isEmpty()) {
                    return;
                }
                m_hint->setText(QStringLiteral("播放失败：%1").arg(message));
            });

    m_tick = new QTimer(this);
    m_tick->setInterval(500);
    connect(m_tick, &QTimer::timeout, this, [this]() { updateTransport(); });
    m_tick->start();

    setStyleSheet(QStringLiteral(
        "QDialog{background:#0f172a}"
        "QLabel{color:#cbd5e1}"
        "QListWidget{background:#111c2f;color:#e2e8f0;border:1px solid rgba(148,163,184,.18);"
        "border-radius:10px;padding:4px}"
        "QListWidget::item{padding:8px 6px;border-radius:8px}"
        "QListWidget::item:selected{background:#1e3350;color:#f8fafc}"
        "QPushButton{background:rgba(148,163,184,.14);color:#e2e8f0;border:none;"
        "border-radius:9px;padding:8px 14px}"
        "QPushButton:hover{background:rgba(148,163,184,.24)}"
        "QPushButton:disabled{color:#64748b;background:rgba(148,163,184,.08)}"
        "QSlider::groove:horizontal{height:4px;background:#1e293b;border-radius:2px}"
        "QSlider::handle:horizontal{width:12px;margin:-4px 0;border-radius:6px;"
        "background:#2dd4bf}"
        "QSlider::sub-page:horizontal{background:#0ea5e9;border-radius:2px}"));
}

void LocalMusicDialog::loadLibrary()
{
    m_tracks = QSettings().value(QStringLiteral("localMusic/files")).toStringList();
    QStringList existing;
    for (const QString &path : m_tracks) {
        if (QFileInfo::exists(path)) {
            existing.append(path);
        }
    }
    m_tracks = existing;
    saveLibrary();

    m_list->clear();
    for (const QString &path : m_tracks) {
        auto *item = new QListWidgetItem(displayName(path), m_list);
        item->setData(Qt::UserRole, path);
        item->setToolTip(path);
    }
    refreshHint();
    // 首次使用时自动扫描一次系统音乐目录，省掉手动添加。
    if (m_tracks.isEmpty()) {
        scanMusicFolder();
    }
}

void LocalMusicDialog::saveLibrary()
{
    QSettings().setValue(QStringLiteral("localMusic/files"), m_tracks);
}

void LocalMusicDialog::scanMusicFolder()
{
    const QString root = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (root.isEmpty() || !QDir(root).exists()) {
        m_hint->setText(QStringLiteral("没有找到系统音乐目录，可以手动添加音频文件。"));
        return;
    }
    int added = 0;
    QDirIterator it(root, kAudioFilters, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = QFileInfo(it.next()).absoluteFilePath();
        if (m_tracks.contains(path)) {
            continue;
        }
        m_tracks.append(path);
        auto *item = new QListWidgetItem(displayName(path), m_list);
        item->setData(Qt::UserRole, path);
        item->setToolTip(path);
        added++;
    }
    saveLibrary();
    refreshHint();
    m_hint->setText(added > 0
                        ? QStringLiteral("已从系统音乐目录添加 %1 首曲目。").arg(added)
                        : QStringLiteral("系统音乐目录里没有发现新的音频文件。"));
}

void LocalMusicDialog::addFiles()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("添加本地音乐"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        QStringLiteral("音频文件 (*.mp3 *.wav *.flac *.m4a *.aac *.ogg *.opus);;所有文件 (*.*)"));
    int added = 0;
    for (const QString &path : paths) {
        const QString absolute = QFileInfo(path).absoluteFilePath();
        if (m_tracks.contains(absolute)) {
            continue;
        }
        m_tracks.append(absolute);
        auto *item = new QListWidgetItem(displayName(absolute), m_list);
        item->setData(Qt::UserRole, absolute);
        item->setToolTip(absolute);
        added++;
    }
    if (added > 0) {
        saveLibrary();
        refreshHint();
        m_hint->setText(QStringLiteral("已添加 %1 首曲目。").arg(added));
    }
}

void LocalMusicDialog::removeSelected()
{
    const QString path = selectedPath();
    if (path.isEmpty()) {
        return;
    }
    if (path == m_current) {
        m_player->stop();
        m_current.clear();
    }
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        if (item->data(Qt::UserRole).toString() == path) {
            delete m_list->takeItem(i);
            break;
        }
    }
    m_tracks.removeAll(path);
    saveLibrary();
    refreshHint();
}

QString LocalMusicDialog::selectedPath() const
{
    QListWidgetItem *item = m_list->currentItem();
    if (!item) {
        return QString();
    }
    return item->data(Qt::UserRole).toString();
}

void LocalMusicDialog::playPath(const QString &path)
{
    if (path.isEmpty()) {
        return;
    }
    m_current = path;
    m_player->setSource(QUrl::fromLocalFile(path));
    // 本机播放会接管声音输出，交给外部暂停网页音乐。
    emit playbackStarted();
    m_player->play();
    updateTransport();
}

void LocalMusicDialog::togglePlay()
{
    if (m_current.isEmpty() || m_player->source().isEmpty()) {
        const QString path = selectedPath().isEmpty() ? m_tracks.value(0) : selectedPath();
        if (path.isEmpty()) {
            m_hint->setText(QStringLiteral("先添加或扫描一些本地音乐吧。"));
            return;
        }
        playPath(path);
        return;
    }
    if (m_player->playbackState() == QMediaPlayer::PlayingState) {
        m_player->pause();
        return;
    }
    emit playbackStarted();
    m_player->play();
}

void LocalMusicDialog::nextTrack()
{
    const int index = m_tracks.indexOf(m_current);
    if (m_tracks.isEmpty()) {
        return;
    }
    const int next = index < 0 ? 0 : (index + 1) % m_tracks.size();
    playPath(m_tracks.at(next));
}

void LocalMusicDialog::updateTransport()
{
    const qint64 duration = m_player->duration();
    const qint64 position = m_player->position();
    if (duration > 0) {
        m_seek->setRange(0, static_cast<int>(duration));
        if (!m_seeking) {
            m_seek->setValue(static_cast<int>(position));
        }
    } else {
        m_seek->setRange(0, 0);
    }
    m_time->setText(formatTime(position) + QStringLiteral(" / ") + formatTime(duration));
}

void LocalMusicDialog::openStem()
{
    const QString path = selectedPath().isEmpty() ? m_current : selectedPath();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        m_hint->setText(QStringLiteral("先选中一首歌再分轨。"));
        return;
    }
    auto *dialog = new StemDialog(displayName(path), path, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // 分轨结果开始播放时才停掉本机播放，分轨计算期间可以继续听歌。
    connect(dialog, &StemDialog::playbackStarted, this,
            [this]() { m_player->pause(); });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void LocalMusicDialog::refreshHint()
{
    m_stemButton->setEnabled(!m_tracks.isEmpty());
    m_playButton->setEnabled(!m_tracks.isEmpty());
    if (m_tracks.isEmpty()) {
        m_hint->setText(
            QStringLiteral("本机还没有音乐：点「扫描音乐目录」或「添加文件…」。分轨在本机完成，音频不会上传。"));
    } else {
        m_hint->setText(QStringLiteral("共 %1 首曲目。分轨在后台进行，期间可以继续播放。")
                            .arg(m_tracks.size()));
    }
}
