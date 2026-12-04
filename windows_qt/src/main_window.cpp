#include "main_window.h"

#include "media_session.h"
#include "notifier.h"
#include "proxy/proxy_service.h"
#include "proxy/proxy_settings_dialog.h"
#include "proxy/xray_core.h"
#include "tools.h"
#include "video_player.h"

#include <QAction>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHttpMultiPart>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QWebEngineCookieStore>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEngineDownloadRequest>
#include <QWebEngineFullScreenRequest>
#include <QWebEngineHistory>
#include <QWebEngineNewWindowRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <QWidgetAction>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {
constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 860;
constexpr char kAppVersion[] = "1.1.15.2";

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

/// 解析站点自身的导航、Logo 与头像，交给原生侧栏渲染。
const char *kProbeScript = R"JS(
(function () {
  function abs(h) { try { return new URL(h, location.href).href; } catch (e) { return h || ''; } }
  var nav = [];
  var more = [];
  var seen = {};
  function collect(list, a) {
    var t = (a.textContent || '').trim();
    var h = abs(a.getAttribute('href'));
    if (!t || !h || seen[h]) return;
    seen[h] = 1;
    list.push({ t: t, h: h, a: a.classList.contains('active') });
  }
  document.querySelectorAll('nav.mainnav a').forEach(function (a) {
    var h = abs(a.getAttribute('href')) || '';
    // 自建页面统一收进「更多页面」抽屉。
    if (h.indexOf('/Custom') >= 0 || h.indexOf('slug=') >= 0) {
      collect(more, a);
    } else {
      collect(nav, a);
    }
  });
  // 站点把超出宽度的入口折叠进「更多」，自建页面通常在这里。
  document.querySelectorAll('.nav-more-menu a, .nav-more a, .nav-drawer a')
    .forEach(function (a) { collect(more, a); });
  var mark = document.querySelector('.topbar .brand-mark');
  var brand = document.querySelector('.topbar .brand');
  var site = '';
  if (brand) {
    site = (brand.textContent || '').replace(mark ? mark.textContent : '', '').trim();
  }
  var avatar = document.querySelector('.topbar .usermenu .avatar');
  var user = document.querySelector('.topbar .usermenu');
  var login = document.querySelector('.topbar-actions a[href*="/Login"]');
  return JSON.stringify({
    nav: nav,
    more: more,
    mark: mark ? (mark.textContent || '').trim() : '静',
    site: site || document.title || '静水空间',
    avatar: avatar ? (avatar.textContent || '').trim() : '',
    user: user ? abs(user.getAttribute('href')) : (login ? abs(login.getAttribute('href')) : ''),
    loggedIn: !!user
  });
})();
)JS";

/// 接管页面内的音频播放：维护曲目列表，并把状态暴露给原生播放条。
const char *kMusicBridgeScript = R"JS(
(function () {
  if (window.__jsspaceMusic && window.__jsspaceMusic.state) return;

  var items = [];
  var current = -1;
  var api = {};

  function text(el) { return el ? (el.textContent || '').trim() : ''; }

  // 站点音频多为高码率无损文件，改用服务端的流式转码版本，避免缓冲卡顿。
  function streamSrc(a) {
    try {
      var raw = a.getAttribute('src') || a.src || '';
      var u = new URL(raw, location.href);
      if (/^\/media\/audio\/[^\/]+$/.test(u.pathname)) {
        u.pathname = u.pathname + '/stream';
        u.search = '';
        return u.href;
      }
    } catch (e) {}
    return a.currentSrc || a.src || '';
  }

  function prepare(a) {
    if (a.getAttribute('data-jsspace-stream') === '1') return;
    var original = a.currentSrc || a.src || '';
    var url = streamSrc(a);
    a.setAttribute('data-jsspace-stream', '1');
    if (!url || url === original) return;
    a.setAttribute('data-jsspace-orig', original);
    // 服务端尚未提供流式版本时自动退回原始文件。
    a.addEventListener('error', function () {
      var backup = a.getAttribute('data-jsspace-orig');
      if (!backup) return;
      a.removeAttribute('data-jsspace-orig');
      try {
        a.src = backup;
        a.load();
        a.play();
      } catch (e) {}
    });
    try { a.src = url; } catch (e) {}
  }

  function scan() {
    var nodes = [].slice.call(document.querySelectorAll('audio'));
    items = nodes.map(function (a, i) {
      prepare(a);
      var row = a.closest('.music-row') || a.closest('.audio-embed');
      var info = row ? (row.querySelector('.music-info') || row) : null;
      var title = info ? text(info.querySelector('h4')) : '';
      var meta = info ? info.querySelector('.meta span') : null;
      return {
        el: a,
        title: title || ('音频 ' + (i + 1)),
        artist: text(meta),
        src: a.currentSrc || a.src || ''
      };
    });
    if (current >= items.length) current = -1;
  }

  function indexOf(el) {
    for (var i = 0; i < items.length; i++) {
      if (items[i].el === el) return i;
    }
    return -1;
  }

  function active() {
    if (current >= 0 && items[current]) return items[current].el;
    for (var i = 0; i < items.length; i++) {
      if (!items[i].el.paused) { current = i; return items[i].el; }
    }
    return null;
  }

  // 用户点击任一曲目播放时切换当前曲目，并暂停其他音频避免重叠。
  document.addEventListener('play', function (event) {
    var el = event.target;
    if (!el || el.tagName !== 'AUDIO') return;
    var idx = indexOf(el);
    if (idx < 0) { scan(); idx = indexOf(el); }
    if (idx < 0) return;
    current = idx;
    items.forEach(function (item, i) {
      if (i !== idx && !item.el.paused) {
        try { item.el.pause(); } catch (e) {}
      }
    });
  }, true);

  // 站点视频通常也会带作者信息，优先取常见的作者节点。
  function authorName() {
    var node = document.querySelector('.watch-author, .video-author, .uploader, .author');
    if (node) return text(node);
    var meta = document.querySelector('meta[name="author"], meta[property="article:author"]');
    return meta ? (meta.getAttribute('content') || '').trim() : '';
  }

  api.state = function () {
    if (!items.length) scan();
    var el = active();
    if (!el) {
      // 没有音频时检测网页内联视频，保证视频也能进入系统媒体控制。
      var videos = document.querySelectorAll('video');
      for (var v = 0; v < videos.length; v++) {
        var video = videos[v];
        if (video.paused || video.ended || !video.readyState) continue;
        var head = document.querySelector('.watch-title, .page-head h1, h1');
        return JSON.stringify({
          active: true,
          kind: 'video',
          title: head ? text(head) : (document.title || '视频'),
          artist: authorName(),
          playing: true,
          currentTime: video.currentTime || 0,
          duration: isFinite(video.duration) ? video.duration : 0,
          volume: typeof video.volume === 'number' ? video.volume : 1
        });
      }
      return JSON.stringify({ active: false, count: items.length });
    }
    var item = items[current];
    return JSON.stringify({
      active: true,
      kind: 'music',
      count: items.length,
      index: current,
      title: item.title,
      artist: item.artist,
      playing: !el.paused && !el.ended,
      currentTime: el.currentTime || 0,
      duration: isFinite(el.duration) ? el.duration : 0,
      volume: typeof el.volume === 'number' ? el.volume : 1
    });
  };

  api.toggle = function () {
    var el = active();
    if (!el) return;
    if (el.paused) { el.play(); } else { el.pause(); }
  };

  api.next = function (delta) {
    if (!items.length) scan();
    if (!items.length) return;
    var step = delta || 1;
    var next = current + (step > 0 ? 1 : -1);
    if (current < 0) next = 0;
    if (next < 0) next = items.length - 1;
    if (next >= items.length) next = 0;
    items.forEach(function (item, i) {
      if (i !== next && !item.el.paused) {
        try { item.el.pause(); } catch (e) {}
      }
    });
    current = next;
    var el = items[current].el;
    try { el.currentTime = 0; el.play(); } catch (e) {}
  };

  api.seek = function (seconds) {
    var el = active();
    if (!el) return;
    try { el.currentTime = Math.max(0, Number(seconds) || 0); } catch (e) {}
  };

  api.setVolume = function (value) {
    var el = active();
    if (!el) return;
    try { el.volume = Math.max(0, Math.min(1, Number(value))); } catch (e) {}
  };

  api.stop = function () {
    var el = active();
    if (el) { try { el.pause(); } catch (e) {} }
  };

  api.scan = scan;
  window.__jsspaceMusic = api;
})();
)JS";

/// 网页视频接管：WebEngine 缺少 H.264/AAC 等编解码器时交给原生 Qt Multimedia。
const char *kVideoBridgeScript = R"JS(
(function () {
  if (window.__jsspaceVideoHook) return;
  window.__jsspaceVideoHook = true;

  // 探测 WebEngine 能否解码常见的 H.264 + AAC（官方 Qt 构建通常不带专有编解码器）。
  function webCanPlay() {
    try {
      var probe = document.createElement('video');
      var mp4 = probe.canPlayType('video/mp4; codecs="avc1.42E01E, mp4a.40.2"');
      if (mp4 === 'probably' || mp4 === 'maybe') return true;
      var webm = probe.canPlayType('video/webm; codecs="vp9"');
      if (webm === 'probably' || webm === 'maybe') return true;
      return !!(window.MediaSource && MediaSource.isTypeSupported
        && MediaSource.isTypeSupported('video/mp4; codecs="avc1.42E01E,mp4a.40.2"'));
    } catch (e) {
      return false;
    }
  }

  // 能解码时保留网页播放，避免原生软解在低带宽下卡顿；不能解码时全部接管。
  var nativeOnly = !webCanPlay();

  function absolute(href) {
    try { return new URL(href, location.href).href; } catch (e) { return href || ''; }
  }

  function sourceOf(player, video) {
    var src = player ? player.getAttribute('data-src') : '';
    if (!src && video) {
      var current = video.currentSrc || video.src || '';
      // blob: 是 hls.js 注入的 MSE 地址，原生播放器无法使用，改取播放器声明的源地址。
      if (current && current.indexOf('blob:') !== 0) src = current;
    }
    if (!src && video) {
      var node = video.querySelector('source[src]');
      if (node) src = node.getAttribute('src');
    }
    return src || '';
  }

  function openPlayer(video) {
    if (window.__jsspaceVideoResume) return;
    var player = video && video.closest ? video.closest('[data-player]') : null;
    var src = sourceOf(player, video);
    if (!src) return;
    var url = absolute(src);
    // 同一个视频已经交给原生播放器后，忽略网页侧后续的 play/error 事件，避免重复弹窗。
    if (window.__jsspaceNativeSrc === url) return;
    // 同一地址最多尝试两次，避免原生与网页解码都失败时来回弹窗。
    var tries = window.__jsspaceVideoTries || (window.__jsspaceVideoTries = {});
    if ((tries[url] || 0) >= 2) return;
    var now = Date.now();
    if (now - (window.__jsspaceVideoAt || 0) < 600) return;

    var titleNode = document.querySelector('.watch-title, .page-head h1, h1');
    var title = titleNode ? (titleNode.textContent || '').trim() : (document.title || '');
    var authorNode = document.querySelector('.watch-author, .video-author, .uploader, .author');
    var artist = authorNode ? (authorNode.textContent || '').trim() : '';
    if (!artist) {
      var meta = document.querySelector('meta[name="author"], meta[property="article:author"]');
      artist = meta ? (meta.getAttribute('content') || '').trim() : '';
    }
    window.__jsspaceWebVideo = video;
    try { video.pause(); } catch (e) {}
    if (!window.jsSpaceVideo) {
      // QWebChannel 尚未就绪时稍后重试，避免加载完成瞬间的自动播放被丢弃。
      if ((window.__jsspaceVideoRetry || 0) < 10) {
        window.__jsspaceVideoRetry = (window.__jsspaceVideoRetry || 0) + 1;
        setTimeout(function () { openPlayer(video); }, 300);
      }
      return;
    }
    window.__jsspaceVideoRetry = 0;
    window.__jsspaceVideoAt = Date.now();
    window.__jsspaceNativeSrc = url;
    tries[url] = (tries[url] || 0) + 1;
    window.jsSpaceVideo({ url: url, title: title, artist: artist });
  }

  // 大播放按钮、控制条播放键与视频画面：仅当 WebEngine 无法解码时接管。
  document.addEventListener('click', function (event) {
    if (!nativeOnly) return;
    var el = event.target;
    if (!el || !el.closest) return;
    var player = el.closest('[data-player]');
    var video = el.closest('video');
    if (!video && !player) return;
    if (video || el.closest('[data-bigplay], [data-action="toggle"]')) {
      var target = video || player.querySelector('video');
      if (!target) return;
      // 阻止站点播放器继续在网页内起播，避免与原生播放器重叠。
      event.preventDefault();
      event.stopPropagation();
      openPlayer(target);
    }
  }, true);

  // 自动播放或站点脚本直接调用 play() 时同样接管。
  document.addEventListener('play', function (event) {
    if (!nativeOnly) return;
    var el = event.target;
    if (!el || el.tagName !== 'VIDEO') return;
    openPlayer(el);
  }, true);

  // 探测通过但实际解码失败（例如编码参数不在支持列表）时，退回原生播放器。
  document.addEventListener('error', function (event) {
    var el = event.target;
    if (!el || el.tagName !== 'VIDEO') return;
    if (window.__jsspaceVideoResume) return;
    openPlayer(el);
  }, true);
})();
)JS";

QString formatTime(double seconds)
{
    if (!qIsFinite(seconds) || seconds <= 0) {
        return QStringLiteral("0:00");
    }
    const int total = static_cast<int>(seconds);
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}

/// 为站点导航匹配一个轻量图形符号。
QString navGlyph(const QString &text)
{
    if (text.contains(QStringLiteral("首页"))) return QStringLiteral("⌂");
    if (text.contains(QStringLiteral("文章"))) return QStringLiteral("✎");
    if (text.contains(QStringLiteral("视频"))) return QStringLiteral("▶");
    if (text.contains(QStringLiteral("音乐"))) return QStringLiteral("♪");
    if (text.contains(QStringLiteral("成员"))) return QStringLiteral("☺");
    if (text.contains(QStringLiteral("资源"))) return QStringLiteral("▤");
    if (text.contains(QStringLiteral("UML"))) return QStringLiteral("◇");
    if (text.contains(QStringLiteral("提示词"))) return QStringLiteral("✦");
    if (text.contains(QStringLiteral("软件"))) return QStringLiteral("▣");
    return QStringLiteral("•");
}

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

/// 页面离线快照目录。
QString snapshotDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/offline_pages");
    QDir().mkpath(dir);
    return dir;
}

/// 用地址的 MD5 作为快照文件名，避免不同页面互相覆盖。
QString snapshotKey(const QUrl &url)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(url.toEncoded(), QCryptographicHash::Md5).toHex());
}

/// 判断是否为可导入「我的网页」的网页文件。
bool isHtmlFile(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("html") || suffix == QStringLiteral("htm")
           || suffix == QStringLiteral("xhtml");
}

/// Windows 开机自启项的注册表路径。
const char *kRunKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";

/// 自启命令附带 --tray，登录后只驻留托盘，不弹出主窗口。
QString autoStartCommand()
{
    const QString exe =
        QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    return QStringLiteral("\"%1\" --tray").arg(exe);
}

/// 首次运行时默认写入开机自启；用户之后关闭则不再自动写回。
void ensureAutoStartDefault()
{
    QSettings settings;
    if (settings.value(QStringLiteral("autostart/initialized"), false).toBool()) {
        return;
    }
    settings.setValue(QStringLiteral("autostart/initialized"), true);
    QSettings runKey(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
    runKey.setValue(QStringLiteral("JSSpace"), autoStartCommand());
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_homeUrl(homeUrlString())
{
    setWindowTitle(QStringLiteral("静水空间"));
    setWindowIcon(makeAppIcon());
    setMinimumSize(980, 640);

    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dataDir);

    m_profile = new QWebEngineProfile(QStringLiteral("jsspace"), this);
    m_profile->setPersistentStoragePath(dataDir + QStringLiteral("/storage"));
    m_profile->setCachePath(dataDir + QStringLiteral("/cache"));
    m_profile->setHttpCacheType(QWebEngineProfile::DiskHttpCache);
    // 给磁盘缓存充足空间，断网时静态资源仍有较大概率命中缓存。
    m_profile->setHttpCacheMaximumSize(256 * 1024 * 1024);
    m_profile->setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);
    // 保留 Chrome 特征以兼容站点脚本，同时附带客户端标识供服务端识别。
    m_profile->setHttpUserAgent(QStringLiteral(
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/128.0.0.0 Safari/537.36 JSSpaceClient/1.1.15.2"));

    // 原生上传复用网页的登录 Cookie，避免用户重复登录。
    m_network = new QNetworkAccessManager(this);
    QWebEngineCookieStore *cookieStore = m_profile->cookieStore();
    connect(cookieStore, &QWebEngineCookieStore::cookieAdded, this,
            [this](const QNetworkCookie &cookie) {
                for (int i = 0; i < m_cookies.size(); ++i) {
                    if (m_cookies[i].name() == cookie.name()
                        && m_cookies[i].domain() == cookie.domain()
                        && m_cookies[i].path() == cookie.path()) {
                        m_cookies[i] = cookie;
                        return;
                    }
                }
                m_cookies.append(cookie);
            });
    connect(cookieStore, &QWebEngineCookieStore::cookieRemoved, this,
            [this](const QNetworkCookie &cookie) {
                for (int i = m_cookies.size() - 1; i >= 0; --i) {
                    if (m_cookies[i].name() == cookie.name()
                        && m_cookies[i].domain() == cookie.domain()
                        && m_cookies[i].path() == cookie.path()) {
                        m_cookies.removeAt(i);
                    }
                }
            });
    cookieStore->loadAllCookies();

    buildWebView();
    buildBottomBar();
    buildShell();

    // 代理服务要在托盘菜单之前创建，菜单里会引用它的状态。
    m_proxy = new ProxyService(this);
    connect(m_proxy, &ProxyService::stateChanged, this, [this](bool) { refreshProxyMenu(); });
    connect(m_proxy, &ProxyService::systemProxyChanged, this,
            [this](bool) { refreshProxyMenu(); });
    connect(m_proxy, &ProxyService::activeNodeChanged, this,
            [this](const QString &) { refreshProxyMenu(); });
    connect(m_proxy, &ProxyService::notice, this, [this](const QString &message) {
        if (m_tray && m_tray->isVisible()) {
            m_tray->showMessage(QStringLiteral("代理"), message, QSystemTrayIcon::Information,
                                2500);
        }
    });
    connect(m_proxy, &ProxyService::errorOccurred, this, [this](const QString &message) {
        if (m_tray && m_tray->isVisible()) {
            m_tray->showMessage(QStringLiteral("代理"), message, QSystemTrayIcon::Warning, 4000);
        }
    });

    buildNotifications();

    // 载入节点与设置，按设置决定是否自动拉起内核、自动更新订阅。
    m_proxy->initialize();
    refreshProxyMenu();

    // 系统媒体控制：把音乐/视频的标题与作者同步到音量浮层和媒体键提示。
    m_mediaSession = new MediaSession(this);
    m_mediaSession->initialize(reinterpret_cast<void *>(winId()));
    connect(m_mediaSession, &MediaSession::toggleRequested, this, [this]() {
        if (m_videoMediaActive && m_videoPlayer) {
            m_videoPlayer->togglePlayback();
        } else {
            runMusic(QStringLiteral("toggle()"));
        }
    });
    connect(m_mediaSession, &MediaSession::nextRequested, this,
            [this]() { runMusic(QStringLiteral("next(1)")); });
    connect(m_mediaSession, &MediaSession::previousRequested, this,
            [this]() { runMusic(QStringLiteral("next(-1)")); });

    // F11 切换全屏，Esc 仅在全屏时生效，避免影响网页自身的按键。
    auto *fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    fullScreenShortcut->setContext(Qt::ApplicationShortcut);
    connect(fullScreenShortcut, &QShortcut::activated, this,
            [this]() { setFullScreenMode(!isFullScreen()); });
    m_escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    m_escShortcut->setContext(Qt::ApplicationShortcut);
    m_escShortcut->setEnabled(false);
    connect(m_escShortcut, &QShortcut::activated, this, [this]() {
        if (isFullScreen()) {
            setFullScreenMode(false);
        }
    });

    // 首次启动默认开启开机自启（仅托盘启动）。
    ensureAutoStartDefault();

    QSettings settings;
    const QByteArray geometry = settings.value(QStringLiteral("window/geometry")).toByteArray();
    if (geometry.isEmpty()) {
        resize(kDefaultWidth, kDefaultHeight);
    } else {
        restoreGeometry(geometry);
    }

    navigateTo(m_homeUrl);
    QTimer::singleShot(0, this, [this]() { applyDarkTitleBar(); });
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
    webSettings->setAttribute(QWebEngineSettings::WebGLEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::Accelerated2dCanvasEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::ScreenCaptureEnabled, true);
    webSettings->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, true);
    // 部分页面混用 HTTP 接口或本地资源，客户端放宽限制，避免接口被判为不可达。
    webSettings->setAttribute(QWebEngineSettings::AllowRunningInsecureContent, true);
    webSettings->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, true);
    webSettings->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, true);

    auto *view = new WebDropView(this);
    view->filesDropped = [this](const QStringList &paths) {
        for (const QString &path : paths) {
            if (isHtmlFile(path)) {
                importHtmlFromPath(path);
                return;
            }
        }
    };
    m_view = view;
    m_view->setPage(page);
    // 右键菜单替换为原生菜单，额外提供上传与工具入口。
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QWidget::customContextMenuRequested, this,
            &MainWindow::showViewContextMenu);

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
        // 换页后网页音频会随页面销毁，同时收起原生播放条。
        m_musicDismissed = false;
        if (!m_videoMediaActive && m_mediaSession) {
            m_mediaSession->update(QString(), QString(), false, false, false);
        }
        if (m_musicBar) {
            m_musicBar->hide();
        }
    });

    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        m_progress->hide();
        if (ok) {
            m_showingError = false;
            m_view->page()->runJavaScript(QString::fromUtf8(kHideChromeScript));
            injectNotificationBridge();
            injectMusicBridge();
            // 网页能解码时仍由 hls.js 播放（码率自适应更流畅）；
            // 官方 Qt WebEngine 缺少 H.264/AAC 等专有编解码器时，桥接脚本会自动把视频交给原生播放器。
            injectVideoBridge();
            refreshShell();
            // 记录页面快照，断网时可以还原出上次看到的界面。
            savePageSnapshot(m_view->url());
            // 携带了待导入的网页文件时，等「我的网页」加载完成后填入表单。
            if (m_pendingImportActive) {
                if (m_view->url().path().compare(QStringLiteral("/Mine"), Qt::CaseInsensitive) == 0) {
                    applyPendingImport();
                } else {
                    m_pendingImportActive = false;
                    m_pendingImport = QJsonObject();
                    QMessageBox::information(
                        this, QStringLiteral("导入网页"),
                        QStringLiteral("打开「我的网页」需要登录，请登录后重新导入。"));
                }
            }
        } else if (!m_showingError) {
            m_showingError = true;
            // 优先回放本地快照，没有快照时才显示错误页。
            if (!showCachedPage(m_view->url())) {
                showLoadError();
            }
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
    // 仅保留快捷键，不显示浏览器式按钮。
    m_backAction = new QAction(QStringLiteral("后退"), this);
    m_backAction->setShortcut(QKeySequence::Back);
    connect(m_backAction, &QAction::triggered, m_view, &QWebEngineView::back);
    addAction(m_backAction);

    m_forwardAction = new QAction(QStringLiteral("前进"), this);
    m_forwardAction->setShortcut(QKeySequence::Forward);
    connect(m_forwardAction, &QAction::triggered, m_view, &QWebEngineView::forward);
    addAction(m_forwardAction);

    m_reloadAction = new QAction(QStringLiteral("刷新"), this);
    m_reloadAction->setShortcut(QKeySequence::Refresh);
    connect(m_reloadAction, &QAction::triggered, this, [this]() {
        if (m_showingError) {
            navigateTo(m_homeUrl);
        } else {
            m_view->reload();
        }
    });
    addAction(m_reloadAction);
}

void MainWindow::buildMusicBar(QWidget *parent, QVBoxLayout *outer)
{
    m_musicBar = new QWidget(parent);
    m_musicBar->setObjectName(QStringLiteral("musicBar"));
    m_musicBar->setFixedHeight(66);
    m_musicBar->hide();

    auto *row = new QHBoxLayout(m_musicBar);
    row->setContentsMargins(18, 8, 18, 8);
    row->setSpacing(10);

    auto *mark = new QLabel(QStringLiteral("♪"), m_musicBar);
    mark->setObjectName(QStringLiteral("musicMark"));
    mark->setFixedSize(34, 34);
    mark->setAlignment(Qt::AlignCenter);
    row->addWidget(mark);

    auto *infoBox = new QWidget(m_musicBar);
    infoBox->setFixedWidth(188);
    auto *info = new QVBoxLayout(infoBox);
    info->setContentsMargins(0, 0, 0, 0);
    info->setSpacing(1);
    m_musicTitle = new QLabel(QStringLiteral("未在播放"), infoBox);
    m_musicTitle->setObjectName(QStringLiteral("musicTitle"));
    m_musicArtist = new QLabel(QString(), infoBox);
    m_musicArtist->setObjectName(QStringLiteral("musicArtist"));
    info->addWidget(m_musicTitle);
    info->addWidget(m_musicArtist);
    row->addWidget(infoBox);

    auto *prev = new QPushButton(QStringLiteral("⏮"), m_musicBar);
    prev->setObjectName(QStringLiteral("musicGhost"));
    prev->setFixedSize(30, 30);
    prev->setCursor(Qt::PointingHandCursor);
    prev->setToolTip(QStringLiteral("上一首"));

    m_musicPlay = new QPushButton(QStringLiteral("▶"), m_musicBar);
    m_musicPlay->setObjectName(QStringLiteral("musicPlay"));
    m_musicPlay->setFixedSize(36, 36);
    m_musicPlay->setCursor(Qt::PointingHandCursor);
    m_musicPlay->setToolTip(QStringLiteral("播放 / 暂停"));

    auto *next = new QPushButton(QStringLiteral("⏭"), m_musicBar);
    next->setObjectName(QStringLiteral("musicGhost"));
    next->setFixedSize(30, 30);
    next->setCursor(Qt::PointingHandCursor);
    next->setToolTip(QStringLiteral("下一首"));

    row->addWidget(prev);
    row->addWidget(m_musicPlay);
    row->addWidget(next);

    m_musicSeek = new QSlider(Qt::Horizontal, m_musicBar);
    m_musicSeek->setObjectName(QStringLiteral("musicSeek"));
    m_musicSeek->setRange(0, 0);
    m_musicSeek->setFixedHeight(20);
    m_musicSeek->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_musicSeek, 1);

    m_musicTime = new QLabel(QStringLiteral("0:00 / 0:00"), m_musicBar);
    m_musicTime->setObjectName(QStringLiteral("musicTime"));
    m_musicTime->setMinimumWidth(88);
    m_musicTime->setAlignment(Qt::AlignCenter);
    row->addWidget(m_musicTime);

    auto *volumeLabel = new QLabel(QStringLiteral("音量"), m_musicBar);
    volumeLabel->setObjectName(QStringLiteral("musicArtist"));
    row->addWidget(volumeLabel);

    m_musicVolume = new QSlider(Qt::Horizontal, m_musicBar);
    m_musicVolume->setObjectName(QStringLiteral("musicVolume"));
    m_musicVolume->setRange(0, 100);
    m_musicVolume->setValue(100);
    m_musicVolume->setFixedWidth(84);
    m_musicVolume->setFixedHeight(20);
    m_musicVolume->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_musicVolume);

    auto *close = new QPushButton(QStringLiteral("✕"), m_musicBar);
    close->setObjectName(QStringLiteral("musicGhost"));
    close->setFixedSize(26, 26);
    close->setCursor(Qt::PointingHandCursor);
    close->setToolTip(QStringLiteral("停止并关闭播放器"));
    row->addWidget(close);

    connect(prev, &QPushButton::clicked, this, [this]() {
        runMusic(QStringLiteral("next(-1)"));
    });
    connect(next, &QPushButton::clicked, this, [this]() {
        runMusic(QStringLiteral("next(1)"));
    });
    connect(m_musicPlay, &QPushButton::clicked, this, [this]() {
        runMusic(QStringLiteral("toggle()"));
    });
    connect(close, &QPushButton::clicked, this, [this]() {
        runMusic(QStringLiteral("stop()"));
        m_musicDismissed = true;
        if (m_musicBar) {
            m_musicBar->hide();
        }
    });
    connect(m_musicSeek, &QSlider::sliderPressed, this, [this]() {
        m_musicSeeking = true;
    });
    connect(m_musicSeek, &QSlider::sliderReleased, this, [this]() {
        m_musicSeeking = false;
        runMusic(QStringLiteral("seek(%1)").arg(m_musicSeek->value() / 1000.0, 0, 'f', 2));
    });
    connect(m_musicSeek, &QSlider::sliderMoved, this, [this](int value) {
        m_musicTime->setText(formatTime(value / 1000.0) + QStringLiteral(" / ")
                             + formatTime(m_musicSeek->maximum() / 1000.0));
    });
    connect(m_musicVolume, &QSlider::valueChanged, this, [this](int value) {
        runMusic(QStringLiteral("setVolume(%1)").arg(value / 100.0, 0, 'f', 2));
    });

    // 播放状态以网页音频为准，定时同步到原生控件。
    m_musicTimer = new QTimer(this);
    m_musicTimer->setInterval(700);
    connect(m_musicTimer, &QTimer::timeout, this, &MainWindow::pollMusicState);
    m_musicTimer->start();

    outer->addWidget(m_musicBar);
}

void MainWindow::buildShell()
{
    auto *central = new QWidget(this);
    auto *outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // 顶部细进度条，不挤占布局
    m_progress = new QProgressBar(central);
    m_progress->setObjectName(QStringLiteral("topProgress"));
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(3);
    m_progress->hide();
    outer->addWidget(m_progress);

    auto *body = new QWidget(central);
    auto *root = new QHBoxLayout(body);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_sidebar = new QWidget(body);
    m_sidebar->setObjectName(QStringLiteral("sidebar"));
    m_sidebar->setFixedWidth(216);

    auto *side = new QVBoxLayout(m_sidebar);
    side->setContentsMargins(16, 20, 16, 16);
    side->setSpacing(0);

    auto *head = new QHBoxLayout();
    head->setSpacing(10);

    m_logoLabel = new QLabel(QStringLiteral("静"), m_sidebar);
    m_logoLabel->setObjectName(QStringLiteral("logo"));
    m_logoLabel->setFixedSize(38, 38);
    m_logoLabel->setAlignment(Qt::AlignCenter);

    auto *glow = new QGraphicsDropShadowEffect(m_logoLabel);
    glow->setBlurRadius(22);
    glow->setColor(QColor(20, 184, 166, 130));
    glow->setOffset(0, 4);
    m_logoLabel->setGraphicsEffect(glow);

    auto *brandBox = new QVBoxLayout();
    brandBox->setSpacing(1);
    m_brandLabel = new QLabel(QStringLiteral("静水空间"), m_sidebar);
    m_brandLabel->setObjectName(QStringLiteral("brand"));
    auto *tagline = new QLabel(QStringLiteral("JSSPACE"), m_sidebar);
    tagline->setObjectName(QStringLiteral("tagline"));
    brandBox->addWidget(m_brandLabel);
    brandBox->addWidget(tagline);

    m_avatarButton = new QPushButton(QStringLiteral("我"), m_sidebar);
    m_avatarButton->setObjectName(QStringLiteral("avatar"));
    m_avatarButton->setFixedSize(34, 34);
    m_avatarButton->setCursor(Qt::PointingHandCursor);
    m_avatarButton->setToolTip(QStringLiteral("我的"));

    head->addWidget(m_logoLabel);
    head->addLayout(brandBox, 1);
    head->addWidget(m_avatarButton);
    side->addLayout(head);

    side->addSpacing(16);
    auto *divider = new QFrame(m_sidebar);
    divider->setObjectName(QStringLiteral("divider"));
    divider->setFixedHeight(1);
    side->addWidget(divider);

    auto *group = new QLabel(QStringLiteral("导航"), m_sidebar);
    group->setObjectName(QStringLiteral("group"));
    side->addWidget(group);

    auto *scroll = new QScrollArea(m_sidebar);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none}"
        "QScrollArea>QWidget>QWidget{background:transparent}"));

    auto *holder = new QWidget(scroll);
    m_navLayout = new QVBoxLayout(holder);
    m_navLayout->setContentsMargins(0, 4, 0, 0);
    m_navLayout->setSpacing(4);
    m_navLayout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    scroll->setWidget(holder);
    side->addWidget(scroll, 1);

    // 侧栏底部的退出登录：提交站点自身的退出表单，保留 Cookie 与防伪令牌。
    m_logoutButton = new QPushButton(QStringLiteral("退出登录"), m_sidebar);
    m_logoutButton->setObjectName(QStringLiteral("logout"));
    m_logoutButton->setCursor(Qt::PointingHandCursor);
    m_logoutButton->setToolTip(QStringLiteral("退出当前账号"));
    side->addWidget(m_logoutButton);

    auto *foot = new QLabel(
        QStringLiteral("静水空间客户端 · v%1").arg(QString::fromLatin1(kAppVersion)),
        m_sidebar);
    foot->setObjectName(QStringLiteral("foot"));
    foot->setAlignment(Qt::AlignCenter);
    side->addWidget(foot);

    root->addWidget(m_sidebar);
    root->addWidget(m_view, 1);
    outer->addWidget(body, 1);
    buildMusicBar(central, outer);
    setCentralWidget(central);

    connect(m_avatarButton, &QPushButton::clicked, this, &MainWindow::openUserPage);
    connect(m_logoutButton, &QPushButton::clicked, this, &MainWindow::logout);

    setStyleSheet(QStringLiteral(
        "QMainWindow{background:#0b1220}"
        "#sidebar{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #0c1728,stop:1 #0e1c30);"
        "border-right:1px solid rgba(148,163,184,.14)}"
        "#logo{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #2dd4bf,stop:1 #0ea5e9);"
        "color:#04211f;border-radius:12px;font-size:17px;font-weight:800}"
        "#brand{color:#f1f5f9;font-size:14px;font-weight:700}"
        "#tagline{color:#5b6b82;font-size:10px;letter-spacing:2px}"
        "#divider{background:rgba(148,163,184,.16);border:none}"
        "#group{color:#5b6b82;font-size:10px;font-weight:700;letter-spacing:1px;"
        "padding:10px 8px 6px 8px}"
        "#avatar{background:#17263c;color:#7dd3fc;border:1px solid rgba(125,211,252,.35);"
        "border-radius:17px;font-size:13px;font-weight:700}"
        "#avatar:hover{background:#1e3350;border-color:#38bdf8}"
        "#capsule{text-align:left;padding:10px 14px;border:none;border-radius:19px;"
        "background:transparent;color:#94a3b8;font-size:13px}"
        "#capsule:hover{background:rgba(148,163,184,.12);color:#e2e8f0}"
        "#capsule:checked{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #0ea5e9);color:#04211f;font-weight:700}"
        "#capsule:checked:hover{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #2dd4bf,stop:1 #38bdf8)}"
        "#moreToggle{text-align:left;padding:8px 12px;border:none;background:transparent;"
        "color:#7f8ea6;font-size:11px;border-radius:12px}"
        "#moreToggle:hover{background:rgba(148,163,184,.10);color:#cbd5e1}"
        "#moreToggle:checked{color:#93c5fd}"
        "#moreBox{background:transparent}"
        "#logout{text-align:left;padding:8px 12px;margin-top:6px;border:1px solid "
        "rgba(148,163,184,.18);border-radius:12px;background:rgba(148,163,184,.06);"
        "color:#94a3b8;font-size:12px}"
        "#logout:hover{background:rgba(248,113,113,.12);border-color:rgba(248,113,113,.4);"
        "color:#fca5a5}"
        "#foot{color:#475569;font-size:10px;padding-top:10px}"
        "#topProgress{background:transparent;border:none}"
        "#topProgress::chunk{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #0ea5e9);border-radius:2px}"
        "#musicBar{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        "stop:0 #0f1d31,stop:1 #0b1626);border-top:1px solid rgba(148,163,184,.16)}"
        "#musicMark{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 #2dd4bf,stop:1 #0ea5e9);color:#04211f;border-radius:10px;"
        "font-size:16px;font-weight:700}"
        "#musicTitle{color:#e2e8f0;font-size:13px;font-weight:600}"
        "#musicArtist{color:#64748b;font-size:11px}"
        "#musicTime{color:#94a3b8;font-size:11px}"
        "#musicPlay{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 #2dd4bf,stop:1 #0ea5e9);color:#04211f;border:none;border-radius:18px;"
        "font-size:14px;font-weight:700}"
        "#musicPlay:hover{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 #5eead4,stop:1 #38bdf8)}"
        "#musicGhost{background:transparent;border:none;color:#94a3b8;font-size:13px;"
        "border-radius:15px}"
        "#musicGhost:hover{background:rgba(148,163,184,.16);color:#e2e8f0}"
        "#musicSeek::groove:horizontal{height:4px;background:rgba(148,163,184,.24);"
        "border-radius:2px}"
        "#musicSeek::sub-page:horizontal{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #38bdf8);border-radius:2px}"
        "#musicSeek::add-page:horizontal{background:transparent}"
        "#musicSeek::handle:horizontal{width:12px;height:12px;margin:-4px 0;"
        "border-radius:6px;background:#2dd4bf}"
        "#musicVolume::groove:horizontal{height:4px;background:rgba(148,163,184,.24);"
        "border-radius:2px}"
        "#musicVolume::sub-page:horizontal{background:#2dd4bf;border-radius:2px}"
        "#musicVolume::add-page:horizontal{background:transparent}"
        "#musicVolume::handle:horizontal{width:10px;height:10px;margin:-3px 0;"
        "border-radius:5px;background:#94a3b8}"
        "QScrollBar:vertical{background:transparent;width:6px;margin:2px 0}"
        "QScrollBar::handle:vertical{background:rgba(148,163,184,.28);"
        "border-radius:3px;min-height:32px}"
        "QScrollBar::handle:vertical:hover{background:rgba(148,163,184,.5)}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0}"
        "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent}"
        "QStatusBar{background:#0c1728;color:#8fa3bd;"
        "border-top:1px solid rgba(148,163,184,.12)}"));
}

QIcon MainWindow::makeAppIcon()
{
    QIcon icon;
    const int sizes[] = {16, 24, 32, 48, 64, 128, 256};
    for (int size : sizes) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);

        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const qreal margin = size * 0.035;
        const QRectF rect(margin, margin, size - margin * 2, size - margin * 2);
        QLinearGradient gradient(0, 0, size, size);
        gradient.setColorAt(0.0, QColor(45, 212, 191));
        gradient.setColorAt(1.0, QColor(14, 165, 233));
        painter.setBrush(gradient);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(rect, size * 0.23, size * 0.23);

        QFont font = this->font();
        font.setPixelSize(qMax(8, static_cast<int>(size * 0.52)));
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(QColor(4, 33, 31));
        painter.drawText(QRectF(0, 0, size, size), Qt::AlignCenter,
                         QStringLiteral("静"));
        painter.end();

        icon.addPixmap(pixmap);
    }
    return icon;
}

void MainWindow::applyDarkTitleBar()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) {
        return;
    }
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    // Windows 11 支持自定义标题栏底色，失败时忽略。
    const COLORREF caption = RGB(12, 23, 40);
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
#endif
}

void MainWindow::refreshShell()
{
    if (!m_view || !m_view->page()) {
        return;
    }
    m_view->page()->runJavaScript(QString::fromUtf8(kProbeScript),
                                  [this](const QVariant &value) {
                                      const QString json = value.toString();
                                      if (json.isEmpty()) {
                                          return;
                                      }
                                      QJsonParseError error{};
                                      const QJsonDocument doc =
                                          QJsonDocument::fromJson(json.toUtf8(), &error);
                                      if (error.error != QJsonParseError::NoError
                                          || !doc.isObject()) {
                                          return;
                                      }
                                      applyShell(doc.object());
                                  });
}

void MainWindow::applyShell(const QJsonObject &data)
{
    const QString mark = data.value(QStringLiteral("mark")).toString();
    if (m_logoLabel && !mark.isEmpty()) {
        m_logoLabel->setText(mark.left(1));
    }

    const QString site = data.value(QStringLiteral("site")).toString();
    if (m_brandLabel && !site.isEmpty()) {
        m_brandLabel->setText(site);
    }

    if (m_avatarButton) {
        const QString avatar = data.value(QStringLiteral("avatar")).toString();
        m_avatarButton->setText(avatar.isEmpty() ? QStringLiteral("我") : avatar.left(1));
    }

    m_userUrl = data.value(QStringLiteral("user")).toString();
    if (m_logoutButton) {
        m_logoutButton->setVisible(data.value(QStringLiteral("loggedIn")).toBool(false));
    }
    rebuildCapsules(data.value(QStringLiteral("nav")).toArray(),
                    data.value(QStringLiteral("more")).toArray());
}

void MainWindow::rebuildCapsules(const QJsonArray &items, const QJsonArray &more)
{
    if (!m_navLayout) {
        return;
    }
    for (QPushButton *button : m_capsules) {
        m_navLayout->removeWidget(button);
        button->deleteLater();
    }
    m_capsules.clear();

    if (m_moreToggle) {
        m_navLayout->removeWidget(m_moreToggle);
        m_moreToggle->deleteLater();
        m_moreToggle = nullptr;
    }
    if (m_moreBox) {
        m_navLayout->removeWidget(m_moreBox);
        m_moreBox->deleteLater();
        m_moreBox = nullptr;
    }

    // 移除上一轮的末尾弹簧，保证导航始终从顶部开始排列。
    for (int i = m_navLayout->count() - 1; i >= 0; --i) {
        QLayoutItem *item = m_navLayout->itemAt(i);
        if (item && item->spacerItem()) {
            m_navLayout->takeAt(i);
            delete item;
        }
    }

    QWidget *host = m_navLayout->parentWidget();

    auto addCapsule = [this, host](QLayout *layout, const QString &text,
                                   const QString &href, bool active) {
        // 文本过长时省略，完整名称放在悬停提示中，避免侧栏横向溢出。
        QString shown = text;
        if (shown.size() > 9) {
            shown = shown.left(8) + QStringLiteral("…");
        }
        auto *button = new QPushButton(navGlyph(text) + QStringLiteral("  ") + shown, host);
        button->setToolTip(text);
        button->setObjectName(QStringLiteral("capsule"));
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("href", href);
        button->setChecked(active);
        connect(button, &QPushButton::clicked, this, [this, button]() {
            navigateTo(QUrl(button->property("href").toString()));
        });
        layout->addWidget(button);
        m_capsules.append(button);
    };

    for (const QJsonValue &value : items) {
        const QJsonObject item = value.toObject();
        const QString text = item.value(QStringLiteral("t")).toString().trimmed();
        const QString href = item.value(QStringLiteral("h")).toString();
        if (text.isEmpty() || href.isEmpty()) {
            continue;
        }
        addCapsule(m_navLayout, text, href, item.value(QStringLiteral("a")).toBool());
    }

    // 站点折叠菜单里的自建页面收进可展开的「更多页面」抽屉。
    if (!more.isEmpty()) {
        QSettings settings;
        m_moreOpen = settings.value(QStringLiteral("sidebar/moreOpen"), false).toBool();

        m_moreToggle = new QPushButton(host);
        m_moreToggle->setObjectName(QStringLiteral("moreToggle"));
        m_moreToggle->setCursor(Qt::PointingHandCursor);
        m_moreToggle->setCheckable(true);
        m_moreToggle->setChecked(m_moreOpen);
        const QString suffix = QStringLiteral(" (%1)").arg(more.size());
        m_moreToggle->setText((m_moreOpen ? QStringLiteral("▾") : QStringLiteral("▸"))
                              + QStringLiteral("  更多页面") + suffix);
        connect(m_moreToggle, &QPushButton::clicked, this, [this, suffix]() {
            m_moreOpen = !m_moreOpen;
            if (m_moreBox) {
                m_moreBox->setVisible(m_moreOpen);
            }
            if (m_moreToggle) {
                m_moreToggle->setText(
                    (m_moreOpen ? QStringLiteral("▾") : QStringLiteral("▸"))
                    + QStringLiteral("  更多页面") + suffix);
                m_moreToggle->setChecked(m_moreOpen);
            }
            QSettings settings;
            settings.setValue(QStringLiteral("sidebar/moreOpen"), m_moreOpen);
        });
        m_navLayout->addWidget(m_moreToggle);

        m_moreBox = new QWidget(host);
        m_moreBox->setObjectName(QStringLiteral("moreBox"));
        auto *boxLayout = new QVBoxLayout(m_moreBox);
        boxLayout->setContentsMargins(10, 0, 0, 0);
        boxLayout->setSpacing(4);
        for (const QJsonValue &value : more) {
            const QJsonObject item = value.toObject();
            const QString text = item.value(QStringLiteral("t")).toString().trimmed();
            const QString href = item.value(QStringLiteral("h")).toString();
            if (text.isEmpty() || href.isEmpty()) {
                continue;
            }
            addCapsule(boxLayout, text, href, item.value(QStringLiteral("a")).toBool());
        }
        m_moreBox->setVisible(m_moreOpen);
        m_navLayout->addWidget(m_moreBox);
    }

    // 末尾弹簧把导航内容压向顶部，下方留白。
    m_navLayout->addStretch(1);

    updateTabHighlight(m_view->url());
}

void MainWindow::openUserPage()
{
    if (!m_userUrl.isEmpty()) {
        navigateTo(QUrl(m_userUrl));
    } else {
        navigateTo(m_homeUrl.resolved(QUrl(QStringLiteral("/Login"))));
    }
}

void MainWindow::logout()
{
    if (!m_view || !m_view->page()) {
        return;
    }
    // 站点的退出是带防伪令牌的 POST 表单：直接提交页面里的原表单，
    // 避免自己拼请求时缺少 __RequestVerificationToken。
    m_view->page()->runJavaScript(QStringLiteral(
        "(function(){"
        "var forms=document.querySelectorAll('form');"
        "for(var i=0;i<forms.length;i++){"
        "var action=forms[i].getAttribute('action')||'';"
        "if(action.indexOf('/Logout')>=0){forms[i].submit();return true;}"
        "}"
        "return false;"
        "})();"));
    // 退出后清空本地记录的账号入口，下一次页面探测会重新填充。
    m_userUrl.clear();
}

void MainWindow::updateTabHighlight(const QUrl &url)
{
    const QString path = url.path().isEmpty() ? QStringLiteral("/") : url.path().toLower();
    for (QPushButton *button : m_capsules) {
        QString target = QUrl(button->property("href").toString()).path().toLower();
        if (target.isEmpty()) {
            target = QStringLiteral("/");
        }
        const bool matched = target == QStringLiteral("/") ? path == QStringLiteral("/")
                                                           : path.startsWith(target);
        button->setChecked(matched);
    }
}

void MainWindow::buildNotifications()
{
    m_tray = new QSystemTrayIcon(this);
    m_tray->setIcon(makeAppIcon());
    m_tray->setToolTip(QStringLiteral("静水空间"));
    m_tray->show();

    m_notifier = new Notifier(m_tray, this);
    connect(m_notifier, &Notifier::openUrl, this, [this](const QString &url) {
        navigateTo(m_homeUrl.resolved(QUrl(url)));
        showFromTray();
    });

    buildTrayMenu();

    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick) {
                    showFromTray();
                }
            });

    m_channel = new QWebChannel(this);
    m_channel->registerObject(QStringLiteral("jsSpace"), m_notifier);
    m_playerBridge = new PlayerBridge(this);
    m_channel->registerObject(QStringLiteral("jsSpacePlayer"), m_playerBridge);
    connect(m_playerBridge, &PlayerBridge::playRequested, this,
            &MainWindow::playNativeVideo);
    m_view->page()->setWebChannel(m_channel);
}

void MainWindow::buildTrayMenu()
{
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("trayMenu"));
    // 与主界面同色系的深色面板，悬停用品牌青蓝渐变。
    menu->setStyleSheet(QStringLiteral(
        "QMenu#trayMenu{background:#0e1c30;border:1px solid rgba(148,163,184,.18);"
        "border-radius:12px;padding:8px}"
        "QMenu#trayMenu::item{padding:8px 28px 8px 16px;margin:2px 6px;border-radius:8px;"
        "color:#cbd5e1;font-size:13px}"
        "QMenu#trayMenu::item:selected{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 #14b8a6,stop:1 #0ea5e9);color:#04211f;font-weight:600}"
        "QMenu#trayMenu::item:disabled{color:#5b6b82;background:transparent}"
        "QMenu#trayMenu::separator{height:1px;background:rgba(148,163,184,.14);"
        "margin:6px 12px}"
        "QMenu#trayMenu::indicator{width:14px;height:14px;border-radius:4px;"
        "border:1px solid rgba(148,163,184,.45);background:transparent;margin-left:4px}"
        "QMenu#trayMenu::indicator:checked{background:#2dd4bf;border-color:#2dd4bf}"));
    m_trayMenu = menu;

    auto *header = new QWidgetAction(menu);
    auto *brand = new QLabel(QStringLiteral("静水空间 · JSSpace"), menu);
    brand->setStyleSheet(QStringLiteral(
        "color:#7dd3fc;font-size:12px;font-weight:700;letter-spacing:1px;"
        "padding:6px 14px 4px 14px"));
    header->setDefaultWidget(brand);
    menu->addAction(header);

    QAction *showAction = menu->addAction(QStringLiteral("打开主界面"));
    connect(showAction, &QAction::triggered, this, [this]() { showFromTray(); });

    QAction *reloadAction = menu->addAction(QStringLiteral("刷新当前页面"));
    connect(reloadAction, &QAction::triggered, this, [this]() {
        if (m_showingError) {
            navigateTo(m_homeUrl);
        } else {
            m_view->reload();
        }
    });

    m_trayBackAction = menu->addAction(QStringLiteral("返回上一页"));
    connect(m_trayBackAction, &QAction::triggered, m_view, &QWebEngineView::back);

    // 代理子菜单：状态、开关、系统代理与节点快切。
    buildProxyMenu();

    // 工具子菜单：图片压缩、编码转换，以及上传/导入入口。
    QMenu *toolsMenu = menu->addMenu(QStringLiteral("工具"));
    QAction *compressAction = toolsMenu->addAction(QStringLiteral("图片压缩…"));
    connect(compressAction, &QAction::triggered, this, [this]() {
        ImageCompressDialog dialog(this);
        dialog.exec();
    });
    QAction *encodingAction = toolsMenu->addAction(QStringLiteral("编码转换…"));
    connect(encodingAction, &QAction::triggered, this, [this]() {
        EncodingToolDialog dialog(this);
        dialog.exec();
    });
    toolsMenu->addSeparator();
    QAction *uploadImageAction = toolsMenu->addAction(QStringLiteral("上传图片资源…"));
    connect(uploadImageAction, &QAction::triggered, this,
            [this]() { uploadMediaFile(QStringLiteral("image")); });
    QAction *uploadVideoAction = toolsMenu->addAction(QStringLiteral("上传视频资源…"));
    connect(uploadVideoAction, &QAction::triggered, this,
            [this]() { uploadMediaFile(QStringLiteral("video")); });
    QAction *importPageAction = toolsMenu->addAction(QStringLiteral("导入网页文件到「我的网页」…"));
    connect(importPageAction, &QAction::triggered, this, &MainWindow::importHtmlFile);

    menu->addSeparator();

    m_trayMusicTitle = menu->addAction(QStringLiteral("正在播放"));
    m_trayMusicTitle->setEnabled(false);
    m_trayPrevAction = menu->addAction(QStringLiteral("上一首"));
    connect(m_trayPrevAction, &QAction::triggered, this,
            [this]() { runMusic(QStringLiteral("next(-1)")); });
    m_trayPlayAction = menu->addAction(QStringLiteral("播放 / 暂停"));
    connect(m_trayPlayAction, &QAction::triggered, this,
            [this]() { runMusic(QStringLiteral("toggle()")); });
    m_trayNextAction = menu->addAction(QStringLiteral("下一首"));
    connect(m_trayNextAction, &QAction::triggered, this,
            [this]() { runMusic(QStringLiteral("next(1)")); });
    m_trayMusicSeparator = menu->addSeparator();

    m_trayDndAction = menu->addAction(QStringLiteral("通知免打扰"));
    m_trayDndAction->setCheckable(true);
    const bool muted = QSettings().value(QStringLiteral("notify/muted"), false).toBool();
    m_trayDndAction->setChecked(muted);
    if (m_notifier) {
        m_notifier->setMuted(muted);
    }
    connect(m_trayDndAction, &QAction::toggled, this, [this](bool on) {
        if (m_notifier) {
            m_notifier->setMuted(on);
        }
        QSettings().setValue(QStringLiteral("notify/muted"), on);
    });

    m_trayAutoStartAction = menu->addAction(QStringLiteral("开机自动启动"));
    m_trayAutoStartAction->setCheckable(true);
    connect(m_trayAutoStartAction, &QAction::toggled, this, [](bool on) {
        QSettings runKey(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
        if (on) {
            runKey.setValue(QStringLiteral("JSSpace"), autoStartCommand());
        } else {
            runKey.remove(QStringLiteral("JSSpace"));
        }
        QSettings().setValue(QStringLiteral("autostart/initialized"), true);
    });

    menu->addSeparator();

    QAction *openDownloads = menu->addAction(QStringLiteral("打开下载目录"));
    connect(openDownloads, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(downloadDirectory()));
    });

    QAction *aboutAction = menu->addAction(QStringLiteral("关于静水空间"));
    connect(aboutAction, &QAction::triggered, this, [this]() {
        QMessageBox::about(
            this, QStringLiteral("关于静水空间"),
            QStringLiteral("静水空间桌面客户端 v%1\n\n"
                           "基于 Qt WebEngine 构建，可直接访问 jsspace.xyz 站点，"
                           "支持网页通知、下载与音乐播放。\n"
                           "断网时会自动还原最近一次缓存的页面。")
                .arg(QString::fromLatin1(kAppVersion)));
    });

    menu->addSeparator();

    QAction *quitAction = menu->addAction(QStringLiteral("退出"));
    connect(quitAction, &QAction::triggered, this, [this]() {
        m_forceQuit = true;
        // 退出前还原系统代理，避免把整机网络留在死端口上。
        if (m_proxy) {
            m_proxy->shutdown();
        }
        qApp->quit();
    });

    // 展开时刷新动态项：返回可用性、当前曲目、开机自启状态。
    connect(menu, &QMenu::aboutToShow, this, [this]() {
        refreshProxyMenu();
        if (m_trayBackAction) {
            m_trayBackAction->setEnabled(m_view->history()->canGoBack());
        }
        // 窗口隐藏到托盘时子控件 isVisible() 为 false，这里用 isHidden() 判断。
        const bool musicVisible = m_musicBar && !m_musicBar->isHidden();
        m_trayMusicTitle->setVisible(musicVisible);
        m_trayPrevAction->setVisible(musicVisible);
        m_trayPlayAction->setVisible(musicVisible);
        m_trayNextAction->setVisible(musicVisible);
        m_trayMusicSeparator->setVisible(musicVisible);
        if (musicVisible) {
            const QString title = m_musicTitle->text();
            const QString artist = m_musicArtist->text();
            m_trayMusicTitle->setText(artist.isEmpty()
                                          ? title
                                          : QStringLiteral("%1 · %2").arg(title, artist));
            m_trayPlayAction->setText(m_musicPlay->text() == QStringLiteral("⏸")
                                          ? QStringLiteral("暂停播放")
                                          : QStringLiteral("继续播放"));
        }
        QSettings runKey(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
        const QSignalBlocker blocker(m_trayAutoStartAction);
        m_trayAutoStartAction->setChecked(
            runKey.value(QStringLiteral("JSSpace")).toString() == autoStartCommand());
    });

    m_tray->setContextMenu(menu);
}

/// 构建托盘里的「代理」子菜单。
///
/// 只放高频操作：看状态、开关内核、开关系统代理、秒切节点。
/// 全部配置都收进「代理设置…」窗口，避免托盘菜单过长。
void MainWindow::buildProxyMenu()
{
    if (!m_proxy || !m_trayMenu) {
        return;
    }

    m_proxyMenu = m_trayMenu->addMenu(QStringLiteral("代理"));
    // 子菜单是独立对象，把托盘菜单的深色样式带过去（选择器改成通用 QMenu）。
    m_proxyMenu->setStyleSheet(
        m_trayMenu->styleSheet().replace(QStringLiteral("QMenu#trayMenu"),
                                         QStringLiteral("QMenu")));

    m_proxyStatusAction = m_proxyMenu->addAction(QStringLiteral("内核未运行"));
    m_proxyStatusAction->setEnabled(false);

    m_proxyToggleAction = m_proxyMenu->addAction(QStringLiteral("启动代理"));
    connect(m_proxyToggleAction, &QAction::triggered, this, [this]() {
        if (!m_proxy) {
            return;
        }
        if (m_proxy->isRunning()) {
            m_proxy->stop();
        } else {
            QString error;
            if (!m_proxy->start(&error) && m_tray) {
                m_tray->showMessage(QStringLiteral("代理"), error, QSystemTrayIcon::Warning, 4000);
            }
        }
        refreshProxyMenu();
    });

    m_proxySystemAction = m_proxyMenu->addAction(QStringLiteral("设置 Windows 系统代理"));
    m_proxySystemAction->setCheckable(true);
    connect(m_proxySystemAction, &QAction::toggled, this, [this](bool on) {
        if (!m_proxy) {
            return;
        }
        ProxySettings settings = m_proxy->store()->settings();
        if (settings.enableSystemProxy == on) {
            return;
        }
        settings.enableSystemProxy = on;
        m_proxy->store()->setSettings(settings);
        m_proxy->applySettings();
        refreshProxyMenu();
    });

    m_proxyNodesMenu = m_proxyMenu->addMenu(QStringLiteral("切换节点"));
    m_proxyNodesMenu->setStyleSheet(m_proxyMenu->styleSheet());

    m_proxyMenu->addSeparator();
    QAction *settingsAction = m_proxyMenu->addAction(QStringLiteral("代理设置…"));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openProxySettings);
}

/// 按当前内核/系统代理/节点状态刷新子菜单。
void MainWindow::refreshProxyMenu()
{
    if (!m_proxy || !m_proxyMenu) {
        return;
    }
    const bool running = m_proxy->isRunning();
    const bool systemProxy = m_proxy->systemProxyActive();
    const ProxyNode active = m_proxy->store()->activeNode();

    if (m_proxyStatusAction) {
        m_proxyStatusAction->setText(
            running ? QStringLiteral("内核运行中 · %1")
                          .arg(systemProxy ? QStringLiteral("系统代理已开")
                                           : QStringLiteral("系统代理未开"))
                    : QStringLiteral("内核未运行"));
    }
    if (m_proxyToggleAction) {
        m_proxyToggleAction->setText(running ? QStringLiteral("停止代理")
                                             : QStringLiteral("启动代理"));
    }
    if (m_proxySystemAction) {
        const QSignalBlocker blocker(m_proxySystemAction);
        m_proxySystemAction->setChecked(m_proxy->store()->settings().enableSystemProxy);
        m_proxySystemAction->setEnabled(true);
    }

    if (m_proxyNodesMenu) {
        m_proxyNodesMenu->clear();
        const QList<ProxyNode> nodes = m_proxy->store()->nodes();
        if (nodes.isEmpty()) {
            QAction *empty = m_proxyNodesMenu->addAction(
                QStringLiteral("还没有节点，请在「代理设置…」里导入"));
            empty->setEnabled(false);
        } else {
            int shown = 0;
            for (const ProxyNode &node : nodes) {
                if (shown >= 30) {
                    QAction *more = m_proxyNodesMenu->addAction(
                        QStringLiteral("更多节点请在代理设置里切换"));
                    more->setEnabled(false);
                    break;
                }
                ++shown;
                QString label = node.name;
                if (!node.name.contains(node.address, Qt::CaseInsensitive)) {
                    label = QStringLiteral("%1 · %2").arg(node.name, node.endpoint());
                }
                QAction *action = m_proxyNodesMenu->addAction(label);
                action->setCheckable(true);
                action->setChecked(!active.id.isEmpty() && node.id == active.id);
                const QString nodeId = node.id;
                connect(action, &QAction::triggered, this, [this, nodeId]() {
                    if (!m_proxy) {
                        return;
                    }
                    QString error;
                    if (!m_proxy->setActiveNode(nodeId, &error) && m_tray) {
                        m_tray->showMessage(QStringLiteral("代理"), error,
                                            QSystemTrayIcon::Warning, 4000);
                    }
                    refreshProxyMenu();
                });
            }
        }
    }

    if (m_tray) {
        m_tray->setToolTip(running ? QStringLiteral("静水空间 · 代理已开启")
                                   : QStringLiteral("静水空间"));
    }
}

void MainWindow::openProxySettings()
{
    if (!m_proxy) {
        return;
    }
    ProxySettingsDialog dialog(m_proxy, this);
    dialog.exec();
    refreshProxyMenu();
}

WebDropView::WebDropView(QWidget *parent)
    : QWebEngineView(parent)
{
    setAcceptDrops(true);
}

void WebDropView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile() && isHtmlFile(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    QWebEngineView::dragEnterEvent(event);
}

void WebDropView::dropEvent(QDropEvent *event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        QStringList paths;
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile() && isHtmlFile(url.toLocalFile())) {
                paths << url.toLocalFile();
            }
        }
        if (!paths.isEmpty()) {
            event->acceptProposedAction();
            if (filesDropped) {
                filesDropped(paths);
            }
            return;
        }
    }
    QWebEngineView::dropEvent(event);
}

void MainWindow::showViewContextMenu(const QPoint &pos)
{
    QMenu menu(this);
    if (QWebEnginePage *page = m_view->page()) {
        menu.addAction(page->action(QWebEnginePage::Back));
        menu.addAction(page->action(QWebEnginePage::Forward));
        menu.addAction(page->action(QWebEnginePage::Reload));
        menu.addSeparator();
        menu.addAction(page->action(QWebEnginePage::Copy));
        menu.addAction(page->action(QWebEnginePage::SelectAll));
        menu.addSeparator();
    }

    QAction *uploadImage = menu.addAction(QStringLiteral("上传图片到图片资源…"));
    QAction *uploadVideo = menu.addAction(QStringLiteral("上传视频到视频资源…"));
    QAction *importPage = menu.addAction(QStringLiteral("导入网页文件到「我的网页」…"));
    menu.addSeparator();
    QAction *compress = menu.addAction(QStringLiteral("图片压缩…"));
    QAction *encoding = menu.addAction(QStringLiteral("编码转换…"));

    QAction *chosen = menu.exec(m_view->mapToGlobal(pos));
    if (!chosen) {
        return;
    }
    if (chosen == uploadImage) {
        uploadMediaFile(QStringLiteral("image"));
    } else if (chosen == uploadVideo) {
        uploadMediaFile(QStringLiteral("video"));
    } else if (chosen == importPage) {
        importHtmlFile();
    } else if (chosen == compress) {
        ImageCompressDialog dialog(this);
        dialog.exec();
    } else if (chosen == encoding) {
        EncodingToolDialog dialog(this);
        dialog.exec();
    }
}

QString MainWindow::cookieHeaderFor(const QUrl &url) const
{
    QStringList parts;
    const QString host = url.host();
    for (const QNetworkCookie &cookie : m_cookies) {
        if (cookie.isSecure() && url.scheme() != QStringLiteral("https")) {
            continue;
        }
        QString domain = cookie.domain();
        if (domain.startsWith(QLatin1Char('.'))) {
            domain = domain.mid(1);
        }
        if (!domain.isEmpty() && host != domain
            && !host.endsWith(QStringLiteral(".") + domain)) {
            continue;
        }
        parts << QString::fromLatin1(cookie.toRawForm(QNetworkCookie::NameAndValueOnly));
    }
    return parts.join(QStringLiteral("; "));
}

void MainWindow::uploadMediaFile(const QString &kind)
{
    const bool video = kind == QStringLiteral("video");
    const QString path = QFileDialog::getOpenFileName(
        this, video ? QStringLiteral("选择要上传的视频") : QStringLiteral("选择要上传的图片"),
        QString(),
        video ? QStringLiteral("视频文件 (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.flv)")
              : QStringLiteral("图片文件 (*.jpg *.jpeg *.png *.gif *.webp *.bmp *.avif)"));
    if (path.isEmpty()) {
        return;
    }
    startMediaUpload(path, video);
}

void MainWindow::startMediaUpload(const QString &path, bool video)
{
    if (!m_network || !m_view || !m_view->page()) {
        return;
    }
    const QUrl base = m_view->url().isEmpty() ? m_homeUrl : m_view->url();
    const QUrl endpoint = base.resolved(QUrl(QStringLiteral("/api/media/upload")));
    const QString fileName = QFileInfo(path).fileName();

    statusBar()->showMessage(QStringLiteral("正在读取登录状态…"));
    m_view->page()->runJavaScript(
        QStringLiteral("(function(){var m=document.querySelector('meta[name=\"csrf-token\"]');"
                       "return m?m.content:'';})()"),
        [this, path, video, endpoint, fileName](const QVariant &token) {
            const QString csrf = token.toString();
            if (csrf.isEmpty()) {
                statusBar()->clearMessage();
                QMessageBox::warning(
                    this, QStringLiteral("上传失败"),
                    QStringLiteral("没有找到登录凭证，请先在客户端中登录网站再上传。"));
                return;
            }
            sendMediaUpload(path, video, endpoint, fileName, csrf);
        });
}

void MainWindow::sendMediaUpload(const QString &path, bool video, const QUrl &endpoint,
                                 const QString &fileName, const QString &csrf)
{
    auto *file = new QFile(path);
    if (!file->open(QIODevice::ReadOnly)) {
        delete file;
        QMessageBox::warning(this, QStringLiteral("上传失败"),
                             QStringLiteral("无法读取文件：%1").arg(path));
        return;
    }

    auto *multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    auto addField = [multi](const QString &name, const QString &value) {
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"%1\"").arg(name));
        part.setBody(value.toUtf8());
        multi->append(part);
    };
    addField(QStringLiteral("name"), QFileInfo(fileName).completeBaseName());
    addField(QStringLiteral("preset"), QStringLiteral("standard"));
    addField(QStringLiteral("transcode"), video ? QStringLiteral("1") : QStringLiteral("0"));

    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"").arg(fileName));
    filePart.setHeader(QNetworkRequest::ContentTypeHeader,
                       QStringLiteral("application/octet-stream"));
    filePart.setBodyDevice(file);
    file->setParent(multi);
    multi->append(filePart);

    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("multipart/form-data; boundary=%1")
                          .arg(QString::fromLatin1(multi->boundary())));
    request.setRawHeader("X-CSRF-TOKEN", csrf.toUtf8());
    request.setRawHeader("Cookie", cookieHeaderFor(endpoint).toUtf8());
    request.setRawHeader("X-Requested-With", "XMLHttpRequest");

    QNetworkReply *reply = m_network->post(request, multi);
    multi->setParent(reply);

    const QString label = video ? QStringLiteral("视频") : QStringLiteral("图片");
    connect(reply, &QNetworkReply::uploadProgress, this,
            [this, label](qint64 sent, qint64 total) {
                if (total > 0) {
                    statusBar()->showMessage(
                        QStringLiteral("正在上传%1… %2%").arg(label).arg(sent * 100 / total));
                }
            });
    connect(reply, &QNetworkReply::finished, this, [this, reply, label, fileName]() {
        reply->deleteLater();
        statusBar()->clearMessage();
        const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object();
        const QString error = result.value(QStringLiteral("error")).toString();
        if (reply->error() != QNetworkReply::NoError || !error.isEmpty()
            || result.value(QStringLiteral("id")).toString().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("上传失败"),
                                 error.isEmpty() ? reply->errorString() : error);
            return;
        }
        const QString name = result.value(QStringLiteral("name")).toString(fileName);
        statusBar()->showMessage(QStringLiteral("%1「%2」上传完成").arg(label, name), 6000);
        if (m_tray) {
            m_tray->showMessage(QStringLiteral("上传完成"),
                                QStringLiteral("%1「%2」已上传到服务器").arg(label, name),
                                QSystemTrayIcon::Information, 4000);
        }
    });
}

void MainWindow::importHtmlFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要导入的网页文件"), QString(),
        QStringLiteral("网页文件 (*.html *.htm *.xhtml);;所有文件 (*.*)"));
    if (!path.isEmpty()) {
        importHtmlFromPath(path);
    }
}

void MainWindow::importHtmlFromPath(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("导入失败"),
                             QStringLiteral("无法读取文件：%1").arg(path));
        return;
    }
    const QByteArray raw = file.readAll();
    file.close();

    // 未声明编码的旧网页常见 GBK，UTF-8 解码出现替换字符时回退 GBK。
    QString html = QString::fromUtf8(raw);
    if (html.contains(QChar(0xFFFD))) {
        html = decodeGbkBytes(raw);
    }
    QString title;
    static const QRegularExpression titlePattern(
        QStringLiteral("<title[^>]*>(.*?)</title>"),
        QRegularExpression::CaseInsensitiveOption
            | QRegularExpression::DotMatchesEverythingOption);
    const auto match = titlePattern.match(html);
    if (match.hasMatch()) {
        title = match.captured(1).simplified();
    }
    if (title.isEmpty()) {
        title = QFileInfo(path).completeBaseName();
    }
    if (html.size() > 100000) {
        QMessageBox::warning(
            this, QStringLiteral("导入失败"),
            QStringLiteral("网页内容超过 10 万字符，无法导入「我的网页」。"));
        return;
    }

    m_pendingImport = QJsonObject{{QStringLiteral("title"), title},
                                  {QStringLiteral("html"), html}};
    m_pendingImportActive = true;

    if (m_view->url().path().compare(QStringLiteral("/Mine"), Qt::CaseInsensitive) == 0) {
        applyPendingImport();
    } else {
        navigateTo(m_homeUrl.resolved(QUrl(QStringLiteral("/Mine"))));
        statusBar()->showMessage(QStringLiteral("正在打开「我的网页」…"), 4000);
    }
}

void MainWindow::applyPendingImport()
{
    if (!m_pendingImportActive || !m_view || !m_view->page()) {
        return;
    }
    const QByteArray data = QJsonDocument(m_pendingImport).toJson(QJsonDocument::Compact);
    const QString script =
        QStringLiteral(R"JS(
(function (data) {
  var title = document.querySelector('[name="Title"]');
  var html = document.querySelector('[name="Html"]');
  if (!title || !html) { return 'noform'; }
  title.value = data.title;
  html.value = data.html;
  var slug = document.querySelector('[name="Slug"]');
  if (slug) { slug.value = data.slug || ''; }
  var summary = document.querySelector('[name="Summary"]');
  if (summary) { summary.value = data.summary || ''; }
  ['input', 'change'].forEach(function (ev) {
    title.dispatchEvent(new Event(ev, { bubbles: true }));
    html.dispatchEvent(new Event(ev, { bubbles: true }));
  });
  var form = title.closest('form');
  if (form) { form.scrollIntoView({ block: 'center' }); }
  return 'ok';
})(%1);)JS")
            .arg(QString::fromUtf8(data));

    m_pendingImportActive = false;
    m_pendingImport = QJsonObject();
    m_view->page()->runJavaScript(script, [this](const QVariant &result) {
        if (result.toString() == QStringLiteral("ok")) {
            statusBar()->showMessage(
                QStringLiteral("网页内容已填入，确认无误后点击「提交网页」保存"), 8000);
        } else {
            QMessageBox::information(
                this, QStringLiteral("导入网页"),
                QStringLiteral("没有找到「我的网页」的编辑表单，请确认已登录并有新建页面权限。"));
        }
    });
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
    window.jsSpaceVideo = function (o) {
      try { channel.objects.jsSpacePlayer.play(JSON.stringify(o || {})); return true; } catch (e) { return false; }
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

void MainWindow::injectMusicBridge()
{
    if (!m_view || !m_view->page()) {
        return;
    }
    m_view->page()->runJavaScript(QString::fromUtf8(kMusicBridgeScript));
}

void MainWindow::injectVideoBridge()
{
    if (!m_view || !m_view->page()) {
        return;
    }
    m_view->page()->runJavaScript(QString::fromUtf8(kVideoBridgeScript));
}

void MainWindow::playNativeVideo(const QString &payload)
{
    const QJsonDocument doc = QJsonDocument::fromJson(payload.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QUrl url(obj.value(QStringLiteral("url")).toString());
    if (!url.isValid()) {
        return;
    }
    if (!m_videoPlayer) {
        m_videoPlayer = new VideoPlayerDialog(this);
        connect(m_videoPlayer, &VideoPlayerDialog::playFailed, this, [this]() {
            // 原生播放失败时恢复网页内播放（网页支持的格式仍可观看）。
            if (m_view && m_view->page()) {
                m_view->page()->runJavaScript(QStringLiteral(
                    "(function(){window.__jsspaceVideoResume=true;window.__jsspaceNativeSrc='';"
                    "var v=window.__jsspaceWebVideo;"
                    "if(v){try{v.play();}catch(e){}}"
                    "setTimeout(function(){window.__jsspaceVideoResume=false;},1500);})();"));
            }
        });
        // 原生视频播放时把标题与作者交给系统媒体控制面板。
        connect(m_videoPlayer, &VideoPlayerDialog::mediaStateChanged, this,
                [this](const QString &title, const QString &artist, bool playing,
                       bool active) {
                    m_videoMediaActive = active;
                    if (!active && m_view && m_view->page()) {
                        // 播放窗口关闭后允许再次点击同一视频重新打开。
                        m_view->page()->runJavaScript(
                            QStringLiteral("window.__jsspaceNativeSrc='';"));
                    }
                    if (m_mediaSession) {
                        m_mediaSession->update(title, artist, playing, active, true);
                    }
                });
    }
    m_videoPlayer->play(url, obj.value(QStringLiteral("title")).toString(),
                        obj.value(QStringLiteral("artist")).toString());
}

void MainWindow::runMusic(const QString &call)
{
    if (!m_view || !m_view->page()) {
        return;
    }
    m_view->page()->runJavaScript(
        QStringLiteral("window.__jsspaceMusic && window.__jsspaceMusic.%1;").arg(call));
}

void MainWindow::pollMusicState()
{
    if (!m_view || !m_view->page() || !m_musicBar) {
        return;
    }
    m_view->page()->runJavaScript(
        QStringLiteral("window.__jsspaceMusic ? window.__jsspaceMusic.state() : ''"),
        [this](const QVariant &value) {
            if (!m_musicBar) {
                return;
            }
            const QString json = value.toString();
            if (json.isEmpty()) {
                m_musicDismissed = false;
                if (!m_videoMediaActive && m_mediaSession) {
                    m_mediaSession->update(QString(), QString(), false, false, false);
                }
                m_musicBar->hide();
                return;
            }
            QJsonParseError error{};
            const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &error);
            if (error.error != QJsonParseError::NoError || !doc.isObject()) {
                return;
            }
            applyMusicState(doc.object());
        });
}

void MainWindow::applyMusicState(const QJsonObject &state)
{
    if (!m_musicBar) {
        return;
    }
    const bool active = state.value(QStringLiteral("active")).toBool();
    if (!active) {
        // 原生视频播放期间由视频播放器接管系统媒体控制，避免被音乐轮询清空。
        if (!m_videoMediaActive && m_mediaSession) {
            m_mediaSession->update(QString(), QString(), false, false, false);
        }
        m_musicDismissed = false;
        m_musicBar->hide();
        return;
    }

    const bool playing = state.value(QStringLiteral("playing")).toBool();
    const QString title = state.value(QStringLiteral("title")).toString();
    const QString artist = state.value(QStringLiteral("artist")).toString();
    const bool video = state.value(QStringLiteral("kind")).toString()
                       == QStringLiteral("video");

    // 网页内联视频只同步到系统媒体控制，不占用底部音乐条。
    if (video) {
        if (!m_videoMediaActive && m_mediaSession) {
            m_mediaSession->update(title, artist, playing, true, true);
        }
        m_musicDismissed = false;
        m_musicBar->hide();
        return;
    }

    if (!m_videoMediaActive && m_mediaSession) {
        m_mediaSession->update(title, artist, playing, true, false);
    }

    // 用户主动关闭后保持隐藏，直到网页里重新开始播放。
    if (m_musicDismissed) {
        if (!playing) {
            m_musicBar->hide();
            return;
        }
        m_musicDismissed = false;
    }
    m_musicBar->show();

    m_musicTitle->setText(title);
    m_musicArtist->setText(artist);
    m_musicPlay->setText(playing ? QStringLiteral("⏸") : QStringLiteral("▶"));

    const double duration = state.value(QStringLiteral("duration")).toDouble();
    const double position = state.value(QStringLiteral("currentTime")).toDouble();
    const int durationMs = static_cast<int>(qBound(0.0, duration, 24.0 * 3600.0) * 1000);
    m_musicSeek->setRange(0, durationMs);
    if (!m_musicSeeking) {
        m_musicSeek->setValue(qBound(0, static_cast<int>(position * 1000), durationMs));
        m_musicTime->setText(formatTime(position) + QStringLiteral(" / ")
                             + formatTime(duration));
    }
    if (!m_musicVolume->isSliderDown()) {
        QSignalBlocker blocker(m_musicVolume);
        m_musicVolume->setValue(
            qBound(0, static_cast<int>(state.value(QStringLiteral("volume")).toDouble() * 100),
                   100));
    }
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
    QString suggested = download->suggestedFileName();
    if (suggested.isEmpty()) {
        suggested = QStringLiteral("下载文件");
    }
    const QString defaultPath = QDir(downloadDirectory()).filePath(suggested);
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存文件"), defaultPath);
    if (path.isEmpty()) {
        download->cancel();
        return;
    }

    const QFileInfo info(path);
    download->setDownloadDirectory(info.absolutePath());
    download->setDownloadFileName(info.fileName());
    download->accept();

    auto *bar = new QProgressBar(this);
    bar->setObjectName(QStringLiteral("downloadBar"));
    bar->setFixedWidth(180);
    bar->setRange(0, 100);
    bar->setValue(0);
    bar->setFormat(QStringLiteral("%p%"));
    statusBar()->addPermanentWidget(bar);
    m_downloadBars.insert(download, bar);
    statusBar()->showMessage(QStringLiteral("正在下载：%1").arg(info.fileName()));

    connect(download, &QWebEngineDownloadRequest::receivedBytesChanged, this,
            [this, download]() {
                auto *progress = m_downloadBars.value(download);
                if (!progress) {
                    return;
                }
                const qint64 total = download->totalBytes();
                if (total > 0) {
                    progress->setRange(0, 100);
                    progress->setValue(static_cast<int>(download->receivedBytes() * 100 / total));
                } else {
                    progress->setRange(0, 0);
                }
            });

    connect(download, &QWebEngineDownloadRequest::stateChanged, this,
            [this, download, path](QWebEngineDownloadRequest::DownloadState state) {
                if (state == QWebEngineDownloadRequest::DownloadInProgress) {
                    return;
                }
                if (auto *progress = m_downloadBars.take(download)) {
                    statusBar()->removeWidget(progress);
                    progress->deleteLater();
                }
                if (state == QWebEngineDownloadRequest::DownloadCompleted) {
                    statusBar()->showMessage(
                        QStringLiteral("下载完成：%1").arg(path), 10000);
                    auto *box = new QMessageBox(
                        QMessageBox::Information, QStringLiteral("下载完成"),
                        QStringLiteral("文件已保存到：\n%1").arg(path),
                        QMessageBox::NoButton, this);
                    auto *openFile = box->addButton(QStringLiteral("打开文件"),
                                                    QMessageBox::AcceptRole);
                    auto *openDir = box->addButton(QStringLiteral("打开文件夹"),
                                                   QMessageBox::ActionRole);
                    box->addButton(QStringLiteral("关闭"), QMessageBox::RejectRole);
                    box->setAttribute(Qt::WA_DeleteOnClose);
                    connect(box, &QMessageBox::finished, this,
                            [box, openFile, openDir, path](int) {
                                if (box->clickedButton() == openFile) {
                                    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
                                } else if (box->clickedButton() == openDir) {
                                    QDesktopServices::openUrl(
                                        QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
                                }
                            });
                    box->show();
                } else {
                    QString reason = download->interruptReasonString();
                    if (reason.isEmpty()) {
                        reason = QStringLiteral("网络中断或文件写入失败");
                    }
                    statusBar()->showMessage(
                        QStringLiteral("下载失败：%1（%2）").arg(QFileInfo(path).fileName(), reason),
                        12000);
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

void MainWindow::savePageSnapshot(const QUrl &url)
{
    if (!url.isValid()
        || (url.scheme() != QStringLiteral("https")
            && url.scheme() != QStringLiteral("http"))) {
        return;
    }
    // toHtml 是异步回调，捕获当时的地址，避免页面跳转后存错位置。
    const QUrl target = url;
    m_view->page()->toHtml([target](const QString &html) {
        if (html.size() < 512) {
            return;
        }
        const QString dir = snapshotDir();
        QFile file(dir + QStringLiteral("/") + snapshotKey(target)
                   + QStringLiteral(".html"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return;
        }
        file.write(html.toUtf8());
        file.close();
        // 只保留最近 30 个页面，避免快照长期占用磁盘。
        const QFileInfoList files = QDir(dir).entryInfoList(
            QStringList{QStringLiteral("*.html")}, QDir::Files, QDir::Time);
        for (int i = 30; i < files.size(); ++i) {
            QFile::remove(files.at(i).absoluteFilePath());
        }
    });
}

bool MainWindow::showCachedPage(const QUrl &url)
{
    if (!url.isValid()) {
        return false;
    }
    QFile file(snapshotDir() + QStringLiteral("/") + snapshotKey(url)
               + QStringLiteral(".html"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QString html = QString::fromUtf8(file.readAll());
    if (html.size() < 512) {
        return false;
    }
    // 用原地址作为 baseUrl，页面内相对链接与站点脚本仍可正常工作。
    m_view->setHtml(html, url);
    statusBar()->showMessage(QStringLiteral("当前离线，已还原上次缓存的页面"), 8000);
    return true;
}

void MainWindow::setFullScreenMode(bool on)
{
    if (m_escShortcut) {
        m_escShortcut->setEnabled(on);
    }
    if (on) {
        if (!isFullScreen()) {
            m_windowedGeometry = geometry();
        }
        // 不再改动窗口标志位，避免重建原生窗口后出现无法退出的独占全屏。
        if (m_sidebar) {
            m_sidebar->hide();
        }
        statusBar()->hide();
        showFullScreen();
    } else {
        if (m_sidebar) {
            m_sidebar->show();
        }
        statusBar()->show();
        showNormal();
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

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    // 快捷键未命中时兜底：F11 切换全屏，Esc 退出全屏。
    if (event->key() == Qt::Key_F11) {
        setFullScreenMode(!isFullScreen());
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && isFullScreen()) {
        setFullScreenMode(false);
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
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
