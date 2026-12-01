#include "main_window.h"

#include "notifier.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QKeySequence>
#include <QMenu>
#include <QProgressBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QToolBar>
#include <QWebChannel>
#include <QWebEngineDownloadRequest>
#include <QWebEngineFullScreenRequest>
#include <QWebEngineHistory>
#include <QWebEngineNewWindowRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

namespace {
constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 860;

/// 隐藏站点自带的顶部导航与页脚，保持原生客户端观感。
const char *kHideChromeScript = R"JS(
(function () {
  var id = 'jsspace-app-shell';
  if (document.getElementById(id)) return;
  var style = document.createElement('style');
  style.id = id;
  style.textContent = 'header.topbar{display:none!important}'
    + '.nav-backdrop,.nav-toggle{display:none!important}'
    + 'footer.footer{display:none!important}'
    + 'body{padding-top:0!important}';
  document.documentElement.appendChild(style);
})();
)JS";

QString homeUrlString()
{
    // 允许通过环境变量覆盖站点地址，默认使用正式环境。
    const QString fromEnv = qEnvironmentVariable("JSSPACE_SERVER_URL");
    return fromEnv.isEmpty() ? QStringLiteral("https://jsspace.xyz:8443") : fromEnv;
}

QString downloadDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    QDir().mkpath(dir);
    return dir;
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_homeUrl(homeUrlString())
{
    setWindowTitle(QStringLiteral("静水空间"));

    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dataDir);

    m_profile = new QWebEngineProfile(QStringLiteral("jsspace"), this);
    m_profile->setPersistentStoragePath(dataDir + QStringLiteral("/storage"));
    m_profile->setCachePath(dataDir + QStringLiteral("/cache"));
    m_profile->setHttpCacheType(QWebEngineProfile::DiskHttpCache);
    m_profile->setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);

    buildWebView();
    buildBottomBar();
    buildNotifications();

    m_progress = new QProgressBar(this);
    m_progress->setMaximumWidth(220);
    m_progress->setTextVisible(false);
    m_progress->hide();
    statusBar()->addPermanentWidget(m_progress);

    QSettings settings;
    const QByteArray geometry = settings.value(QStringLiteral("window/geometry")).toByteArray();
    if (geometry.isEmpty()) {
        resize(kDefaultWidth, kDefaultHeight);
    } else {
        restoreGeometry(geometry);
    }

    navigateTo(m_homeUrl);
}

MainWindow::~MainWindow() = default;

void MainWindow::buildWebView()
{
    auto *page = new QWebEnginePage(m_profile, this);

    QWebEngineSettings *webSettings = page->settings();
    webSettings->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, true);
    webSettings->setAttribute(QWebEngineSettings::LocalStorageEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, false);
    webSettings->setAttribute(QWebEngineSettings::ScrollAnimatorEnabled, true);

    m_view = new QWebEngineView(this);
    m_view->setPage(page);
    setCentralWidget(m_view);

    // 新窗口请求直接在同一个视图内打开，保持单窗口体验。
    connect(page, &QWebEnginePage::newWindowRequested, this,
            [this](QWebEngineNewWindowRequest &request) {
                request.openIn(m_view->page());
            });

    connect(page, &QWebEnginePage::fullScreenRequested, this,
            [this](QWebEngineFullScreenRequest request) {
                request.accept();
                setFullScreenMode(request.toggleOn());
            });

    connect(m_profile, &QWebEngineProfile::downloadRequested, this,
            &MainWindow::handleDownload);

    connect(m_view, &QWebEngineView::loadProgress, this, [this](int progress) {
        m_progress->setValue(progress);
        m_progress->setVisible(progress > 0 && progress < 100);
    });

    connect(m_view, &QWebEngineView::loadStarted, this, [this]() {
        m_progress->setValue(0);
        m_progress->show();
    });

    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        m_progress->hide();
        if (ok) {
            m_showingError = false;
            m_view->page()->runJavaScript(QString::fromUtf8(kHideChromeScript));
            injectNotificationBridge();
        } else if (!m_showingError) {
            m_showingError = true;
            showLoadError();
        }
        updateNavigationState();
    });

    connect(m_view, &QWebEngineView::urlChanged, this, [this](const QUrl &url) {
        updateTabHighlight(url);
        updateNavigationState();
    });

    connect(m_view, &QWebEngineView::titleChanged, this, [this](const QString &title) {
        setWindowTitle(title.isEmpty() ? QStringLiteral("静水空间")
                                      : QStringLiteral("%1 - 静水空间").arg(title));
    });
}

void MainWindow::buildBottomBar()
{
    // 快捷键保留，但不放置浏览器式的可见按钮。
    m_backAction = new QAction(QStringLiteral("后退"), this);
    m_backAction->setShortcut(QKeySequence::Back);
    connect(m_backAction, &QAction::triggered, m_view, &QWebEngineView::back);

    m_forwardAction = new QAction(QStringLiteral("前进"), this);
    m_forwardAction->setShortcut(QKeySequence::Forward);
    connect(m_forwardAction, &QAction::triggered, m_view, &QWebEngineView::forward);

    m_reloadAction = new QAction(QStringLiteral("刷新"), this);
    m_reloadAction->setShortcut(QKeySequence::Refresh);
    connect(m_reloadAction, &QAction::triggered, this, [this]() {
        if (m_showingError) {
            navigateTo(m_homeUrl);
        } else {
            m_view->reload();
        }
    });

    QToolBar *bar = addToolBar(QStringLiteral("导航"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    addToolBar(Qt::BottomToolBarArea, bar);

    struct Tab
    {
        const char *label;
        const char *path;
    };
    static const Tab tabs[] = {
        {"首页", "/"},
        {"文章", "/Posts"},
        {"UML", "/uml"},
        {"资源", "/Resources"},
        {"我的", "/mine"},
    };

    for (const Tab &tab : tabs) {
        QAction *action = bar->addAction(QString::fromUtf8(tab.label));
        action->setCheckable(true);
        action->setData(QString::fromUtf8(tab.path));
        const QString path = QString::fromUtf8(tab.path);
        connect(action, &QAction::triggered, this,
                [this, path]() { navigateTo(m_homeUrl.resolved(QUrl(path))); });
        m_tabActions.append(action);
    }
}

void MainWindow::updateTabHighlight(const QUrl &url)
{
    const QString path = url.path().isEmpty() ? QStringLiteral("/") : url.path().toLower();
    for (QAction *action : m_tabActions) {
        const QString target = action->data().toString().toLower();
        const bool matched = target == QStringLiteral("/") ? path == QStringLiteral("/")
                                                           : path.startsWith(target);
        action->setChecked(matched);
    }
}

void MainWindow::buildNotifications()
{
    m_tray = new QSystemTrayIcon(this);
    m_tray->setIcon(QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation));
    m_tray->setToolTip(QStringLiteral("静水空间"));
    m_tray->show();

    m_notifier = new Notifier(m_tray, this);
    connect(m_notifier, &Notifier::openUrl, this, [this](const QString &url) {
        navigateTo(m_homeUrl.resolved(QUrl(url)));
        showFromTray();
    });

    auto *menu = new QMenu(this);
    QAction *showAction = menu->addAction(QStringLiteral("显示主窗口"));
    connect(showAction, &QAction::triggered, this, [this]() { showFromTray(); });
    menu->addSeparator();
    QAction *quitAction = menu->addAction(QStringLiteral("退出"));
    connect(quitAction, &QAction::triggered, this, [this]() {
        m_forceQuit = true;
        qApp->quit();
    });
    m_tray->setContextMenu(menu);

    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick) {
                    showFromTray();
                }
            });

    m_channel = new QWebChannel(this);
    m_channel->registerObject(QStringLiteral("jsSpace"), m_notifier);
    m_view->page()->setWebChannel(m_channel);
}

void MainWindow::injectNotificationBridge()
{
    QFile file(QStringLiteral(":/qtwebchannel/qwebchannel.js"));
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QString channelJs = QString::fromUtf8(file.readAll());

    const QString bridge = channelJs + QStringLiteral(R"(
(function () {
  if (window.jsSpaceNotify) return;
  if (typeof QWebChannel !== 'function' || !window.qt || !qt.webChannelTransport) return;
  new QWebChannel(qt.webChannelTransport, function (channel) {
    window.jsSpaceNotify = function (o) {
      try { channel.objects.jsSpace.notify(o || {}); return true; } catch (e) { return false; }
    };
    try {
      function BridgeNotification(title, options) {
        options = options || {};
        window.jsSpaceNotify({
          title: title,
          body: options.body || '',
          tag: options.tag || '',
          url: options.url || '',
          type: 'web'
        });
        this.close = function () {};
      }
      BridgeNotification.permission = 'granted';
      BridgeNotification.requestPermission = function (cb) {
        if (cb) cb('granted');
        return Promise.resolve('granted');
      };
      window.Notification = BridgeNotification;
    } catch (e) {}
  });
})();
)");

    m_view->page()->runJavaScript(bridge);
}

void MainWindow::navigateTo(const QUrl &url)
{
    m_showingError = false;
    m_view->setUrl(url);
}

void MainWindow::updateNavigationState()
{
    m_backAction->setEnabled(m_view->history()->canGoBack());
    m_forwardAction->setEnabled(m_view->history()->canGoForward());
}

void MainWindow::handleDownload(QWebEngineDownloadRequest *download)
{
    const QString dir = downloadDirectory();
    download->setDownloadDirectory(dir);
    download->accept();

    const QString fileName = download->suggestedFileName();
    statusBar()->showMessage(QStringLiteral("正在下载：%1").arg(fileName));

    connect(download, &QWebEngineDownloadRequest::stateChanged, this,
            [this, download](QWebEngineDownloadRequest::DownloadState state) {
                if (state == QWebEngineDownloadRequest::DownloadCompleted) {
                    statusBar()->showMessage(
                        QStringLiteral("下载完成：%1（%2）")
                            .arg(download->downloadFileName(), download->downloadDirectory()),
                        10000);
                } else if (state == QWebEngineDownloadRequest::DownloadInterrupted) {
                    statusBar()->showMessage(
                        QStringLiteral("下载失败：%1").arg(download->suggestedFileName()), 10000);
                }
            });
}

void MainWindow::showLoadError()
{
    const QString home = m_homeUrl.toString();
    const QString html = QStringLiteral(
        "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<style>"
        "html,body{margin:0;height:100%;}"
        "body{display:flex;align-items:center;justify-content:center;"
        "background:#0b1220;color:#e2e8f0;"
        "font-family:system-ui,'Microsoft YaHei',sans-serif;}"
        ".card{text-align:center;padding:32px;}"
        ".icon{font-size:44px;margin-bottom:12px;}"
        "h1{font-size:18px;margin:0 0 10px;font-weight:600;}"
        "p{color:#94a3b8;font-size:13px;margin:0 0 24px;}"
        "a{display:inline-block;padding:9px 20px;border-radius:8px;"
        "background:#14b8a6;color:#04211f;text-decoration:none;font-weight:600;}"
        "</style></head><body><div class=\"card\">"
        "<div class=\"icon\">\u2601</div>"
        "<h1>无法加载页面</h1><p>请检查网络连接后重试</p>"
        "<a href=\"%1\">重新加载</a>"
        "</div></body></html>")
                            .arg(home);
    m_view->setHtml(html, QUrl(QStringLiteral("about:blank")));
}

void MainWindow::setFullScreenMode(bool on)
{
    if (on) {
        m_windowedGeometry = geometry();
        setWindowFlags(windowFlags() | Qt::Window);
        QWidget::showFullScreen();
    } else {
        setWindowFlags(windowFlags() & ~Qt::Window);
        QWidget::showNormal();
        if (m_windowedGeometry.isValid()) {
            setGeometry(m_windowedGeometry);
        }
    }
}

void MainWindow::showFromTray()
{
    showNormal();
    raise();
    activateWindow();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());

    // 点击关闭时隐藏到托盘，保持后台运行以接收网页通知。
    if (!m_forceQuit && m_tray && m_tray->isVisible()) {
        event->ignore();
        hide();
        m_tray->showMessage(QStringLiteral("静水空间"),
                            QStringLiteral("已最小化到托盘，仍会在后台接收通知"),
                            QSystemTrayIcon::Information, 2500);
        return;
    }

    QMainWindow::closeEvent(event);
}
