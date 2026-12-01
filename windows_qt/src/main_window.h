#pragma once

#include <QList>
#include <QMainWindow>
#include <QRect>
#include <QUrl>

class QAction;
class QProgressBar;
class QSystemTrayIcon;
class QWebChannel;
class QWebEngineDownloadRequest;
class QWebEngineProfile;
class QWebEngineView;
class Notifier;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildBottomBar();
    void buildWebView();
    void buildNotifications();
    void injectNotificationBridge();
    void showFromTray();
    void navigateTo(const QUrl &url);
    void updateNavigationState();
    void updateTabHighlight(const QUrl &url);
    void handleDownload(QWebEngineDownloadRequest *download);
    void showLoadError();
    void setFullScreenMode(bool on);

    QWebEngineProfile *m_profile = nullptr;
    QWebEngineView *m_view = nullptr;
    QProgressBar *m_progress = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QWebChannel *m_channel = nullptr;
    Notifier *m_notifier = nullptr;
    QAction *m_backAction = nullptr;
    QAction *m_forwardAction = nullptr;
    QAction *m_reloadAction = nullptr;
    QList<QAction *> m_tabActions;
    QUrl m_homeUrl;
    QRect m_windowedGeometry;
    bool m_showingError = false;
    bool m_forceQuit = false;
};
