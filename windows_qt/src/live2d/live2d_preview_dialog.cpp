#include "live2d_preview_dialog.h"

#include "lpk_import.h"
#include "live2d_window.h"

#include <QApplication>
#include <QCursor>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QString modelAssetsRoot()
{
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty()) {
        return QDir(appData).filePath(QStringLiteral("JSSpace/JSSpace/live2d-assets"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("live2d-assets"));
}

/// 是否是真正可用的模型描述（必须带 FileReferences.Moc）。
/// 解密失败残留的目录、控制器配置都会在这里被排除，避免加载时崩。
bool isRealModelJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return false;
    }
    const QJsonObject refs = doc.object().value(QStringLiteral("FileReferences")).toObject();
    return !refs.value(QStringLiteral("Moc")).toString().isEmpty();
}

/// 在目录里找第一个可用的 .model3.json（最多下探 3 层）。
QString findModelJson(const QString &dir, int depth = 0)
{
    QDir d(dir);
    const QFileInfoList files = d.entryInfoList({QStringLiteral("*.model3.json")}, QDir::Files);
    for (const QFileInfo &file : files) {
        if (isRealModelJson(file.absoluteFilePath())) {
            return file.absoluteFilePath();
        }
    }
    if (depth >= 3) {
        return {};
    }
    const QFileInfoList subs = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &sub : subs) {
        const QString found = findModelJson(sub.absoluteFilePath(), depth + 1);
        if (!found.isEmpty()) {
            return found;
        }
    }
    return {};
}

} // namespace

Live2DPreviewDialog::Live2DPreviewDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("本地桌宠预览"));
    setMinimumSize(920, 620);
    buildUi();
    reloadModels();
}

Live2DPreviewDialog::~Live2DPreviewDialog() = default;

void Live2DPreviewDialog::buildUi()
{
    setStyleSheet(QStringLiteral(
        "QDialog{background:#0b1220}"
        "QLabel{color:#cbd5e1;font-size:12px}"
        "#stage{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #10203a,stop:1 #0a1526);"
        "border:1px solid rgba(148,163,184,.18);border-radius:14px}"
        "#info{color:#94a3b8;font-size:11px}"
        "#status{color:#7dd3fc;font-size:11px}"
        "#statusError{color:#fca5a5;font-size:11px}"
        "QComboBox,QSpinBox{background:#152238;color:#e2e8f0;border:1px solid "
        "rgba(148,163,184,.24);border-radius:8px;padding:4px 8px;min-height:22px}"
        "QPushButton{background:rgba(148,163,184,.12);color:#e2e8f0;border:1px solid "
        "rgba(148,163,184,.22);border-radius:9px;padding:6px 12px}"
        "QPushButton:hover{background:rgba(148,163,184,.2)}"
        "QPushButton#primary{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #14b8a6,"
        "stop:1 #0ea5e9);color:#04211f;font-weight:700;border:none}"
        "QCheckBox{color:#cbd5e1;font-size:12px}"
        "QSlider::groove:horizontal{height:4px;background:rgba(148,163,184,.24);border-radius:2px}"
        "QSlider::sub-page:horizontal{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #38bdf8);border-radius:2px}"
        "QSlider::handle:horizontal{width:12px;height:12px;margin:-5px 0;border-radius:6px;"
        "background:#38bdf8}"));

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(14);

    // 左：舞台
    auto *stage = new QFrame(this);
    stage->setObjectName(QStringLiteral("stage"));
    auto *stageLayout = new QVBoxLayout(stage);
    stageLayout->setContentsMargins(10, 10, 10, 10);
    m_canvas = new Live2DCanvas(stage);
    m_canvas->setMinimumSize(320, 420);
    stageLayout->addWidget(m_canvas, 1, Qt::AlignCenter);
    root->addWidget(stage, 1);

    // 右：控制面板
    auto *panel = new QWidget(this);
    panel->setFixedWidth(330);
    auto *grid = new QGridLayout(panel);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);

    int row = 0;
    grid->addWidget(new QLabel(QStringLiteral("模型")), row, 0);
    m_modelBox = new QComboBox(panel);
    grid->addWidget(m_modelBox, row++, 0, 1, 2);

    auto *modelRow = new QHBoxLayout();
    auto *folderButton = new QPushButton(QStringLiteral("选文件夹…"), panel);
    auto *lpkButton = new QPushButton(QStringLiteral("导入 .lpk…"), panel);
    modelRow->addWidget(folderButton);
    modelRow->addWidget(lpkButton);
    grid->addLayout(modelRow, row++, 0, 1, 2);

    grid->addWidget(new QLabel(QStringLiteral("大小")), row, 0);
    m_scaleSlider = new QSlider(Qt::Horizontal, panel);
    m_scaleSlider->setRange(60, 200);
    m_scaleSlider->setValue(100);
    grid->addWidget(m_scaleSlider, row++, 1);

    grid->addWidget(new QLabel(QStringLiteral("动作组")), row, 0);
    m_groupBox = new QComboBox(panel);
    grid->addWidget(m_groupBox, row++, 1);

    grid->addWidget(new QLabel(QStringLiteral("序号")), row, 0);
    auto *playRow = new QHBoxLayout();
    m_indexSpin = new QSpinBox(panel);
    m_indexSpin->setRange(0, 99);
    auto *playButton = new QPushButton(QStringLiteral("播放"), panel);
    playRow->addWidget(m_indexSpin, 1);
    playRow->addWidget(playButton);
    grid->addLayout(playRow, row++, 1);

    grid->addWidget(new QLabel(QStringLiteral("表情")), row, 0);
    auto *exprRow = new QHBoxLayout();
    m_expressionBox = new QComboBox(panel);
    auto *exprButton = new QPushButton(QStringLiteral("播放"), panel);
    auto *randomButton = new QPushButton(QStringLiteral("随机"), panel);
    exprRow->addWidget(m_expressionBox, 1);
    exprRow->addWidget(exprButton);
    exprRow->addWidget(randomButton);
    grid->addLayout(exprRow, row++, 1);

    grid->addWidget(new QLabel(QStringLiteral("口型")), row, 0);
    m_mouthSlider = new QSlider(Qt::Horizontal, panel);
    m_mouthSlider->setRange(0, 100);
    m_mouthSlider->setValue(0);
    grid->addWidget(m_mouthSlider, row++, 1);

    m_followBox = new QCheckBox(QStringLiteral("视线跟随鼠标"), panel);
    grid->addWidget(m_followBox, row++, 0, 1, 2);

    auto *resetButton = new QPushButton(QStringLiteral("重置参数"), panel);
    grid->addWidget(resetButton, row++, 0, 1, 2);

    m_summonButton = new QPushButton(QStringLiteral("召唤到桌面"), panel);
    m_summonButton->setObjectName(QStringLiteral("primary"));
    grid->addWidget(m_summonButton, row++, 0, 1, 2);

    m_infoLabel = new QLabel(panel);
    m_infoLabel->setObjectName(QStringLiteral("info"));
    m_infoLabel->setWordWrap(true);
    grid->addWidget(m_infoLabel, row++, 0, 1, 2);

    m_statusLabel = new QLabel(panel);
    m_statusLabel->setObjectName(QStringLiteral("status"));
    m_statusLabel->setWordWrap(true);
    grid->addWidget(m_statusLabel, row++, 0, 1, 2);
    grid->setRowStretch(row, 1);

    root->addWidget(panel);

    // 交互
    connect(m_modelBox, &QComboBox::currentIndexChanged, this, [this]() { loadCurrentModel(); });
    connect(folderButton, &QPushButton::clicked, this, [this]() { pickModelFolder(); });
    connect(lpkButton, &QPushButton::clicked, this, [this]() { importLpk(); });
    connect(m_scaleSlider, &QSlider::valueChanged, this, [this](int v) { applyScale(v); });
    connect(playButton, &QPushButton::clicked, this, [this]() {
        if (!m_canvas->isLoaded()) {
            return;
        }
        m_canvas->playMotion(m_groupBox->currentText(), m_indexSpin->value(), 2);
    });
    connect(exprButton, &QPushButton::clicked, this, [this]() {
        if (!m_canvas->isLoaded()) {
            return;
        }
        m_canvas->setExpression(m_expressionBox->currentText(), false);
    });
    connect(randomButton, &QPushButton::clicked, this, [this]() {
        if (m_canvas->isLoaded()) {
            m_canvas->setExpression(QString(), true);
        }
    });
    connect(m_mouthSlider, &QSlider::valueChanged, this, [this](int v) {
        m_canvas->setLipSync(static_cast<float>(v) / 100.0f);
    });
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        m_canvas->resetParameters();
        m_mouthSlider->setValue(0);
        setStatus(QStringLiteral("参数已重置"));
    });
    connect(m_summonButton, &QPushButton::clicked, this, [this]() {
        if (m_currentModelJson.isEmpty()) {
            setStatus(QStringLiteral("先选一个模型"), true);
            return;
        }
        emit summonRequested(m_currentModelJson);
        setStatus(QStringLiteral("已交给主窗口召唤"));
    });

    // 视线跟随：30Hz 采样，别太频繁
    m_cursorTimer = new QTimer(this);
    m_cursorTimer->setInterval(33);
    connect(m_cursorTimer, &QTimer::timeout, this, [this]() {
        if (!m_followBox->isChecked() || !m_canvas->isLoaded()) {
            return;
        }
        const QPoint local = m_canvas->mapFromGlobal(QCursor::pos());
        const float x = (static_cast<float>(local.x()) / qMax(1, m_canvas->width())) * 2.0f - 1.0f;
        const float y = (static_cast<float>(local.y()) / qMax(1, m_canvas->height())) * 2.0f - 1.0f;
        m_canvas->setLookAt(qBound(-1.0f, x, 1.0f), qBound(-1.0f, y, 1.0f));
    });
    connect(m_followBox, &QCheckBox::toggled, this, [this](bool on) {
        if (on) {
            m_cursorTimer->start();
        } else {
            m_cursorTimer->stop();
        }
    });
}

void Live2DPreviewDialog::reloadModels()
{
    m_modelBox->blockSignals(true);
    m_modelBox->clear();
    const QString root = modelAssetsRoot();
    QDir dir(root);
    const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subs) {
        const QString json = findModelJson(sub.absoluteFilePath());
        if (json.isEmpty()) {
            continue;
        }
        m_modelBox->addItem(sub.fileName(), json);
    }
    m_modelBox->blockSignals(false);
    if (m_modelBox->count() > 0) {
        loadCurrentModel();
    } else {
        setStatus(QStringLiteral("还没有可用模型：点「导入 .lpk…」或「选文件夹…」"), true);
    }
}

void Live2DPreviewDialog::loadCurrentModel()
{
    const QString json = m_modelBox->currentData().toString();
    if (json.isEmpty()) {
        return;
    }
    m_currentModelJson = json;
    m_canvas->setModelPath(json);
    m_canvas->show();
    setStatus(QStringLiteral("正在加载：") + QFileInfo(json).fileName());
    // 加载是同步的，稍等一拍再读能力
    QTimer::singleShot(200, this, [this]() { refreshModelInfo(); });
}

void Live2DPreviewDialog::refreshModelInfo()
{
    if (!m_canvas->isLoaded()) {
        setStatus(QStringLiteral("加载失败：") + m_canvas->errorString(), true);
        return;
    }
    const QJsonObject info = m_canvas->info();
    const QJsonArray groups = info.value(QStringLiteral("motions")).toArray();
    m_groupBox->clear();
    for (const QJsonValue &value : groups) {
        m_groupBox->addItem(value.toString());
    }
    const QJsonArray expressions = info.value(QStringLiteral("expressions")).toArray();
    m_expressionBox->clear();
    for (const QJsonValue &value : expressions) {
        m_expressionBox->addItem(value.toString());
    }
    m_infoLabel->setText(QStringLiteral("画布 %1×%2 · 动作组 %3 · 表情 %4")
                             .arg(info.value(QStringLiteral("canvasWidth")).toInt())
                             .arg(info.value(QStringLiteral("canvasHeight")).toInt())
                             .arg(m_groupBox->count())
                             .arg(m_expressionBox->count()));
    setStatus(QStringLiteral("已加载"));
}

void Live2DPreviewDialog::applyScale(int percent)
{
    const int side = qBound(180, m_baseSize * percent / 100, 900);
    m_canvas->setFixedSize(side, side * 4 / 3);
    m_canvas->update();
}

void Live2DPreviewDialog::pickModelFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择模型文件夹"));
    if (dir.isEmpty()) {
        return;
    }
    const QString json = findModelJson(dir);
    if (json.isEmpty()) {
        setStatus(QStringLiteral("该目录里没有 .model3.json"), true);
        return;
    }
    m_modelBox->addItem(QFileInfo(dir).fileName(), json);
    m_modelBox->setCurrentIndex(m_modelBox->count() - 1);
    loadCurrentModel();
}

void Live2DPreviewDialog::importLpk()
{
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 .lpk 模型包"), QString(),
        QStringLiteral("Live2D 模型包 (*.lpk);;所有文件 (*.*)"));
    if (file.isEmpty()) {
        return;
    }
    setStatus(QStringLiteral("正在解密并导入…"));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const LpkImport::Result res = LpkImport::importTo(file, modelAssetsRoot(), QString(), true);
    QApplication::restoreOverrideCursor();
    if (!res.ok) {
        setStatus(QStringLiteral("导入失败：") + res.error, true);
        QMessageBox::warning(this, QStringLiteral("导入 .lpk 失败"), res.error);
        return;
    }
    setStatus(QStringLiteral("导入完成：%1（动作 %2，表情 %3）")
                  .arg(res.name)
                  .arg(res.motions)
                  .arg(res.expressions));
    reloadModels();
    const int index = m_modelBox->findText(res.name);
    if (index >= 0) {
        m_modelBox->setCurrentIndex(index);
    }
}

void Live2DPreviewDialog::setStatus(const QString &text, bool error)
{
    m_statusLabel->setObjectName(error ? QStringLiteral("statusError")
                                       : QStringLiteral("status"));
    m_statusLabel->setStyleSheet(error ? QStringLiteral("color:#fca5a5;font-size:11px")
                                       : QStringLiteral("color:#7dd3fc;font-size:11px"));
    m_statusLabel->setText(text);
}
