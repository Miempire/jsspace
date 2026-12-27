#pragma once

#include <QByteArray>
#include <QColor>
#include <QElapsedTimer>
#include <QIcon>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMainWindow>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QAction;
class QEvent;
class QGraphicsDropShadowEffect;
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

/// 客户端原生界面配色：由站点当前外观预设（CSS 变量）解析而来。
/// 动态主题由定时器按站点关键帧插值，静态主题直接取页面计算值。
struct ClientTheme
{
    QString key = QStringLiteral("classic");
    bool light = false;
    bool animated = false;
    QColor bg{0x0a, 0x0f, 0x14};
    QColor surface{0x11, 0x18, 0x21};
    QColor surface2{0x16, 0x20, 0x2b};
    QColor surface3{0x1c, 0x28, 0x36};
    QColor border{0x23, 0x32, 0x41};
    QColor text{0xe7, 0xee, 0xf5};
    QColor muted{0x90, 0xa4, 0xb5};
    QColor accent{0x5e, 0xea, 0xd4};
    QColor accentDim{0x2d, 0xd4, 0xbf};
    QColor accentInk{0x04, 0x21, 0x1c};
    QColor blue{0x8b, 0xa7, 0xff};
    QColor danger{0xf8, 0x71, 0x71};
};
class JsspaceCefView;
class MiniAppDialog;
class CustomWindow;
class PetWindow;
class Live2DWindow;
class AssetService;
class MediaSession;
class Notifier;
class ProxyService;
class Updater;
class VideoPlayerDialog;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    /// 处理资源管理器右键菜单传来的参数（--shell-action=... 文件路径）。
    void showShellAction(const QStringList &arguments);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

private:
    void buildBottomBar();
    void buildShell();
    /// 自绘主窗口标题栏（标题、置顶、最小化、最大化、关闭）。
    void buildTitleBar();
    void applyTitleBarIcons();
    void updateTitleBarButtons();
    void toggleMaximizedWindow();
    void setWindowPinned(bool on);
    void updateWindowTitleLabel();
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
    /// 对当前正在播放的曲目做本机 AI 分轨。
    void openStemForCurrentTrack();
    /// 选择本地音频文件做本机 AI 分轨。
    void openStemForLocalFile();
    /// 打开「本地音乐」窗口（侧栏入口）：本机曲库、播放与后台分轨。
    void openLocalMusic();
    void refreshShell();
    void applyShell(const QJsonObject &data);
    void rebuildCapsules(const QJsonArray &items, const QJsonArray &more);

    /// 解析页面探测到的主题信息并应用到原生界面。
    void applyShellTheme(const QJsonObject &theme);
    /// 拉取站点公开的外观接口，发现后台换了主题时同步原生界面并刷新网页。
    void pollSiteTheme();
    /// 应用一套原生界面配色（与当前一致时跳过重刷）。
    void applyClientTheme(const ClientTheme &theme, bool force = false);
    /// 按配色生成主窗口样式表。
    QString clientThemeStyleSheet(const ClientTheme &theme) const;
    /// 按当前主题重设标题栏深浅与底色。
    void applyTitleBarTheme();
    /// 托盘菜单跟随当前主题。
    void updateTrayMenuTheme();
    /// 动态主题逐帧插值并刷新界面。
    void tickThemeAnimation();
    /// 计算动态主题在指定时刻的配色。
    ClientTheme animatedThemeFrame(const QString &key, qint64 elapsedMs) const;

    /// 打开「本地桌宠预览」对话框（侧栏入口）。
    void openLive2DPreview();

    /// 桌宠存活：把当前桌宠清单写入设置。
    void savePetSpecs();

    /// 桌宠存活：启动时按上次清单恢复。
    void restorePetSpecs();
    void openUserPage();
    void logout();
    QIcon makeAppIcon();
    void applyDarkTitleBar();
    void showFromTray();
    void navigateTo(const QUrl &url);
    void updateNavigationState();
    void updateTabHighlight(const QUrl &url);
    void handleBridgeMessage(JsspaceCefView *source, const QString &kind, const QJsonObject &data);
    void onDownloadProgress(uint id, qint64 received, qint64 total);
    void onDownloadFinished(uint id, const QString &path, bool ok, const QString &reason);
    /// 接手网页下载：原生分块并发 + 断点续传，抵抗跨运营商丢包。
    void startResumableDownload(const QString &url, const QString &suggestedName);
    void showLoadError();
    void setFullScreenMode(bool on);
    void showViewContextMenu(const QPoint &globalPos, bool editable);
    void uploadMediaFile(const QString &kind);
    void startMediaUpload(const QString &path, const QString &kind);
    void sendMediaUpload(const QString &path, const QString &kind, const QUrl &endpoint,
                         const QString &fileName, const QString &csrf,
                         const QString &cookieHeader);
    void importHtmlFile();
    void importHtmlFromPath(const QString &path);
    void applyPendingImport();

    void buildProxyMenu();
    void refreshProxyMenu();
    void openProxySettings();

    void checkForUpdates();
    void handleUpdateCheck(bool ok, bool available, const QString &version,
                           const QString &notes, const QUrl &downloadUrl,
                           const QUrl &releaseUrl, qint64 size, const QString &error);
    void promptUpdateInstall();
    void downloadUpdate();
    void installUpdate(const QString &path);

    void runShellAction(const QString &kind, const QString &path);

    // ---- 设置与网页开放接口 ----
    void openSettings();
    /// 向页面注入 window.jsSpace 开放接口（仅限站点页面或受信任的桌宠内容）。
    void injectAppBridge(JsspaceCefView *view);
    /// 桌宠窗口的拖动支持（按住空白处拖动窗口）。
    void injectPetDragHelper(JsspaceCefView *view, const QString &id);
    /// 处理网页通过 cefQuery 发来的 app 调用。
    void handleAppRequest(JsspaceCefView *source, const QJsonObject &data);
    /// 页面自检拿不到 WebGL 时调用：写入软件渲染标记并提示重启。
    void handleWebglUnavailable();
    /// 处理 window.* / pet.* 窗口相关调用。
    bool handleWindowCommand(JsspaceCefView *source, const QString &method,
                             const QJsonObject &params,
                             const std::function<void(bool, const QJsonObject &)> &reply);
    /// 处理素材导入、下载、列表与删除。
    bool handleAssetCommand(JsspaceCefView *source, const QString &method,
                            const QJsonObject &params,
                            const std::function<void(bool, const QJsonObject &)> &reply);
    /// 处理精灵桌宠的播放、移动、特效、互动与声音。
    bool handlePetCommand(JsspaceCefView *source, const QString &method,
                          const QJsonObject &params,
                          const std::function<void(bool, const QJsonObject &)> &reply);
    /// 处理 Live2D 桌宠的创建、动作、表情、视线、口型与参数。
    bool handleLive2DCommand(JsspaceCefView *source, const QString &method,
                             const QJsonObject &params,
                             const std::function<void(bool, const QJsonObject &)> &reply);
    /// 把桌宠事件转发给主页面（window.__jsspacePetEvent）。
    void dispatchPetEvent(const QString &id, const QString &type, const QJsonObject &data);
    /// 当前页面是否属于站点自身（只有同源页面能调用开放接口）。
    bool isTrustedPage(const QUrl &url) const;
    /// 关闭并清理所有由网页创建的窗口。
    void closeCustomWindows();
    /// 关闭并清理所有由网页创建的精灵桌宠。
    void closePetWindows();
    /// 按 id 找到桌宠；id 为空时仅在只有一个桌宠时返回它。
    PetWindow *findPet(const QJsonObject &params) const;
    /// 懒加载素材服务。
    AssetService *assetService();

    JsspaceCefView *m_view = nullptr;
    QProgressBar *m_progress = nullptr;
    QWidget *m_musicBar = nullptr;
    QLabel *m_musicTitle = nullptr;
    QLabel *m_musicArtist = nullptr;
    QLabel *m_musicTime = nullptr;
    QPushButton *m_musicPlay = nullptr;
    QPushButton *m_musicStem = nullptr;
    QSlider *m_musicSeek = nullptr;
    QSlider *m_musicVolume = nullptr;
    QTimer *m_musicTimer = nullptr;
    QShortcut *m_escShortcut = nullptr;
    bool m_musicSeeking = false;
    bool m_musicDismissed = false;
    bool m_musicPlaying = false;
    QString m_musicTrackUrl;
    QString m_musicTrackTitle;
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
    MediaSession *m_mediaSession = nullptr;
    Notifier *m_notifier = nullptr;
    VideoPlayerDialog *m_videoPlayer = nullptr;
    Updater *m_updater = nullptr;
    bool m_downloadingUpdate = false;
    QString m_updateVersion;
    QString m_updateNotes;
    QUrl m_updateDownloadUrl;
    QUrl m_updateReleaseUrl;
    qint64 m_updateSize = 0;
    QAction *m_backAction = nullptr;
    QAction *m_forwardAction = nullptr;
    QAction *m_reloadAction = nullptr;
    QWidget *m_sidebar = nullptr;
    /// 独立的小程序中心窗口：不设父窗口，主窗口隐藏到托盘时仍可独立显示。
    QPointer<MiniAppDialog> m_miniAppCenter;
    /// 自绘主窗口标题栏。
    QWidget *m_titleBar = nullptr;
    QLabel *m_windowTitleLabel = nullptr;
    QPushButton *m_winPinButton = nullptr;
    QPushButton *m_winMinButton = nullptr;
    QPushButton *m_winMaxButton = nullptr;
    QPushButton *m_winCloseButton = nullptr;
    bool m_windowPinned = false;
    qint64 m_titleIconStamp = 0;
    QLabel *m_logoLabel = nullptr;
    QLabel *m_brandLabel = nullptr;
    QPushButton *m_avatarButton = nullptr;
    QPushButton *m_logoutButton = nullptr;
    QVBoxLayout *m_navLayout = nullptr;
    QList<QPushButton *> m_capsules;
    QHash<uint, QProgressBar *> m_downloadBars;
    /// 原生下载任务的自增 id，避开 CEF 的下载 id。
    uint m_nextDownloadId = 0x40000000u;
    QPushButton *m_moreToggle = nullptr;
    QWidget *m_moreBox = nullptr;
    bool m_moreOpen = false;
    QString m_userUrl;
    /// 上一次导航结构的指纹，用于跳过重复的侧栏重建。
    QString m_shellSignature;
    /// 当前站点主题与原生界面配色。
    ClientTheme m_theme;
    QString m_siteThemeKey;
    QString m_themeAnimatedKey;
    QTimer *m_themeTimer = nullptr;
    QElapsedTimer m_themeClock;
    QGraphicsDropShadowEffect *m_logoGlow = nullptr;
    /// 页面快照去重：同一地址短时间内不重复序列化 DOM。
    QString m_lastSnapshotKey;
    qint64 m_lastSnapshotMs = 0;
    QUrl m_homeUrl;
    QRect m_windowedGeometry;
    bool m_showingError = false;
    bool m_forceQuit = false;
    QNetworkAccessManager *m_network = nullptr;
    QJsonObject m_pendingImport;
    bool m_pendingImportActive = false;
    QString m_pendingShellAction;
    QString m_pendingShellPath;
    bool m_pageReady = false;

    // 网页开放接口创建的桌面窗口（id -> 窗口），以及它们的视图集合。
    QHash<QString, CustomWindow *> m_customWindows;
    QSet<JsspaceCefView *> m_customViews;
    int m_customWindowSeq = 0;

    // 精灵桌宠（sprite 模式）与素材服务。
    QHash<QString, PetWindow *> m_petWindows;
    bool m_petSpecsRestored = false;
    AssetService *m_assets = nullptr;
};
