#pragma once

#include <QDialog>
#include <QUrl>

class JsspaceCefView;
class QLabel;
class QProgressBar;
class QEvent;

/// 复用 CEF 加载器，但完全不接入主窗口通知/文件/桌宠等开放接口。
class MiniAppDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MiniAppDialog(const QUrl &serverOrigin, QWidget *parent = nullptr);

protected:
    void changeEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void publishActive(bool active);
    JsspaceCefView *m_view = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_progress = nullptr;
    QUrl m_storeUrl;
};
