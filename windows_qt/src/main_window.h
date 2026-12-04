#pragma once

#include <QIcon>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMainWindow>
#include <QNetworkCookie>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QWebEngineView>

#include <functional>

class QAction;
class QDragEnterEvent;
class QDropEvent;
class QKeyEvent;
class QLabel;
class QMenu;
class QNetworkAccessManager;
class QProgressBar;
class QPushButton;
class QShortcut;
class QSlider;
class QSystemTrayIcon;
class QTimer;
class QVBoxLayout;
class QWebChannel;
class QWebEngineDownloadRequest;
class QWebEngineProfile;
class MediaSession;
class Notifier;
class PlayerBridge;
class ProxyService;
class VideoPlayerDialog;

/// 支持把本地网页文件拖入窗口，交给主窗口导入「我的网页」。
class WebDropView : public QWebEngineView
{
    Q_OBJECT

public:
    explicit WebDropView(QWidget *parent = nullptr);

    std::function<void(const QStringList &)> filesDropped;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void buildBottomBar();
    void buildShell();
    void buildMusicBar(QWidget *parent, QVBoxLayout *outer);
    void buildWebView();
    void buildNotifications();
    void buildTrayMenu();
    void savePageSnapshot(const QUrl &url);
    bool showCachedPage(const QUrl &url);
    void injectNotificationBridge();
    void injectVideoBridge();
    void playNativeVideo(const QString &payload);
    void injectMusicBridge();
    void pollMusicState();
    void applyMusicState(const QJsonObject &state);
    void runMusic(const QString &call);
    void refreshShell();
    void applyShell(const QJsonObject &data);
    void rebuildCapsules(const QJsonArray &items, const QJsonArray &more);
    void openUserPage();
    void logout();
    QIcon makeAppIcon();
    void applyDarkTitleBar();
    void showFromTray();
    void navigateTo(const QUrl &url);
    void updateNavigationState();
    void updateTabHighlight(const QUrl &url);
    void handleDownload(QWebEngineDownloadRequest *download);
    void showLoadError();
    void setFullScreenMode(bool on);
    void showViewContextMenu(const QPoint &pos);
    void uploadMediaFile(const QString &kind);
    void startMediaUpload(const QString &path, bool video);
    void sendMediaUpload(const QString &path, bool video, const QUrl &endpoint,
                         const QString &fileName, const QString &csrf);
    QString cookieHeaderFor(const QUrl &url) const;
    void importHtmlFile();
    void importHtmlFromPath(const QString &path);
    void applyPendingImport();

    void buildProxyMenu();
    void refreshProxyMenu();
    void openProxySettings();

    QWebEngineProfile *m_profile = nullptr;
    QWebEngineView *m_view = nullptr;
    QProgressBar *m_progress = nullptr;
    QWidget *m_musicBar = nullptr;
    QLabel *m_musicTitle = nullptr;
    QLabel *m_musicArtist = nullptr;
    QLabel *m_musicTime = nullptr;
    QPushButton *m_musicPlay = nullptr;
    QSlider *m_musicSeek = nullptr;
    QSlider *m_musicVolume = nullptr;
    QTimer *m_musicTimer = nullptr;
    QShortcut *m_escShortcut = nullptr;
    bool m_musicSeeking = false;
    bool m_musicDismissed = false;
    bool m_videoMediaActive = false;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_trayMenu = nullptr;
    QAction *m_trayBackAction = nullptr;
    QAction *m_trayMusicTitle = nullptr;
    QAction *m_trayMusicSeparator = nullptr;
    QAction *m_trayPrevAction = nullptr;
    QAction *m_trayPlayAction = nullptr;
    QAction *m_trayNextAction = nullptr;
    QAction *m_trayDndAction = nullptr;
    QAction *m_trayAutoStartAction = nullptr;
    ProxyService *m_proxy = nullptr;
    QMenu *m_proxyMenu = nullptr;
    QAction *m_proxyStatusAction = nullptr;
    QAction *m_proxyToggleAction = nullptr;
    QAction *m_proxySystemAction = nullptr;
    QMenu *m_proxyNodesMenu = nullptr;
    QWebChannel *m_channel = nullptr;
    MediaSession *m_mediaSession = nullptr;
    Notifier *m_notifier = nullptr;
    PlayerBridge *m_playerBridge = nullptr;
    VideoPlayerDialog *m_videoPlayer = nullptr;
    QAction *m_backAction = nullptr;
    QAction *m_forwardAction = nullptr;
    QAction *m_reloadAction = nullptr;
    QWidget *m_sidebar = nullptr;
    QLabel *m_logoLabel = nullptr;
    QLabel *m_brandLabel = nullptr;
    QPushButton *m_avatarButton = nullptr;
    QPushButton *m_logoutButton = nullptr;
    QVBoxLayout *m_navLayout = nullptr;
    QList<QPushButton *> m_capsules;
    QHash<QWebEngineDownloadRequest *, QProgressBar *> m_downloadBars;
    QPushButton *m_moreToggle = nullptr;
    QWidget *m_moreBox = nullptr;
    bool m_moreOpen = false;
    QString m_userUrl;
    QUrl m_homeUrl;
    QRect m_windowedGeometry;
    bool m_showingError = false;
    bool m_forceQuit = false;
    QNetworkAccessManager *m_network = nullptr;
    QList<QNetworkCookie> m_cookies;
    QJsonObject m_pendingImport;
    bool m_pendingImportActive = false;
};
