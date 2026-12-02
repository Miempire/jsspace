#pragma once

#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMainWindow>
#include <QRect>
#include <QString>
#include <QUrl>

class QAction;
class QLabel;
class QProgressBar;
class QPushButton;
class QSystemTrayIcon;
class QVBoxLayout;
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
    void buildShell();
    void buildWebView();
    void buildNotifications();
    void injectNotificationBridge();
    void refreshShell();
    void applyShell(const QJsonObject &data);
    void rebuildCapsules(const QJsonArray &items, const QJsonArray &more);
    void openUserPage();
    QIcon makeAppIcon();
    void applyDarkTitleBar();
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
    QWidget *m_sidebar = nullptr;
    QLabel *m_logoLabel = nullptr;
    QLabel *m_brandLabel = nullptr;
    QPushButton *m_avatarButton = nullptr;
    QVBoxLayout *m_navLayout = nullptr;
    QList<QPushButton *> m_capsules;
    QPushButton *m_moreToggle = nullptr;
    QWidget *m_moreBox = nullptr;
    bool m_moreOpen = false;
    QString m_userUrl;
    QUrl m_homeUrl;
    QRect m_windowedGeometry;
    bool m_showingError = false;
    bool m_forceQuit = false;
};
