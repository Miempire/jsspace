#pragma once

#include <QDialog>
#include <QString>

class Live2DCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QTimer;

/// 本地桌宠预览：在客户端窗口内直接看模型，可调大小、播动作、切表情、导入 .lpk。
///
/// 走的是和桌宠完全相同的渲染路径（Live2DCanvas 离屏渲染），
/// 所以这里看着正常，召唤到桌面也正常。
class Live2DPreviewDialog : public QDialog
{
    Q_OBJECT

public:
    explicit Live2DPreviewDialog(QWidget *parent = nullptr);
    ~Live2DPreviewDialog() override;

signals:
    /// 用户点「召唤到桌面」：把当前预览的模型交给主窗口建桌宠。
    void summonRequested(const QString &modelJsonPath);

private:
    void buildUi();
    void reloadModels();
    void loadCurrentModel();
    void refreshModelInfo();
    void importLpk();
    void applyScale(int percent);
    void pickModelFolder();
    void setStatus(const QString &text, bool error = false);

    Live2DCanvas *m_canvas = nullptr;
    QComboBox *m_modelBox = nullptr;
    QComboBox *m_groupBox = nullptr;
    QSpinBox *m_indexSpin = nullptr;
    QComboBox *m_expressionBox = nullptr;
    QSlider *m_scaleSlider = nullptr;
    QSlider *m_mouthSlider = nullptr;
    QCheckBox *m_followBox = nullptr;
    QLabel *m_infoLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_summonButton = nullptr;
    QTimer *m_cursorTimer = nullptr;
    QString m_currentModelJson;
    int m_baseSize = 420;
};
