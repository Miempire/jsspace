#pragma once

#include <QByteArray>
#include <QDialog>
#include <QUrl>

class JsspaceCefView;
class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QWidget;
class QEvent;

/// 复用 CEF 加载器，但完全不接入主窗口通知/文件/桌宠等开放接口。
///
/// 独立顶层窗口：不设父窗口，主窗口最小化或隐藏到托盘时不会被系统一起收起。
/// 自绘标题栏与窗口按钮（置顶 / 最小化 / 最大化 / 关闭），并通过 DWM 接口
/// 接管圆角、边框颜色与深浅色模式，配合 WM_NCCALCSIZE / WM_NCHITTEST 保留
/// 系统阴影、贴靠与最大化动画。
class MiniAppDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MiniAppDialog(const QUrl &serverOrigin, QWidget *parent = nullptr);
    ~MiniAppDialog() override;

    bool isPinned() const { return m_pinned; }

protected:
    void changeEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

private:
    void buildTitleBar();
    void publishActive(bool active);
    void setStatusVisible(bool visible);
    void applyNativeFrame();
    void applyDwmFrame();
    void applyThemeIcons();
    void setPinned(bool on);
    void toggleMaximized();
    void updateWindowButtons();
    void enterFullScreen();
    void exitFullScreen();
    void restoreGeometryOrDefault();
    void saveGeometryNow();

    JsspaceCefView *m_view = nullptr;
    QWidget *m_titleBar = nullptr;
    QWidget *m_statusBar = nullptr;
    QLabel *m_markLabel = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_homeButton = nullptr;
    QPushButton *m_backButton = nullptr;
    QPushButton *m_reloadButton = nullptr;
    QPushButton *m_pinButton = nullptr;
    QPushButton *m_minButton = nullptr;
    QPushButton *m_maxButton = nullptr;
    QPushButton *m_closeButton = nullptr;
    QTimer *m_statusHideTimer = nullptr;
    QUrl m_storeUrl;
    bool m_pinned = false;
    bool m_statusWanted = true;
    bool m_nativeFrameApplied = false;
    bool m_wasMaximized = false;
};
