#include "main_window.h"

#include "asset_service.h"
#include "cef_view.h"
#include "miniapp_dialog.h"
#include "custom_window.h"
#include "pet_window.h"
#ifdef JSSPACE_HAS_LIVE2D
#include "live2d/live2d_window.h"
#include "live2d/live2d_preview_dialog.h"
#include "live2d/lpk_import.h"
#endif
#include "media_session.h"
#include "notifier.h"
#include "proxy/proxy_service.h"
#include "proxy/proxy_settings_dialog.h"
#include "proxy/proxy_ui.h"
#include "proxy/xray_core.h"
#include "settings_dialog.h"
#include "startup_trace.h"
#include "stem/stem_dialog.h"
#include "local_music_dialog.h"
#include "resumable_download.h"
#include "titlebar_icons.h"
#include "tools.h"
#include "updater.h"
#include "video_player.h"

#include <QAction>
#include <QHttpMultiPart>
#include "proxy/jsl_tunnel.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QPointer>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <cmath>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QSysInfo>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidgetAction>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#endif

namespace {
constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 860;
constexpr char kAppVersion[] = "1.7.22";

#ifdef Q_OS_WIN
// Windows 11 的 DWM 属性常量（旧版 SDK 头文件里可能没有）。
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwaCaptionColor = 35;
constexpr DWORD kDwmCornerRound = 2; // DWMWCP_ROUND

/// 窗口 DPI：GetDpiForWindow 需要 Windows 10 1607+，动态取地址并回退到屏幕 DPI。
UINT windowDpiFor(HWND hwnd)
{
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    static const GetDpiForWindowFn fn = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindowFn>(
                            GetProcAddress(user32, "GetDpiForWindow"))
                      : nullptr;
    }();
    if (fn) {
        const UINT dpi = fn(hwnd);
        if (dpi > 0) {
            return dpi;
        }
    }
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) {
        ReleaseDC(nullptr, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96U;
}
#endif

/// 隐藏站点自带的顶部导航与页脚，保持原生客户端观感。
const char *kHideChromeScript = R"JS(
(function () {
  // WebGL 自检：GPU 进程初始化可能晚于页面加载，偶发失败时重试几次，
  // 避免一次临时失败就把客户端永久切到软件渲染。
  var probeAttempt = 0;
  function reportWebglUnavailable() {
    console.log('[jsspace] webgl=no renderer=- (retries exhausted)');
    if (!window.cefQuery) return;
    try {
      window.cefQuery({
        request: JSON.stringify({ __jsspace: 'app', data: { type: 'webgl', ok: false } }),
        onSuccess: function () {},
        onFailure: function () {}
      });
    } catch (e) {}
  }
  function probeWebgl() {
    var gl = null;
    var renderer = '-';
    try {
      var probe = document.createElement('canvas');
      gl = probe.getContext('webgl2') || probe.getContext('webgl');
      if (gl) {
        var info = gl.getExtension('WEBGL_debug_renderer_info');
        renderer = gl.getParameter(info ? info.UNMASKED_RENDERER_WEBGL : gl.RENDERER);
      }
    } catch (e) {
      if (probeAttempt === 0) console.log('[jsspace] webgl error ' + e);
    }
    if (gl) {
      console.log('[jsspace] webgl=ok renderer=' + renderer);
      return;
    }
    probeAttempt += 1;
    if (probeAttempt < 5) {
      setTimeout(probeWebgl, probeAttempt * 500);
      return;
    }
    reportWebglUnavailable();
  }
  probeWebgl();
  var id = 'jsspace-app-shell';
  if (document.getElementById(id)) return;
  var style = document.createElement('style');
  style.id = id;
  style.textContent = 'header.topbar{display:none!important}'
    + '.nav-backdrop,.nav-toggle{display:none!important}'
    + 'footer.footer{display:none!important}'
    + 'body{padding-top:0!important}'
    // 接管页面滚动条绘制：新版 Chromium 已弃用 ::-webkit-scrollbar，改用标准 scrollbar-width / scrollbar-color，
    // 细窄圆角滑块并跟随站点主题色；下面保留 WebKit 规则兼容旧内核。
    + 'html,*{scrollbar-width:thin!important;'
    + 'scrollbar-color:rgba(148,163,184,.46) transparent!important;'
    + 'scrollbar-color:color-mix(in srgb,var(--muted) 52%,transparent) transparent!important}'
    + '*::-webkit-scrollbar{width:10px;height:10px}'
    + '*::-webkit-scrollbar-track{background:transparent}'
    + '*::-webkit-scrollbar-thumb{background:rgba(148,163,184,.34);'
    + 'background:color-mix(in srgb,var(--muted) 42%,transparent);'
    + 'border:2px solid transparent;border-radius:999px;background-clip:padding-box}'
    + '*::-webkit-scrollbar-thumb:hover{background:rgba(148,163,184,.56);'
    + 'background:color-mix(in srgb,var(--accent) 60%,transparent);'
    + 'border:2px solid transparent;border-radius:999px;background-clip:padding-box}'
    + '*::-webkit-scrollbar-thumb:active{background:rgba(148,163,184,.78);'
    + 'background:color-mix(in srgb,var(--accent) 82%,transparent);'
    + 'border:2px solid transparent;border-radius:999px;background-clip:padding-box}'
    + '*::-webkit-scrollbar-corner{background:transparent}'
    + '*::-webkit-scrollbar-button{display:none;width:0;height:0}';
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

  // 站点当前外观预设：body 上的 theme-* 类与 :root 的计算色值，供原生侧栏同步配色。
  var rootStyle = getComputedStyle(document.documentElement);
  function cssVar(name) { return (rootStyle.getPropertyValue(name) || '').trim(); }
  var bodyCls = document.body ? (' ' + document.body.className + ' ') : ' ';
  var themeKey = '';
  bodyCls.split(/\s+/).forEach(function (c) {
    if (c.indexOf('theme-') === 0 && c !== 'theme-light' && c !== 'theme-flow' && c !== 'theme-dark') {
      themeKey = c.slice(6);
    }
  });
  var theme = {
    key: themeKey,
    light: bodyCls.indexOf(' theme-light ') >= 0,
    animated: bodyCls.indexOf(' theme-flow ') >= 0,
    colors: {
      bg: cssVar('--bg'),
      surface: cssVar('--surface'),
      surface2: cssVar('--surface-2'),
      surface3: cssVar('--surface-3'),
      border: cssVar('--border'),
      text: cssVar('--text'),
      muted: cssVar('--muted'),
      accent: cssVar('--accent'),
      accentDim: cssVar('--accent-dim'),
      accentInk: cssVar('--accent-ink'),
      blue: cssVar('--blue'),
      danger: cssVar('--danger')
    }
  };
  return JSON.stringify({
    nav: nav,
    more: more,
    mark: mark ? (mark.textContent || '').trim() : '静',
    site: site || document.title || '静水空间',
    avatar: avatar ? (avatar.textContent || '').trim() : '',
    user: user ? abs(user.getAttribute('href')) : (login ? abs(login.getAttribute('href')) : ''),
    loggedIn: !!user,
    theme: theme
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
  function streamUrlOf(raw) {
    try {
      var u = new URL(raw || '', location.href);
      if (/^\/media\/audio\/[^\/]+$/.test(u.pathname)) {
        u.pathname = u.pathname + '/stream';
        u.search = '';
        return u.href;
      }
      return u.href;
    } catch (e) {
      return raw || '';
    }
  }

  function streamSrc(a) {
    return streamUrlOf(a.getAttribute('src') || a.currentSrc || a.src || '');
  }

  // 新版音乐页用自定义播放器，页面里只有一个 audio，曲目信息挂在这些节点上。
  function trackNodes() {
    return [].slice.call(document.querySelectorAll('[data-track-id][data-track-src]'));
  }

  function miniPlayerAudio() {
    return document.querySelector('[data-mp-audio]');
  }

  function prepare(a) {
    var raw = a.getAttribute('src') || a.currentSrc || a.src || '';
    if (!raw) return false;
    var url = streamUrlOf(raw);
    if (!url || url === raw) return false;
    // 同一个流式地址只改写一次，切歌后地址变化会重新触发。
    if (a.getAttribute('data-jsspace-stream') === url) return false;
    a.setAttribute('data-jsspace-stream', url);
    a.setAttribute('data-jsspace-orig', raw);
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
    }, { once: true });
    try { a.src = url; } catch (e) { return false; }
    return true;
  }

  function scan() {
    var nodes = trackNodes();
    if (nodes.length) {
      var seen = {};
      var list = [];
      nodes.forEach(function (node) {
        var url = streamUrlOf(node.getAttribute('data-track-src') || '');
        if (!url || seen[url]) return;
        seen[url] = true;
        list.push({
          id: node.getAttribute('data-track-id') || '',
          title: (node.getAttribute('data-track-title') || '').trim() || ('音频 ' + (list.length + 1)),
          artist: (node.getAttribute('data-track-artist') || '').trim(),
          src: url
        });
      });
      items = list;
      current = -1;
      var hub = window.__bcMusicHub;
      var currentId = hub && hub.currentId ? hub.currentId() : '';
      if (currentId) {
        for (var i = 0; i < items.length; i++) {
          if (items[i].id === currentId) { current = i; break; }
        }
      }
      var player = miniPlayerAudio();
      if (current < 0 && player) {
        var playing = streamSrc(player);
        for (var j = 0; j < items.length; j++) {
          if (items[j].src === playing) { current = j; break; }
        }
      }
      return;
    }

    var audios = [].slice.call(document.querySelectorAll('audio'));
    items = audios.map(function (a, i) {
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
    if (trackNodes().length) {
      return miniPlayerAudio();
    }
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
    if (trackNodes().length) {
      scan();
      // 首次播放时把地址切到流式转码版本，随后再播一次。
      if (prepare(el)) {
        try { el.play(); } catch (e) {}
        return;
      }
      var target = streamSrc(el);
      for (var i = 0; i < items.length; i++) {
        if (items[i].src === target) { current = i; break; }
      }
      return;
    }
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
    if (trackNodes().length) {
      var player = miniPlayerAudio();
      var raw = player ? (player.currentSrc || player.src || '') : '';
      if (!player || !raw) {
        return JSON.stringify({ active: false, count: items.length });
      }
      scan();
      var item = current >= 0 ? items[current] : null;
      return JSON.stringify({
        active: true,
        kind: 'music',
        count: items.length,
        index: current,
        title: item ? item.title : (document.title || '音乐'),
        artist: item ? item.artist : '',
        url: item ? item.src : '',
        playing: !player.paused && !player.ended,
        currentTime: player.currentTime || 0,
        duration: isFinite(player.duration) ? player.duration : 0,
        volume: typeof player.volume === 'number' ? player.volume : 1
      });
    }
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
      url: item.src,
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
    if (trackNodes().length) {
      var deltaStep = delta || 1;
      var nextIndex = current + (deltaStep > 0 ? 1 : -1);
      if (current < 0) nextIndex = 0;
      if (nextIndex < 0) nextIndex = items.length - 1;
      if (nextIndex >= items.length) nextIndex = 0;
      current = nextIndex;
      var target = items[nextIndex];
      var hub = window.__bcMusicHub;
      if (target && hub && typeof hub.playById === 'function') {
        hub.playById(target.id);
      } else if (target) {
        var player = miniPlayerAudio();
        if (player) {
          try { player.src = target.src; player.play(); } catch (e) {}
        }
      }
      return;
    }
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

/// 网页视频接管：统一交给原生 MDK 播放器（HLS/MP4 硬件解码）。
const char *kVideoBridgeScript = R"JS(
(function () {
  if (window.__jsspaceVideoHook) return;
  window.__jsspaceVideoHook = true;

  // 是否把网页视频接管到客户端原生播放器（MDK / Qt Multimedia）。
  // 默认 false：视频直接在 CEF 网页内播放；可在「设置 → 视频播放」切换。
  var nativeOnly = window.__jsspaceNativeVideo === true;
  window.__jsspaceSetNativeVideo = function (on) { nativeOnly = !!on; };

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
      // 桥接脚本尚未就绪时稍后重试，避免加载完成瞬间的自动播放被丢弃。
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

  // 大播放按钮、控制条播放键与视频画面：开启原生播放时才接管。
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

  // 解码失败（例如编码参数不在支持列表）时，仅在开启原生播放后退回原生播放器。
  document.addEventListener('error', function (event) {
    if (!nativeOnly) return;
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
    return fromEnv.isEmpty() ? QStringLiteral("https://jsspace.xyz:6443") : fromEnv;
}

QString downloadDirectory()
{
    // 设置里指定的目录优先，失效时回退到系统下载目录。
    const QString saved =
        QSettings().value(QStringLiteral("download/dir")).toString().trimmed();
    if (!saved.isEmpty() && QDir(saved).exists()) {
        return saved;
    }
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

    // 原生上传复用网页的登录 Cookie，避免用户重复登录。
    m_network = new QNetworkAccessManager(this);
    // 私有协议通道只作用于这个 QNAM（客户端自身的服务请求），不动全局代理。
    JslTunnel::instance().applyTo(m_network);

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

    // GitHub Releases 更新检查：启动后自动检查，有新版本直接弹窗提示。
    m_updater = new Updater(QString::fromLatin1(kAppVersion), this);
    connect(m_updater, &Updater::checkFinished, this, &MainWindow::handleUpdateCheck);

    // 载入节点与设置，按设置决定是否自动拉起内核、自动更新订阅。
    // 这一步包含文件读取、内核版本探测与内核启动，可能阻塞数百毫秒以上，
    // 推迟到事件循环启动后执行，保证首帧先绘制出来不卡顿。
    refreshProxyMenu();
    QTimer::singleShot(0, this, [this]() {
        m_proxy->initialize();
        refreshProxyMenu();
    });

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

    // 站点外观在后台切换后，定时探测一次，让原生侧栏与网页跟着换肤。
    auto *themePoll = new QTimer(this);
    themePoll->setInterval(45000);
    connect(themePoll, &QTimer::timeout, this, [this]() {
        if (m_pageReady && m_view && !m_showingError) {
            refreshShell();
        }
        pollSiteTheme();
    });
    themePoll->start();

    // 启动后安静检查一次更新，有新版本时再弹窗提示。
    QTimer::singleShot(6000, this, [this]() { checkForUpdates(); });
}

MainWindow::~MainWindow()
{
    // 小程序中心是独立顶层窗口，主窗口销毁时一并关闭。
    if (m_miniAppCenter) {
        m_miniAppCenter->close();
        m_miniAppCenter = nullptr;
    }
    // 网页创建的桌面窗口/桌宠没有父窗口，需要主动关闭。
    closeCustomWindows();
    closePetWindows();
}

void MainWindow::buildTitleBar()
{
    m_titleBar = new QWidget(this);
    m_titleBar->setObjectName(QStringLiteral("mainTitleBar"));
    m_titleBar->setFixedHeight(40);
    auto *row = new QHBoxLayout(m_titleBar);
    row->setContentsMargins(10, 0, 6, 0);
    row->setSpacing(8);

    auto *mark = new QLabel(QStringLiteral("静"), m_titleBar);
    mark->setObjectName(QStringLiteral("mainTitleMark"));
    mark->setFixedSize(22, 22);
    mark->setAlignment(Qt::AlignCenter);
    mark->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    row->addWidget(mark);

    m_windowTitleLabel = new QLabel(windowTitle(), m_titleBar);
    m_windowTitleLabel->setObjectName(QStringLiteral("mainTitleText"));
    m_windowTitleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_windowTitleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    row->addWidget(m_windowTitleLabel, 1);

    auto makeButton = [this](const QString &name) {
        auto *button = new QPushButton(m_titleBar);
        button->setObjectName(name);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedSize(34, 28);
        button->setIconSize(QSize(16, 16));
        return button;
    };
    m_winPinButton = makeButton(QStringLiteral("winPin"));
    m_winPinButton->setCheckable(true);
    m_winPinButton->setToolTip(QStringLiteral("置顶窗口"));
    m_winMinButton = makeButton(QStringLiteral("winMin"));
    m_winMinButton->setToolTip(QStringLiteral("最小化"));
    m_winMaxButton = makeButton(QStringLiteral("winMax"));
    m_winMaxButton->setToolTip(QStringLiteral("最大化"));
    m_winCloseButton = makeButton(QStringLiteral("winClose"));
    m_winCloseButton->setToolTip(QStringLiteral("关闭到托盘"));
    row->addWidget(m_winPinButton);
    row->addWidget(m_winMinButton);
    row->addWidget(m_winMaxButton);
    row->addWidget(m_winCloseButton);

    connect(m_winPinButton, &QPushButton::toggled, this, &MainWindow::setWindowPinned);
    connect(m_winMinButton, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(m_winMaxButton, &QPushButton::clicked, this, &MainWindow::toggleMaximizedWindow);
    connect(m_winCloseButton, &QPushButton::clicked, this, &QWidget::close);

    if (QSettings().value(QStringLiteral("window/alwaysOnTop"), false).toBool()) {
        m_winPinButton->setChecked(true);
    }
}

void MainWindow::updateWindowTitleLabel()
{
    if (m_windowTitleLabel) {
        m_windowTitleLabel->setText(windowTitle());
    }
}

void MainWindow::applyTitleBarIcons()
{
    if (!m_winPinButton || !m_winMinButton || !m_winMaxButton || !m_winCloseButton) {
        return;
    }
    const QColor ink = m_theme.text;
    m_winPinButton->setIcon(
        makeTitleBarIcon(m_windowPinned ? TitleIconKind::PinOn : TitleIconKind::Pin,
                         m_windowPinned ? m_theme.accent : ink));
    m_winMinButton->setIcon(makeTitleBarIcon(TitleIconKind::Minimize, ink));
    m_winMaxButton->setIcon(
        makeTitleBarIcon(isMaximized() || isFullScreen() ? TitleIconKind::Restore
                                                         : TitleIconKind::Maximize,
                         ink));
    m_winCloseButton->setIcon(makeTitleBarIcon(TitleIconKind::Close, ink));
}

void MainWindow::updateTitleBarButtons()
{
    if (m_titleBar) {
        m_titleBar->setVisible(!isFullScreen());
    }
    if (m_winMaxButton) {
        m_winMaxButton->setToolTip(isMaximized() || isFullScreen() ? QStringLiteral("还原")
                                                                   : QStringLiteral("最大化"));
    }
    applyTitleBarIcons();
}

void MainWindow::toggleMaximizedWindow()
{
    if (isMaximized()) {
        showNormal();
    } else {
        showMaximized();
    }
    updateTitleBarButtons();
}

void MainWindow::setWindowPinned(bool on)
{
    m_windowPinned = on;
    QSettings().setValue(QStringLiteral("window/alwaysOnTop"), on);
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd) {
        // 直接用 SetWindowPos 切换 topmost，避免 Qt 修改窗口标志时重建/隐藏窗口。
        SetWindowPos(hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
#endif
    if (m_winPinButton) {
        m_winPinButton->setToolTip(on ? QStringLiteral("取消置顶") : QStringLiteral("置顶窗口"));
    }
    applyTitleBarIcons();
}

bool MainWindow::event(QEvent *event)
{
    if (event && event->type() == QEvent::WindowStateChange) {
        updateTitleBarButtons();
    }
    return QMainWindow::event(event);
}

bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        if (msg && msg->hwnd && result) {
            switch (msg->message) {
            case WM_NCCALCSIZE:
                if (msg->wParam == TRUE) {
                    // 去掉系统标题栏与边框：客户区铺满整个窗口，自绘标题栏接管。
                    *result = 0;
                    return true;
                }
                break;
            case WM_GETMINMAXINFO: {
                auto *info = reinterpret_cast<MINMAXINFO *>(msg->lParam);
                if (info) {
                    const UINT dpi = windowDpiFor(msg->hwnd);
                    const QSize minSize = minimumSize();
                    info->ptMinTrackSize.x = MulDiv(minSize.width(), static_cast<int>(dpi), 96);
                    info->ptMinTrackSize.y = MulDiv(minSize.height(), static_cast<int>(dpi), 96);
                    // 自定义边框窗口最大化时默认铺满整块屏幕，这里改回贴合工作区（不盖住任务栏）。
                    HMONITOR monitor = MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (monitor && GetMonitorInfo(monitor, &mi)) {
                        info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                        info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                        info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                        info->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                    }
                }
                *result = 0;
                return true;
            }
            case WM_NCHITTEST: {
                if (isFullScreen()) {
                    break;
                }
                const POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
                RECT wr{};
                if (!GetWindowRect(msg->hwnd, &wr)) {
                    break;
                }
                const int x = pt.x - wr.left;
                const int y = pt.y - wr.top;
                const int w = wr.right - wr.left;
                const int h = wr.bottom - wr.top;
                if (!IsZoomed(msg->hwnd) && !IsIconic(msg->hwnd)) {
                    const UINT dpi = windowDpiFor(msg->hwnd);
                    const int border = MulDiv(6, static_cast<int>(dpi), 96);
                    const bool left = x >= 0 && x < border;
                    const bool right = x <= w && x > w - border;
                    const bool top = y >= 0 && y < border;
                    const bool bottom = y <= h && y > h - border;
                    if (top && left) { *result = HTTOPLEFT; return true; }
                    if (top && right) { *result = HTTOPRIGHT; return true; }
                    if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
                    if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
                    if (left) { *result = HTLEFT; return true; }
                    if (right) { *result = HTRIGHT; return true; }
                    if (top) { *result = HTTOP; return true; }
                    if (bottom) { *result = HTBOTTOM; return true; }
                }
                // 标题栏空白/标题区域交给系统处理拖动、双击最大化与贴靠；按钮区域仍走客户区。
                if (m_titleBar && m_titleBar->isVisible()) {
                    const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
                    const QPoint offset = m_titleBar->mapTo(this, QPoint(0, 0));
                    const QRect barRect(wr.left + qRound(offset.x() * dpr),
                                        wr.top + qRound(offset.y() * dpr),
                                        qRound(m_titleBar->width() * dpr),
                                        qRound(m_titleBar->height() * dpr));
                    if (barRect.contains(QPoint(pt.x, pt.y))) {
                        const QPoint local(qRound((pt.x - barRect.left()) / dpr),
                                           qRound((pt.y - barRect.top()) / dpr));
                        bool onButton = false;
                        for (QWidget *child = m_titleBar->childAt(local); child && child != m_titleBar;
                             child = child->parentWidget()) {
                            if (qobject_cast<QAbstractButton *>(child)) {
                                onButton = true;
                                break;
                            }
                        }
                        if (!onButton) {
                            *result = HTCAPTION;
                            return true;
                        }
                    }
                }
                *result = HTCLIENT;
                return true;
            }
            case WM_NCACTIVATE:
                // 失焦时不让系统重画默认标题栏，保持自绘外观。
                if (msg->wParam == FALSE) {
                    *result = TRUE;
                    return true;
                }
                break;
            default:
                break;
            }
        }
    }
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::buildWebView()
{
    m_view = new JsspaceCefView(this);

    // 下载前询问保存位置，并按下载 id 维护进度条。
    m_view->setDownloadPathProvider([this](uint id, const QString &suggested) -> QString {
        const QString name = suggested.isEmpty() ? QStringLiteral("下载文件") : suggested;
        const QString defaultPath = QDir(downloadDirectory()).filePath(name);
        const QString path =
            QFileDialog::getSaveFileName(this, QStringLiteral("保存文件"), defaultPath);
        if (path.isEmpty()) {
            return QString();
        }
        auto *bar = new QProgressBar(this);
        bar->setObjectName(QStringLiteral("downloadBar"));
        bar->setFixedWidth(180);
        bar->setRange(0, 100);
        bar->setValue(0);
        bar->setFormat(QStringLiteral("%p%"));
        statusBar()->addPermanentWidget(bar);
        m_downloadBars.insert(id, bar);
        statusBar()->showMessage(
            QStringLiteral("正在下载：%1").arg(QFileInfo(path).fileName()));
        return path;
    });

    // 保存对话框不能在 CEF 下载回调里同步弹出，延后到下一轮事件循环。
    connect(m_view, &JsspaceCefView::downloadRequested, this,
            [this](const QString &url, const QString &name) {
                QTimer::singleShot(0, this, [this, url, name]() {
                    startResumableDownload(url, name);
                });
            });

    connect(m_view, &JsspaceCefView::loadProgress, this, [this](int progress) {
        if (!m_progress) {
            return;
        }
        m_progress->setValue(progress);
        m_progress->setVisible(progress > 0 && progress < 100);
    });

    // 文档就绪即注入开放接口，站点内联脚本在解析阶段就能看到 window.jsSpace；
    // loadFinished 后还会再注入一次兜底（脚本自带幂等保护）。
    connect(m_view, &JsspaceCefView::documentAvailable, this, [this]() {
        injectAppBridge(m_view);
    });
    connect(m_view, &JsspaceCefView::loadStarted, this, [this]() {
        m_pageReady = false;
        // 换页后网页音频会随页面销毁，同时收起原生播放条。
        m_musicDismissed = false;
        if (!m_videoMediaActive && m_mediaSession) {
            m_mediaSession->update(QString(), QString(), false, false, false);
        }
        if (m_musicBar) {
            m_musicBar->hide();
        }
        if (m_progress) {
            m_progress->setValue(0);
            m_progress->show();
        }
    });

    connect(m_view, &JsspaceCefView::loadFinished, this, [this](bool ok) {
        startupTrace(QStringLiteral("mw loadFinished ok=%1").arg(ok));
        if (m_progress) {
            m_progress->hide();
        }
        if (ok) {
            m_showingError = false;
            m_pageReady = true;
            m_view->runJavaScript(QString::fromUtf8(kHideChromeScript));
            injectNotificationBridge();
            startupTrace(QStringLiteral("mw injected notify"));
            injectAppBridge(m_view);
            startupTrace(QStringLiteral("mw injected app"));
            injectMusicBridge();
            startupTrace(QStringLiteral("mw injected music"));
            // 默认视频在 CEF 网页内播放；设置切到 MDK 时改由原生播放器接管。
            injectVideoBridge();
            startupTrace(QStringLiteral("mw injected video"));
            refreshShell();
            startupTrace(QStringLiteral("mw refreshed shell"));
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
            // 资源管理器右键触发的上传，等页面就绪后补执行。
            if (!m_pendingShellAction.isEmpty()) {
                const QString kind = m_pendingShellAction;
                const QString path = m_pendingShellPath;
                m_pendingShellAction.clear();
                m_pendingShellPath.clear();
                QTimer::singleShot(0, this, [this, kind, path]() { runShellAction(kind, path); });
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

    connect(m_view, &JsspaceCefView::urlChanged, this, [this](const QUrl &url) {
        updateTabHighlight(url);
        updateNavigationState();
    });

    connect(m_view, &JsspaceCefView::titleChanged, this, [this](const QString &title) {
        setWindowTitle(title.isEmpty() ? QStringLiteral("静水空间")
                                      : QStringLiteral("%1 - 静水空间").arg(title));
        updateWindowTitleLabel();
    });

    connect(m_view, &JsspaceCefView::historyChanged, this,
            [this]() { updateNavigationState(); });

    // 网页请求全屏（视频）与本地 F11/Esc 走同一套窗口切换逻辑。
    connect(m_view, &JsspaceCefView::fullScreenChanged, this,
            [this](bool on) { setFullScreenMode(on); });
    connect(m_view, &JsspaceCefView::toggleFullScreenRequested, this,
            [this]() { setFullScreenMode(!isFullScreen()); });
    connect(m_view, &JsspaceCefView::escapePressed, this, [this]() {
        if (isFullScreen()) {
            setFullScreenMode(false);
        }
    });

    connect(m_view, &JsspaceCefView::contextMenuRequested, this,
            &MainWindow::showViewContextMenu);
    connect(m_view, &JsspaceCefView::htmlFileDropped, this, &MainWindow::importHtmlFromPath);
    connect(m_view, &JsspaceCefView::downloadProgress, this, &MainWindow::onDownloadProgress);
    connect(m_view, &JsspaceCefView::downloadFinished, this, &MainWindow::onDownloadFinished);
}

void MainWindow::buildBottomBar()
{
    // 仅保留快捷键，不显示浏览器式按钮。
    m_backAction = new QAction(QStringLiteral("后退"), this);
    m_backAction->setShortcut(QKeySequence::Back);
    connect(m_backAction, &QAction::triggered, this, [this]() { m_view->back(); });
    addAction(m_backAction);

    m_forwardAction = new QAction(QStringLiteral("前进"), this);
    m_forwardAction->setShortcut(QKeySequence::Forward);
    connect(m_forwardAction, &QAction::triggered, this, [this]() { m_view->forward(); });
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

    m_musicStem = new QPushButton(QStringLiteral("分轨"), m_musicBar);
    m_musicStem->setObjectName(QStringLiteral("musicGhost"));
    m_musicStem->setFixedHeight(26);
    m_musicStem->setCursor(Qt::PointingHandCursor);
    m_musicStem->setToolTip(QStringLiteral("AI 分轨：把人声和伴奏分开试听"));
    m_musicStem->setEnabled(false);
    row->addWidget(m_musicStem);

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
    connect(m_musicStem, &QPushButton::clicked, this,
            &MainWindow::openStemForCurrentTrack);

    // 播放状态以网页音频为准，定时同步到原生控件。
    // 1 秒足够跟上播放状态，同时把 CEF 往返调用降到每秒一次。
    m_musicTimer = new QTimer(this);
    m_musicTimer->setInterval(1000);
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

    // 自绘标题栏：系统标题栏由 WM_NCCALCSIZE 隐藏，窗口按钮与拖动区域由它承担。
    // 必须作为主窗口的直接子控件（menuWidget）而不是放进 central：central 里嵌了
    // 原生 CEF 子窗口，整个 central 会被迫变成原生子窗口，标题栏区域上的
    // WM_NCHITTEST 会发给 central 的窗口过程，主窗口收不到，标题栏就无法拖动。
    buildTitleBar();
    setMenuWidget(m_titleBar);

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

    m_logoGlow = new QGraphicsDropShadowEffect(m_logoLabel);
    m_logoGlow->setBlurRadius(22);
    m_logoGlow->setColor(QColor(94, 234, 212, 130));
    m_logoGlow->setOffset(0, 4);
    m_logoLabel->setGraphicsEffect(m_logoGlow);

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

    // 独立小程序容器：复用 CEF，不连接主页面原生开放接口。
    auto *miniAppsButton = new QPushButton(QStringLiteral("◈  小程序 · 游戏"), m_sidebar);
    miniAppsButton->setObjectName(QStringLiteral("capsule"));
    miniAppsButton->setCursor(Qt::PointingHandCursor);
    miniAppsButton->setToolTip(QStringLiteral("发现即点即用的小程序和在线小游戏"));
    connect(miniAppsButton, &QPushButton::clicked, this, [this]() {
        // 单一中心窗口，重复点击只激活现有窗口，不重复运行游戏音频。
        if (m_miniAppCenter) {
            if (m_miniAppCenter->isMinimized()) {
                m_miniAppCenter->showNormal();
            }
            m_miniAppCenter->show();
            m_miniAppCenter->raise();
            m_miniAppCenter->activateWindow();
            return;
        }
        // 不传父窗口：独立顶层窗口，主窗口最小化/隐藏到托盘时不会被系统一起收起。
        auto *dialog = new MiniAppDialog(m_homeUrl);
        dialog->setWindowIcon(makeAppIcon());
        m_miniAppCenter = dialog;
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });
    side->addWidget(miniAppsButton);

    // 本地桌宠预览：不依赖网页，直接在本机看模型、导入 .lpk。
    auto *previewButton = new QPushButton(QStringLiteral("◈  桌宠预览"), m_sidebar);
    previewButton->setObjectName(QStringLiteral("capsule"));
    previewButton->setCursor(Qt::PointingHandCursor);
    previewButton->setToolTip(QStringLiteral("本地预览 Live2D 桌宠，可直接导入 .lpk"));
    connect(previewButton, &QPushButton::clicked, this, &MainWindow::openLive2DPreview);
    side->addWidget(previewButton);

    // 本地音乐：不依赖网页，直接播放本机歌曲并后台分轨。
    auto *localMusicButton = new QPushButton(QStringLiteral("♫  本地音乐"), m_sidebar);
    localMusicButton->setObjectName(QStringLiteral("capsule"));
    localMusicButton->setCursor(Qt::PointingHandCursor);
    localMusicButton->setToolTip(QStringLiteral("播放本机音乐，并在后台做 AI 分轨试听"));
    connect(localMusicButton, &QPushButton::clicked, this, &MainWindow::openLocalMusic);
    side->addWidget(localMusicButton);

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

    // 上次关机前没关掉的桌宠，启动后自动恢复（等界面稳定再建窗口）。
    QTimer::singleShot(2500, this, [this]() {
        if (m_petSpecsRestored) {
            return;
        }
        m_petSpecsRestored = true;
        restorePetSpecs();
    });

    // 原生侧栏、底部播放条与状态栏的配色由站点当前主题生成，默认先按经典深色绘制。
    applyClientTheme(m_theme, true);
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
    applyTitleBarTheme();
}

void MainWindow::applyTitleBarTheme()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) {
        return;
    }
    // 浅色主题用亮色标题栏，深色主题用暗色标题栏，底色跟随站点 --bg。
    BOOL dark = m_theme.light ? FALSE : TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    // Windows 11：标题栏底色、圆角与边框颜色跟随站点主题，失败时忽略。
    const COLORREF caption = RGB(m_theme.bg.red(), m_theme.bg.green(), m_theme.bg.blue());
    DwmSetWindowAttribute(hwnd, kDwmwaCaptionColor, &caption, sizeof(caption));
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    const COLORREF border = RGB(m_theme.border.red(), m_theme.border.green(), m_theme.border.blue());
    DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &border, sizeof(border));
#endif
}

namespace {

QString themeHex(const QColor &color)
{
    return color.name(QColor::HexRgb);
}

QString themeRgba(const QColor &color, double alpha)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(QString::number(alpha, 'f', 2));
}

QColor themeMix(const QColor &from, const QColor &to, double t)
{
    const double k = qBound(0.0, t, 1.0);
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * k,
                            from.greenF() + (to.greenF() - from.greenF()) * k,
                            from.blueF() + (to.blueF() - from.blueF()) * k);
}

// 动态主题关键帧：与 wwwroot/css/site.css 的 @keyframes theme-*-flow 保持一致。
struct FlowStop
{
    QColor accent;
    QColor accentDim;
    QColor blue;
    QColor bg;
    QColor surface;
};

struct FlowTheme
{
    QString key;
    bool light = false;
    int durationMs = 20000;
    FlowStop stops[4];
    QColor surface2;
    QColor surface3;
    QColor border;
    QColor text;
    QColor muted;
    QColor accentInk;
    QColor danger;
};

FlowStop flowStop(const char *accent, const char *accentDim, const char *blue,
                  const char *bg, const char *surface)
{
    return FlowStop{QColor(QString::fromLatin1(accent)), QColor(QString::fromLatin1(accentDim)),
                    QColor(QString::fromLatin1(blue)), QColor(QString::fromLatin1(bg)),
                    QColor(QString::fromLatin1(surface))};
}

const QList<FlowTheme> &flowThemes()
{
    static const QList<FlowTheme> list = []() {
        QList<FlowTheme> out;

        FlowTheme aurora;
        aurora.key = QStringLiteral("aurora-flow");
        aurora.durationMs = 18000;
        aurora.stops[0] = flowStop("#c4b5fd", "#a78bfa", "#7dd3fc", "#0b0a18", "#131126");
        aurora.stops[1] = flowStop("#7dd3fc", "#38bdf8", "#f0abfc", "#0a1224", "#111a2e");
        aurora.stops[2] = flowStop("#f0abfc", "#e879f9", "#c4b5fd", "#150b22", "#1b1130");
        aurora.stops[3] = aurora.stops[0];
        aurora.surface2 = QColor(QStringLiteral("#1a1730"));
        aurora.surface3 = QColor(QStringLiteral("#221e3d"));
        aurora.border = QColor(QStringLiteral("#2c2750"));
        aurora.text = QColor(QStringLiteral("#eceaff"));
        aurora.muted = QColor(QStringLiteral("#a3a0c4"));
        aurora.accentInk = QColor(QStringLiteral("#1b1235"));
        aurora.danger = QColor(QStringLiteral("#fb7185"));
        out.append(aurora);

        FlowTheme sunset;
        sunset.key = QStringLiteral("sunset-flow");
        sunset.durationMs = 20000;
        sunset.stops[0] = flowStop("#fb923c", "#f97316", "#fcd34d", "#140d0b", "#1d1411");
        sunset.stops[1] = flowStop("#fb7185", "#f43f5e", "#f0abfc", "#1a0c12", "#241219");
        sunset.stops[2] = flowStop("#fbbf24", "#f59e0b", "#fb923c", "#160f09", "#201610");
        sunset.stops[3] = sunset.stops[0];
        sunset.surface2 = QColor(QStringLiteral("#261a16"));
        sunset.surface3 = QColor(QStringLiteral("#31211b"));
        sunset.border = QColor(QStringLiteral("#3d2a22"));
        sunset.text = QColor(QStringLiteral("#f6ebe4"));
        sunset.muted = QColor(QStringLiteral("#bfa698"));
        sunset.accentInk = QColor(QStringLiteral("#2a1204"));
        sunset.danger = QColor(QStringLiteral("#f87171"));
        out.append(sunset);

        FlowTheme emerald;
        emerald.key = QStringLiteral("emerald-flow");
        emerald.durationMs = 20000;
        emerald.stops[0] = flowStop("#34d399", "#10b981", "#22d3ee", "#06120f", "#0b1a16");
        emerald.stops[1] = flowStop("#2dd4bf", "#14b8a6", "#a3e635", "#071512", "#0c1f1a");
        emerald.stops[2] = flowStop("#60a5fa", "#3b82f6", "#34d399", "#071018", "#0c1a26");
        emerald.stops[3] = emerald.stops[0];
        emerald.surface2 = QColor(QStringLiteral("#112520"));
        emerald.surface3 = QColor(QStringLiteral("#18332c"));
        emerald.border = QColor(QStringLiteral("#21463c"));
        emerald.text = QColor(QStringLiteral("#e8f7f1"));
        emerald.muted = QColor(QStringLiteral("#93b8aa"));
        emerald.accentInk = QColor(QStringLiteral("#04251a"));
        emerald.danger = QColor(QStringLiteral("#fb7185"));
        out.append(emerald);

        FlowTheme neon;
        neon.key = QStringLiteral("neon-wave");
        neon.durationMs = 20000;
        neon.stops[0] = flowStop("#f472b6", "#ec4899", "#818cf8", "#12061a", "#1a0c26");
        neon.stops[1] = flowStop("#818cf8", "#6366f1", "#22d3ee", "#0b0a22", "#111030");
        neon.stops[2] = flowStop("#22d3ee", "#06b6d4", "#f472b6", "#06141f", "#0b1e2c");
        neon.stops[3] = neon.stops[0];
        neon.surface2 = QColor(QStringLiteral("#231233"));
        neon.surface3 = QColor(QStringLiteral("#2e1a42"));
        neon.border = QColor(QStringLiteral("#3b2454"));
        neon.text = QColor(QStringLiteral("#f2ebff"));
        neon.muted = QColor(QStringLiteral("#b3a2cf"));
        neon.accentInk = QColor(QStringLiteral("#2b0a1d"));
        neon.danger = QColor(QStringLiteral("#fb7185"));
        out.append(neon);

        FlowTheme dawn;
        dawn.key = QStringLiteral("dawn-flow");
        dawn.light = true;
        dawn.durationMs = 22000;
        dawn.stops[0] = flowStop("#e11d48", "#be123c", "#7c3aed", "#faf3ea", "#fffdf9");
        dawn.stops[1] = flowStop("#c026d3", "#a21caf", "#2563eb", "#f7edf9", "#fffaff");
        dawn.stops[2] = flowStop("#0d9488", "#0f766e", "#6366f1", "#eef7f5", "#fbfffe");
        dawn.stops[3] = dawn.stops[0];
        dawn.surface2 = QColor(QStringLiteral("#f4ece0"));
        dawn.surface3 = QColor(QStringLiteral("#ecdfce"));
        dawn.border = QColor(QStringLiteral("#e0d2bd"));
        dawn.text = QColor(QStringLiteral("#2c2620"));
        dawn.muted = QColor(QStringLiteral("#75695b"));
        dawn.accentInk = QColor(QStringLiteral("#ffffff"));
        dawn.danger = QColor(QStringLiteral("#dc2626"));
        out.append(dawn);

        return out;
    }();
    return list;
}

} // namespace

ClientTheme MainWindow::animatedThemeFrame(const QString &key, qint64 elapsedMs) const
{
    for (const FlowTheme &def : flowThemes()) {
        if (def.key != key) {
            continue;
        }
        const double phase = std::fmod(static_cast<double>(elapsedMs) / def.durationMs, 1.0);
        int segment = 0;
        if (phase >= 0.66) {
            segment = 2;
        } else if (phase >= 0.33) {
            segment = 1;
        }
        const double t0 = segment * 0.33;
        const double u = qBound(0.0, (phase - t0) / 0.33, 1.0);
        // 与 CSS ease-in-out 近似的余弦缓动
        const double eased = 0.5 - 0.5 * std::cos(3.14159265358979323846 * u);
        const FlowStop &from = def.stops[segment];
        const FlowStop &to = def.stops[segment + 1];
        ClientTheme theme;
        theme.key = def.key;
        theme.light = def.light;
        theme.animated = true;
        theme.accent = themeMix(from.accent, to.accent, eased);
        theme.accentDim = themeMix(from.accentDim, to.accentDim, eased);
        theme.blue = themeMix(from.blue, to.blue, eased);
        theme.bg = themeMix(from.bg, to.bg, eased);
        theme.surface = themeMix(from.surface, to.surface, eased);
        theme.surface2 = def.surface2;
        theme.surface3 = def.surface3;
        theme.border = def.border;
        theme.text = def.text;
        theme.muted = def.muted;
        theme.accentInk = def.accentInk;
        theme.danger = def.danger;
        return theme;
    }
    return m_theme;
}

void MainWindow::tickThemeAnimation()
{
    if (m_themeAnimatedKey.isEmpty()) {
        return;
    }
    const qint64 elapsed = m_themeClock.isValid() ? m_themeClock.elapsed() : 0;
    applyClientTheme(animatedThemeFrame(m_themeAnimatedKey, elapsed));
}

QString MainWindow::clientThemeStyleSheet(const ClientTheme &t) const
{
    const QColor accentHover = themeMix(t.accent, QColor(255, 255, 255), 0.2);
    const QColor blueHover = themeMix(t.blue, QColor(255, 255, 255), 0.2);
    QString qss = QStringLiteral(
        "QMainWindow{background:@BG@}"
        "#sidebar{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 @SURFACE@,stop:1 @BG@);"
        "border-right:1px solid @BORDER@}"
        "#logo{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 @ACCENT@,stop:1 @BLUE@);"
        "color:@INK@;border-radius:12px;font-size:17px;font-weight:800}"
        "#brand{color:@TEXT@;font-size:14px;font-weight:700}"
        "#tagline{color:@MUTED@;font-size:10px;letter-spacing:2px}"
        "#divider{background:@BORDER@;border:none}"
        "#group{color:@MUTED@;font-size:10px;font-weight:700;letter-spacing:1px;"
        "padding:10px 8px 6px 8px}"
        "#avatar{background:@SURFACE2@;color:@ACCENT@;border:1px solid @ACCENT35@;"
        "border-radius:17px;font-size:13px;font-weight:700}"
        "#avatar:hover{background:@SURFACE3@;border-color:@ACCENT@}"
        "#capsule{text-align:left;padding:10px 14px;border:none;border-radius:19px;"
        "background:transparent;color:@MUTED@;font-size:13px}"
        "#capsule:hover{background:@TEXTHOVER@;color:@TEXT@}"
        "#capsule:checked{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);color:@INK@;font-weight:700}"
        "#capsule:checked:hover{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 @ACCENT_HOVER@,stop:1 @BLUE_HOVER@)}"
        "#moreToggle{text-align:left;padding:8px 12px;border:none;background:transparent;"
        "color:@MUTED@;font-size:11px;border-radius:12px}"
        "#moreToggle:hover{background:@TEXTHOVER@;color:@TEXT@}"
        "#moreToggle:checked{color:@ACCENT@}"
        "#moreBox{background:transparent}"
        "#logout{text-align:left;padding:8px 12px;margin-top:6px;border:1px solid @BORDER@;"
        "border-radius:12px;background:@TEXTFAINT@;color:@MUTED@;font-size:12px}"
        "#logout:hover{background:@DANGER12@;border-color:@DANGER40@;color:@DANGER@}"
        "#foot{color:@MUTED70@;font-size:10px;padding-top:10px}"
        "#topProgress{background:transparent;border:none}"
        "#topProgress::chunk{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);border-radius:2px}"
        "#musicBar{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        "stop:0 @SURFACE2@,stop:1 @SURFACE@);border-top:1px solid @BORDER@}"
        "#musicMark{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);color:@INK@;border-radius:10px;"
        "font-size:16px;font-weight:700}"
        "#musicTitle{color:@TEXT@;font-size:13px;font-weight:600}"
        "#musicArtist{color:@MUTED@;font-size:11px}"
        "#musicTime{color:@MUTED@;font-size:11px}"
        "#musicPlay{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);color:@INK@;border:none;border-radius:18px;"
        "font-size:14px;font-weight:700}"
        "#musicPlay:hover{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 @ACCENT_HOVER@,stop:1 @BLUE_HOVER@)}"
        "#musicGhost{background:transparent;border:none;color:@MUTED@;font-size:13px;"
        "border-radius:15px}"
        "#musicGhost:hover{background:@TEXT10@;color:@TEXT@}"
        "#musicSeek::groove:horizontal{height:4px;background:@MUTED24@;"
        "border-radius:2px}"
        "#musicSeek::sub-page:horizontal{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 @ACCENT_DIM@,stop:1 @BLUE@);border-radius:2px}"
        "#musicSeek::add-page:horizontal{background:transparent}"
        "#musicSeek::handle:horizontal{width:12px;height:12px;margin:-4px 0;"
        "border-radius:6px;background:@ACCENT@}"
        "#musicVolume::groove:horizontal{height:4px;background:@MUTED24@;"
        "border-radius:2px}"
        "#musicVolume::sub-page:horizontal{background:@ACCENT@;border-radius:2px}"
        "#musicVolume::add-page:horizontal{background:transparent}"
        "#musicVolume::handle:horizontal{width:10px;height:10px;margin:-3px 0;"
        "border-radius:5px;background:@MUTED@}"
        "QScrollBar:vertical{background:transparent;width:6px;margin:2px 0}"
        "QScrollBar::handle:vertical{background:@MUTED30@;"
        "border-radius:3px;min-height:32px}"
        "QScrollBar::handle:vertical:hover{background:@MUTED50@}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0}"
        "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent}"
        "QStatusBar{background:@SURFACE@;color:@MUTED@;"
        "border-top:1px solid @BORDER@}"
        "#mainTitleBar{background:@SURFACE@;border-bottom:1px solid @BORDER@}"
        "#mainTitleMark{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);color:@INK@;border-radius:6px;"
        "font-size:11px;font-weight:800}"
        "#mainTitleText{color:@TEXT@;font-size:12px;font-weight:600}"
        "#winPin,#winMin,#winMax,#winClose{background:transparent;border:none;"
        "border-radius:7px;padding:0}"
        "#winPin:hover,#winMin:hover,#winMax:hover{background:@TEXTHOVER@}"
        "#winPin:pressed,#winMin:pressed,#winMax:pressed{background:@TEXT10@}"
        "#winPin:checked{background:@ACCENT20@}"
        "#winClose:hover{background:@DANGER20@}"
        "#winClose:pressed{background:@DANGER35@}");

    qss.replace(QStringLiteral("@SURFACE2@"), themeHex(t.surface2));
    qss.replace(QStringLiteral("@SURFACE3@"), themeHex(t.surface3));
    qss.replace(QStringLiteral("@SURFACE@"), themeHex(t.surface));
    qss.replace(QStringLiteral("@BORDER@"), themeHex(t.border));
    qss.replace(QStringLiteral("@ACCENT_HOVER@"), themeHex(accentHover));
    qss.replace(QStringLiteral("@BLUE_HOVER@"), themeHex(blueHover));
    qss.replace(QStringLiteral("@ACCENT_DIM@"), themeHex(t.accentDim));
    qss.replace(QStringLiteral("@ACCENT35@"), themeRgba(t.accent, 0.35));
    qss.replace(QStringLiteral("@ACCENT20@"), themeRgba(t.accent, 0.20));
    qss.replace(QStringLiteral("@ACCENT@"), themeHex(t.accent));
    qss.replace(QStringLiteral("@BLUE@"), themeHex(t.blue));
    qss.replace(QStringLiteral("@INK@"), themeHex(t.accentInk));
    qss.replace(QStringLiteral("@TEXT10@"), themeRgba(t.text, 0.10));
    qss.replace(QStringLiteral("@TEXTHOVER@"), themeRgba(t.text, 0.08));
    qss.replace(QStringLiteral("@TEXTFAINT@"), themeRgba(t.text, 0.05));
    qss.replace(QStringLiteral("@TEXT@"), themeHex(t.text));
    qss.replace(QStringLiteral("@MUTED70@"), themeRgba(t.muted, 0.72));
    qss.replace(QStringLiteral("@MUTED50@"), themeRgba(t.muted, 0.50));
    qss.replace(QStringLiteral("@MUTED30@"), themeRgba(t.muted, 0.30));
    qss.replace(QStringLiteral("@MUTED24@"), themeRgba(t.muted, 0.24));
    qss.replace(QStringLiteral("@MUTED@"), themeHex(t.muted));
    qss.replace(QStringLiteral("@DANGER40@"), themeRgba(t.danger, 0.40));
    qss.replace(QStringLiteral("@DANGER35@"), themeRgba(t.danger, 0.35));
    qss.replace(QStringLiteral("@DANGER20@"), themeRgba(t.danger, 0.20));
    qss.replace(QStringLiteral("@DANGER12@"), themeRgba(t.danger, 0.12));
    qss.replace(QStringLiteral("@DANGER@"), themeHex(t.danger));
    qss.replace(QStringLiteral("@BG@"), themeHex(t.bg));
    return qss;
}

void MainWindow::updateTrayMenuTheme()
{
    if (!m_trayMenu) {
        return;
    }
    const ClientTheme &t = m_theme;
    QString qss = QStringLiteral(
        "QMenu#trayMenu{background:@SURFACE2@;border:1px solid @BORDER@;"
        "border-radius:12px;padding:8px}"
        "QMenu#trayMenu::item{padding:8px 28px 8px 16px;margin:2px 6px;border-radius:8px;"
        "color:@TEXT@;font-size:13px}"
        "QMenu#trayMenu::item:selected{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
        "stop:0 @ACCENT@,stop:1 @BLUE@);color:@INK@;font-weight:600}"
        "QMenu#trayMenu::item:disabled{color:@MUTED@;background:transparent}"
        "QMenu#trayMenu::separator{height:1px;background:@BORDER@;margin:6px 12px}"
        "QMenu#trayMenu::indicator{width:14px;height:14px;border-radius:4px;"
        "border:1px solid @MUTED50@;background:transparent;margin-left:4px}"
        "QMenu#trayMenu::indicator:checked{background:@ACCENT@;border-color:@ACCENT@}"
        "QLabel#trayBrand{color:@ACCENT@;font-size:12px;font-weight:700;letter-spacing:1px;"
        "padding:6px 14px 4px 14px}");
    qss.replace(QStringLiteral("@SURFACE2@"), themeHex(t.surface2));
    qss.replace(QStringLiteral("@BORDER@"), themeHex(t.border));
    qss.replace(QStringLiteral("@ACCENT@"), themeHex(t.accent));
    qss.replace(QStringLiteral("@BLUE@"), themeHex(t.blue));
    qss.replace(QStringLiteral("@INK@"), themeHex(t.accentInk));
    qss.replace(QStringLiteral("@TEXT@"), themeHex(t.text));
    qss.replace(QStringLiteral("@MUTED50@"), themeRgba(t.muted, 0.45));
    qss.replace(QStringLiteral("@MUTED@"), themeHex(t.muted));
    m_trayMenu->setStyleSheet(qss);
    // 代理子菜单与托盘菜单保持一致（选择器改成通用 QMenu）。
    const QString subMenuQss =
        qss.replace(QStringLiteral("QMenu#trayMenu"), QStringLiteral("QMenu"));
    if (m_proxyMenu) {
        m_proxyMenu->setStyleSheet(subMenuQss);
    }
    if (m_proxyNodesMenu) {
        m_proxyNodesMenu->setStyleSheet(subMenuQss);
    }
}

void MainWindow::applyClientTheme(const ClientTheme &theme, bool force)
{
    const bool same = theme.key == m_theme.key && theme.light == m_theme.light
        && theme.animated == m_theme.animated && theme.bg == m_theme.bg
        && theme.surface == m_theme.surface && theme.surface2 == m_theme.surface2
        && theme.surface3 == m_theme.surface3 && theme.border == m_theme.border
        && theme.text == m_theme.text && theme.muted == m_theme.muted
        && theme.accent == m_theme.accent && theme.accentDim == m_theme.accentDim
        && theme.accentInk == m_theme.accentInk && theme.blue == m_theme.blue
        && theme.danger == m_theme.danger;
    if (!force && same) {
        return;
    }
    const bool toneChanged = force || theme.light != m_theme.light || theme.bg != m_theme.bg;
    m_theme = theme;
    setStyleSheet(clientThemeStyleSheet(theme));
    // 动态主题逐帧刷新时限制标题栏图标的重新着色频率。
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!theme.animated || now - m_titleIconStamp > 500) {
        m_titleIconStamp = now;
        updateTitleBarButtons();
    }
    if (m_logoGlow) {
        m_logoGlow->setColor(
            QColor(theme.accent.red(), theme.accent.green(), theme.accent.blue(), 130));
    }
    // 动态主题逐帧刷新时托盘菜单通常是隐藏的，等展开前再按当前配色重刷一次。
    if (!theme.animated || (m_trayMenu && m_trayMenu->isVisible())) {
        updateTrayMenuTheme();
    }
    if (toneChanged) {
        applyTitleBarTheme();
    }
    // 原生对话框（设置、代理、小应用中心、本地音乐、视频播放器等）一起跟随当前主题。
    UiThemeColors ui;
    ui.light = theme.light;
    ui.animated = theme.animated;
    ui.bg = theme.bg;
    ui.surface = theme.surface;
    ui.surface2 = theme.surface2;
    ui.surface3 = theme.surface3;
    ui.border = theme.border;
    ui.text = theme.text;
    ui.muted = theme.muted;
    ui.accent = theme.accent;
    ui.accentDim = theme.accentDim;
    ui.accentInk = theme.accentInk;
    ui.blue = theme.blue;
    ui.danger = theme.danger;
    setUiTheme(ui);
}

void MainWindow::applyShellTheme(const QJsonObject &theme)
{
    const QString key = theme.value(QStringLiteral("key")).toString().trimmed().toLower();
    const QJsonObject colors = theme.value(QStringLiteral("colors")).toObject();
    if (key.isEmpty() && colors.isEmpty()) {
        return;
    }

    // 只在预设 key 真正变化时重载网页：动态主题的 CSS 变量每帧都在变化，
    // 按色值比较会反复触发重载，导致客户端不停刷新。
    if (!key.isEmpty()) {
        if (!m_siteThemeKey.isEmpty() && key != m_siteThemeKey) {
            m_siteThemeKey = key;
            QTimer::singleShot(0, this, [this]() {
                if (m_view && !m_showingError) {
                    m_view->reload();
                }
            });
        } else {
            m_siteThemeKey = key;
        }
    }

    if (theme.value(QStringLiteral("animated")).toBool(false)) {
        const bool keyChanged =
            m_themeAnimatedKey != key || !m_themeTimer || !m_themeTimer->isActive();
        m_themeAnimatedKey = key;
        if (!m_themeTimer) {
            m_themeTimer = new QTimer(this);
            m_themeTimer->setInterval(120);
            connect(m_themeTimer, &QTimer::timeout, this, &MainWindow::tickThemeAnimation);
        }
        // 只在切换到新的动态主题时重置动画时钟，避免定时探测打断正在播放的渐变。
        if (keyChanged || !m_themeClock.isValid()) {
            m_themeClock.restart();
        }
        m_themeTimer->start();
        tickThemeAnimation();
        return;
    }

    if (m_themeTimer) {
        m_themeTimer->stop();
    }
    m_themeAnimatedKey.clear();

    ClientTheme next;
    next.key = key.isEmpty() ? QStringLiteral("classic") : key;
    next.light = theme.value(QStringLiteral("light")).toBool(false);
    next.animated = false;
    auto pick = [&colors](const char *name, const QColor &fallback) {
        const QString value = colors.value(QString::fromLatin1(name)).toString().trimmed();
        if (value.startsWith(QLatin1Char('#'))) {
            const QColor parsed(value);
            if (parsed.isValid()) {
                return parsed;
            }
        }
        return fallback;
    };
    next.bg = pick("bg", next.bg);
    next.surface = pick("surface", next.surface);
    next.surface2 = pick("surface2", next.surface2);
    next.surface3 = pick("surface3", next.surface3);
    next.border = pick("border", next.border);
    next.text = pick("text", next.text);
    next.muted = pick("muted", next.muted);
    next.accent = pick("accent", next.accent);
    next.accentDim = pick("accentDim", next.accentDim);
    next.accentInk = pick("accentInk", next.accentInk);
    next.blue = pick("blue", next.blue);
    next.danger = pick("danger", next.danger);
    applyClientTheme(next);
}

void MainWindow::pollSiteTheme()
{
    if (!m_network || m_homeUrl.isEmpty()) {
        return;
    }
    QUrl url = m_homeUrl;
    url.setPath(QStringLiteral("/api/site/theme"));
    url.setQuery(QString());
    url.setFragment(QString());
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject()) {
            return;
        }
        const QJsonObject obj = doc.object();
        if (!obj.value(QStringLiteral("ok")).toBool(false)) {
            return;
        }
        applyShellTheme(obj);
    });
}

void MainWindow::refreshShell()
{
    if (!m_view) {
        return;
    }
    m_view->runJavaScript(QString::fromUtf8(kProbeScript),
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

    // 站点外观预设跟随页面：侧栏、底部播放条、状态栏与标题栏一起换肤。
    const QJsonObject theme = data.value(QStringLiteral("theme")).toObject();
    if (!theme.isEmpty()) {
        applyShellTheme(theme);
    }

    const QJsonArray nav = data.value(QStringLiteral("nav")).toArray();
    const QJsonArray more = data.value(QStringLiteral("more")).toArray();

    // 导航结构在站内基本不变：同一套链接时只刷新高亮，
    // 避免每次页面加载都销毁并重建整排侧栏按钮。
    const QString signature =
        QString::fromUtf8(QJsonDocument(nav).toJson(QJsonDocument::Compact))
        + QLatin1Char('|')
        + QString::fromUtf8(QJsonDocument(more).toJson(QJsonDocument::Compact));
    if (signature == m_shellSignature) {
        updateTabHighlight(m_view ? m_view->url() : QUrl());
        return;
    }
    m_shellSignature = signature;
    rebuildCapsules(nav, more);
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
    if (!m_view) {
        return;
    }
    // 站点的退出是带防伪令牌的 POST 表单：直接提交页面里的原表单，
    // 避免自己拼请求时缺少 __RequestVerificationToken。
    m_view->runJavaScript(QStringLiteral(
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

    // 网页通过 cefQuery 发来的通知、视频与开放接口请求。
    connect(m_view, &JsspaceCefView::bridgeMessage, this,
            [this](const QString &kind, const QJsonObject &data) {
                handleBridgeMessage(m_view, kind, data);
            });
}

void MainWindow::buildTrayMenu()
{
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("trayMenu"));
    m_trayMenu = menu;
    // 与主界面同主题色系，悬停用品牌主色到辅色的渐变；展开前按当前主题重刷一次。
    updateTrayMenuTheme();
    connect(menu, &QMenu::aboutToShow, this, [this]() { updateTrayMenuTheme(); });

    auto *header = new QWidgetAction(menu);
    auto *brand = new QLabel(QStringLiteral("静水空间 · JSSpace"), menu);
    brand->setObjectName(QStringLiteral("trayBrand"));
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
    connect(m_trayBackAction, &QAction::triggered, this, [this]() { m_view->back(); });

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
    QAction *uploadMusicAction = toolsMenu->addAction(QStringLiteral("上传音乐资源…"));
    connect(uploadMusicAction, &QAction::triggered, this,
            [this]() { uploadMediaFile(QStringLiteral("music")); });
    toolsMenu->addSeparator();
    QAction *stemLocalAction = toolsMenu->addAction(QStringLiteral("AI 音频分轨…"));
    connect(stemLocalAction, &QAction::triggered, this, &MainWindow::openStemForLocalFile);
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

    QAction *settingsAction = menu->addAction(QStringLiteral("设置…"));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettings);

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
            m_trayBackAction->setEnabled(m_view->canGoBack());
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

void MainWindow::showViewContextMenu(const QPoint &globalPos, bool editable)
{
    QMenu menu(this);
    auto addAction = [&menu](const QString &text, bool enabled, auto slot) {
        QAction *action = menu.addAction(text);
        action->setEnabled(enabled);
        connect(action, &QAction::triggered, &menu, slot);
        return action;
    };

    addAction(QStringLiteral("后退"), m_view->canGoBack(), [this]() { m_view->back(); });
    addAction(QStringLiteral("前进"), m_view->canGoForward(), [this]() { m_view->forward(); });
    addAction(QStringLiteral("刷新"), true, [this]() { m_view->reload(); });
    menu.addSeparator();

    if (editable) {
        addAction(QStringLiteral("撤销"), true, [this]() { m_view->undo(); });
        addAction(QStringLiteral("剪切"), true, [this]() { m_view->cutSelection(); });
        addAction(QStringLiteral("复制"), true, [this]() { m_view->copySelection(); });
        addAction(QStringLiteral("粘贴"), true, [this]() { m_view->paste(); });
    } else {
        addAction(QStringLiteral("复制"), true, [this]() { m_view->copySelection(); });
    }
    addAction(QStringLiteral("全选"), true, [this]() { m_view->selectAll(); });
    menu.addSeparator();

    addAction(QStringLiteral("上传图片到图片资源…"), true,
              [this]() { uploadMediaFile(QStringLiteral("image")); });
    addAction(QStringLiteral("上传视频到视频资源…"), true,
              [this]() { uploadMediaFile(QStringLiteral("video")); });
    addAction(QStringLiteral("上传音乐到音乐资源…"), true,
              [this]() { uploadMediaFile(QStringLiteral("music")); });
    addAction(QStringLiteral("导入网页文件到「我的网页」…"), true,
              [this]() { importHtmlFile(); });
    menu.addSeparator();
    addAction(QStringLiteral("图片压缩…"), true, [this]() {
        ImageCompressDialog dialog(this);
        dialog.exec();
    });
    addAction(QStringLiteral("编码转换…"), true, [this]() {
        EncodingToolDialog dialog(this);
        dialog.exec();
    });

    menu.exec(globalPos);
}

void MainWindow::uploadMediaFile(const QString &kind)
{
    const bool video = kind == QStringLiteral("video");
    QString title;
    QString filter;
    if (video) {
        title = QStringLiteral("选择要上传的视频");
        filter = QStringLiteral("视频文件 (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.flv)");
    } else if (kind == QStringLiteral("music")) {
        title = QStringLiteral("选择要上传的音乐");
        filter = QStringLiteral(
            "音频文件 (*.mp3 *.flac *.wav *.m4a *.aac *.ogg *.opus *.wma *.ape)");
    } else {
        title = QStringLiteral("选择要上传的图片");
        filter = QStringLiteral("图片文件 (*.jpg *.jpeg *.png *.gif *.webp *.bmp *.avif)");
    }
    const QString path =
        QFileDialog::getOpenFileName(this, title, QString(), filter);
    if (path.isEmpty()) {
        return;
    }
    startMediaUpload(path, kind);
}

void MainWindow::startMediaUpload(const QString &path, const QString &kind)
{
    if (!m_network || !m_view) {
        return;
    }
    const QString mediaKind =
        kind.isEmpty() ? QStringLiteral("image") : kind.toLower();
    const bool video = mediaKind == QStringLiteral("video");
    const QUrl base = m_view->url().isEmpty() ? m_homeUrl : m_view->url();
    const QUrl endpoint = base.resolved(QUrl(QStringLiteral("/api/media/upload")));
    const QString fileName = QFileInfo(path).fileName();

    statusBar()->showMessage(QStringLiteral("正在读取登录状态…"));
    m_view->runJavaScript(
        QStringLiteral("(function(){var m=document.querySelector('meta[name=\"csrf-token\"]');"
                       "return m?m.content:'';})()"),
        [this, path, mediaKind, endpoint, fileName](const QVariant &token) {
            // 该回调由 CEF 的 window.cefQuery 触发。弹窗与发请求都放到下一轮
            // Qt 事件循环里，避免在 CEF 回调中开嵌套事件循环导致崩溃。
            QTimer::singleShot(0, this, [this, path, mediaKind, endpoint, fileName, token]() {
                const QString csrf = token.toString();
                if (csrf.isEmpty()) {
                    statusBar()->clearMessage();
                    QMessageBox::warning(
                        this, QStringLiteral("上传失败"),
                        QStringLiteral("没有找到登录凭证，请先在客户端中登录网站再上传。"));
                    return;
                }
                QPointer<MainWindow> guard(this);
                m_view->requestCookieHeader(
                    endpoint,
                    [guard, path, mediaKind, endpoint, fileName, csrf](
                        const QString &cookie) {
                        if (!guard) {
                            return;
                        }
                        guard->sendMediaUpload(path, mediaKind, endpoint, fileName, csrf,
                                               cookie);
                    });
            });
        });
}

void MainWindow::sendMediaUpload(const QString &path, const QString &kind,
                                 const QUrl &endpoint, const QString &fileName,
                                 const QString &csrf, const QString &cookieHeader)
{
    const bool video = kind == QStringLiteral("video");
    const bool music = kind == QStringLiteral("music");
    const QString label = video ? QStringLiteral("视频")
                                : (music ? QStringLiteral("音乐") : QStringLiteral("图片"));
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
    request.setRawHeader("Cookie", cookieHeader.toUtf8());
    request.setRawHeader("X-Requested-With", "XMLHttpRequest");

    QNetworkReply *reply = m_network->post(request, multi);
    multi->setParent(reply);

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
    if (!m_pendingImportActive || !m_view) {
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
    m_view->runJavaScript(script, [this](const QVariant &result) {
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
    if (!m_view) {
        return;
    }
    // 用 CefMessageRouter 暴露通知与视频桥接，替代原来的 QWebChannel。
    const QString bridge = QStringLiteral(R"(
(function () {
  if (window.__jsspaceBridge) return;
  window.__jsspaceBridge = true;
  function send(kind, data) {
    try {
      if (typeof window.cefQuery !== 'function') return false;
      window.cefQuery({ request: JSON.stringify({ __jsspace: kind, data: data || {} }) });
      return true;
    } catch (e) { return false; }
  }
  window.jsSpaceNotify = function (o) { return send('notify', o); };
  window.jsSpaceVideo = function (o) { return send('video', o); };
  try {
    function BridgeNotification(title, options) {
      options = options || {};
      send('notify', {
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
})();
)");

    m_view->runJavaScript(bridge);
}

void MainWindow::injectMusicBridge()
{
    if (!m_view) {
        return;
    }
    m_view->runJavaScript(QString::fromUtf8(kMusicBridgeScript));
}

void MainWindow::injectVideoBridge()
{
    if (!m_view) {
        return;
    }
    // 默认在 CEF 网页内播放；设置切到 MDK 时才把视频接管到原生播放器。
    // 构建未包含 mdk-sdk 时（JSSPACE_HAS_MDK 未定义）实际后端是 Qt
    // Multimedia 的 WMF，不支持 HLS m3u8，此时一律按网页内播放处理。
#ifdef JSSPACE_HAS_MDK
    const bool native =
        QSettings().value(QStringLiteral("video/engine"), QStringLiteral("cef"))
            .toString()
        == QStringLiteral("mdk");
#else
    const bool native = false;
#endif
    const QString flag = native ? QStringLiteral("true") : QStringLiteral("false");
    m_view->runJavaScript(
        QStringLiteral("window.__jsspaceNativeVideo=%1;").arg(flag));
    m_view->runJavaScript(QString::fromUtf8(kVideoBridgeScript));
    // 脚本此前已注入过时不会重复执行，再用 setter 同步一次开关。
    m_view->runJavaScript(QStringLiteral(
        "window.__jsspaceSetNativeVideo&&window.__jsspaceSetNativeVideo(%1);")
                               .arg(flag));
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
            if (m_view) {
                m_view->runJavaScript(QStringLiteral(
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
                    if (!active && m_view) {
                        // 播放窗口关闭后允许再次点击同一视频重新打开。
                        m_view->runJavaScript(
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
    if (!m_view) {
        return;
    }
    m_view->runJavaScript(
        QStringLiteral("window.__jsspaceMusic && window.__jsspaceMusic.%1;").arg(call));
}

void MainWindow::pollMusicState()
{
    // 页面加载/切换期间不做状态轮询，避免与首屏渲染争抢 CEF 消息通道。
    if (!m_view || !m_musicBar || !m_pageReady) {
        return;
    }
    m_view->runJavaScript(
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
        m_musicTrackUrl.clear();
        m_musicTrackTitle.clear();
        if (m_musicStem) {
            m_musicStem->setEnabled(false);
        }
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
        m_musicTrackUrl.clear();
        m_musicTrackTitle.clear();
        if (m_musicStem) {
            m_musicStem->setEnabled(false);
        }
        return;
    }

    m_musicTrackTitle = title;
    m_musicTrackUrl = state.value(QStringLiteral("url")).toString();
    m_musicPlaying = playing;
    if (m_musicStem) {
        m_musicStem->setEnabled(!m_musicTrackUrl.isEmpty());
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

void MainWindow::openStemForCurrentTrack()
{
    // 分轨优先使用原始音频文件，音质比流式转码版本更好。
    QUrl url(m_musicTrackUrl);
    if (m_musicTrackUrl.isEmpty() || !url.isValid()) {
        return;
    }
    QString path = url.path();
    if (path.endsWith(QStringLiteral("/stream"))) {
        path.chop(7);
        url.setPath(path);
        url.setQuery(QString());
    }
    // 分轨计算期间保留网页音乐，等双轨试听真正开始播放时再暂停。
    auto *dialog = new StemDialog(m_musicTrackTitle, url, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &StemDialog::playbackStarted, this, [this]() {
        if (m_musicPlaying) {
            runMusic(QStringLiteral("toggle()"));
            m_musicPlaying = false;
        }
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::openStemForLocalFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择需要分轨的音频"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        QStringLiteral("音频文件 (*.mp3 *.wav *.flac *.m4a *.aac *.ogg *.opus);;所有文件 (*.*)"));
    if (path.isEmpty()) {
        return;
    }
    auto *dialog = new StemDialog(QFileInfo(path).completeBaseName(), path, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &StemDialog::playbackStarted, this, [this]() {
        if (m_musicPlaying) {
            runMusic(QStringLiteral("toggle()"));
            m_musicPlaying = false;
        }
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::openLocalMusic()
{
    auto *dialog = new LocalMusicDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &LocalMusicDialog::playbackStarted, this, [this]() {
        if (m_musicPlaying) {
            runMusic(QStringLiteral("toggle()"));
            m_musicPlaying = false;
        }
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::navigateTo(const QUrl &url)
{
    m_showingError = false;
    m_view->load(url);
}

void MainWindow::updateNavigationState()
{
    if (!m_backAction || !m_forwardAction) {
        return;
    }
    m_backAction->setEnabled(m_view->canGoBack());
    m_forwardAction->setEnabled(m_view->canGoForward());
}

void MainWindow::onDownloadProgress(uint id, qint64 received, qint64 total)
{
    auto *progress = m_downloadBars.value(id);
    if (!progress) {
        return;
    }
    if (total > 0) {
        progress->setRange(0, 100);
        progress->setValue(static_cast<int>(received * 100 / total));
    } else {
        progress->setRange(0, 0);
    }
}

void MainWindow::onDownloadFinished(uint id, const QString &path, bool ok,
                                    const QString &reason)
{
    if (auto *progress = m_downloadBars.take(id)) {
        statusBar()->removeWidget(progress);
        progress->deleteLater();
    }

    if (!ok) {
        QString text = reason.isEmpty() ? QStringLiteral("网络中断或文件写入失败") : reason;
        statusBar()->showMessage(
            QStringLiteral("下载失败：%1（%2）").arg(QFileInfo(path).fileName(), text), 12000);
        return;
    }

    statusBar()->showMessage(QStringLiteral("下载完成：%1").arg(path), 10000);
    auto *box = new QMessageBox(
        QMessageBox::Information, QStringLiteral("下载完成"),
        QStringLiteral("文件已保存到：\n%1").arg(path),
        QMessageBox::NoButton, this);
    auto *openFile = box->addButton(QStringLiteral("打开文件"), QMessageBox::AcceptRole);
    auto *openDir = box->addButton(QStringLiteral("打开文件夹"), QMessageBox::ActionRole);
    box->addButton(QStringLiteral("关闭"), QMessageBox::RejectRole);
    box->setAttribute(Qt::WA_DeleteOnClose);
    connect(box, &QMessageBox::finished, this, [box, openFile, openDir, path](int) {
        if (box->clickedButton() == openFile) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        } else if (box->clickedButton() == openDir) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
        }
    });
    box->show();
}

void MainWindow::startResumableDownload(const QString &url, const QString &suggestedName)
{
    const QString name = suggestedName.isEmpty() ? QStringLiteral("下载文件") : suggestedName;
    const QString defaultPath = QDir(downloadDirectory()).filePath(name);
    const QString path =
        QFileDialog::getSaveFileName(this, QStringLiteral("保存文件"), defaultPath);
    if (path.isEmpty()) {
        return;
    }
    const uint id = m_nextDownloadId++;
    auto *bar = new QProgressBar(this);
    bar->setObjectName(QStringLiteral("downloadBar"));
    bar->setFixedWidth(180);
    bar->setRange(0, 100);
    bar->setValue(0);
    bar->setFormat(QStringLiteral("%p%"));
    statusBar()->addPermanentWidget(bar);
    m_downloadBars.insert(id, bar);
    statusBar()->showMessage(
        QStringLiteral("正在下载：%1").arg(QFileInfo(path).fileName()));

    // 下载接口需要登录态，先取网页 Cookie 再开始分块下载。
    m_view->requestCookieHeader(QUrl(url), [this, url, path, id](const QString &cookie) {
        auto *task = new ResumableDownload(this);
        connect(task, &ResumableDownload::progress, this,
                [this, id](qint64 received, qint64 total) {
                    onDownloadProgress(id, received, total);
                });
        connect(task, &ResumableDownload::finished, this,
                [this, id](const QString &file) {
                    onDownloadFinished(id, file, true, QString());
                });
        connect(task, &ResumableDownload::failed, this,
                [this, id, path](const QString &reason) {
                    onDownloadFinished(id, path, false, reason);
                });
        connect(task, &ResumableDownload::finished, task, &QObject::deleteLater);
        connect(task, &ResumableDownload::failed, task, &QObject::deleteLater);
        task->start(QUrl(url), path, cookie);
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
    m_view->loadHtml(html, QUrl(QStringLiteral("about:blank")));
}

void MainWindow::savePageSnapshot(const QUrl &url)
{
    if (!url.isValid()
        || (url.scheme() != QStringLiteral("https")
            && url.scheme() != QStringLiteral("http"))) {
        return;
    }
    // 脚本求值是异步回调，捕获当时的地址，避免页面跳转后存错位置。
    const QUrl target = url;
    // 序列化整个 DOM 并回传文本开销不小，推迟到首屏渲染完成后再做；
    // 同一地址短时间内的重复加载（刷新、前进后退）也跳过，减少 IPC 与写盘。
    QTimer::singleShot(1200, this, [this, target]() {
        if (!m_view) {
            return;
        }
        const QString key = snapshotKey(target);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (key == m_lastSnapshotKey && now - m_lastSnapshotMs < 15000) {
            return;
        }
        // 页面已经跳走时不再保存，避免把新页面的内容写到旧地址名下。
        if (m_view->url().path() != target.path()) {
            return;
        }
        m_lastSnapshotKey = key;
        m_lastSnapshotMs = now;
        m_view->runJavaScript(QStringLiteral("document.documentElement.outerHTML"),
                              [target](const QVariant &value) {
            const QString html = value.toString();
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
    m_view->loadHtml(html, url);
    statusBar()->showMessage(QStringLiteral("当前离线，已还原上次缓存的页面"), 8000);
    return true;
}

void MainWindow::setFullScreenMode(bool on)
{
    if (m_view) {
        m_view->setAppFullScreen(on);
    }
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
        if (m_titleBar) {
            m_titleBar->hide();
        }
        statusBar()->hide();
        showFullScreen();
    } else {
        if (m_sidebar) {
            m_sidebar->show();
        }
        if (m_titleBar) {
            m_titleBar->show();
        }
        statusBar()->show();
        showNormal();
        if (m_windowedGeometry.isValid()) {
            setGeometry(m_windowedGeometry);
        }
    }
    updateTitleBarButtons();
}

void MainWindow::handleBridgeMessage(JsspaceCefView *source, const QString &kind,
                                     const QJsonObject &data)
{
    // 直接顶层打开小程序资源也不接收通知、视频或业务桥接消息。
    if (source == m_view && !isTrustedPage(source->url())) {
        return;
    }
    if (kind == QLatin1String("notify")) {
        if (source == m_view && m_notifier
            && QSettings().value(QStringLiteral("notify/enabled"), true).toBool()) {
            m_notifier->notify(data.toVariantMap());
        }
    } else if (kind == QLatin1String("video")) {
        if (source == m_view) {
            playNativeVideo(
                QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
        }
    } else if (kind == QLatin1String("app")) {
        if (data.value(QStringLiteral("type")).toString() == QLatin1String("webgl")) {
            handleWebglUnavailable();
            return;
        }
        handleAppRequest(source, data);
    }
}

/// 页面自检报告拿不到 WebGL：写入标记文件，下次启动改走 SwiftShader 软件渲染。
///
/// Windows 上存在多个虚拟显示器（串流工具、模拟器等）时，GPU 进程可能因
/// 「Failed to create shared context for virtualization」反复崩溃，Chromium 会
/// 直接屏蔽 WebGL。硬件路径救不回来时，软件渲染是唯一能保证 3D 页面可用的方案。
void MainWindow::handleWebglUnavailable()
{
    static bool reported = false;
    if (reported) {
        return;
    }
    reported = true;

    const QString dir = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/JSSpace/JSSpace");
    const QString flagPath = dir + QStringLiteral("/gpu-software.flag");
    startupTrace(QStringLiteral("webgl unavailable, software fallback flag=%1").arg(flagPath));
    if (qEnvironmentVariableIsSet("JSSPACE_CEF_SOFTWARE") || QFile::exists(flagPath)) {
        return; // 已经是软件渲染仍不可用，不再提示，避免反复打扰。
    }
    QDir().mkpath(dir);
    QFile flag(flagPath);
    if (flag.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        flag.write(QByteArray::number(QDateTime::currentSecsSinceEpoch()));
        flag.close();
    }
    statusBar()->showMessage(
        QStringLiteral("检测到显卡加速不可用，已切换为软件渲染，重启客户端后 3D / 游戏页面即可正常显示"),
        15000);
    if (m_tray && m_tray->isVisible()) {
        m_tray->showMessage(QStringLiteral("静水空间"),
                            QStringLiteral("显卡加速不可用，已切换为软件渲染，重启客户端后生效"),
                            QSystemTrayIcon::Information, 6000);
    }
}

/// 启动后自动检查 GitHub Releases 上的最新版本。
void MainWindow::checkForUpdates()
{
    if (!m_updater || m_downloadingUpdate) {
        return;
    }
    m_updater->checkForUpdates();
}

void MainWindow::handleUpdateCheck(bool ok, bool available, const QString &version,
                                   const QString &notes, const QUrl &downloadUrl,
                                   const QUrl &releaseUrl, qint64 size,
                                   const QString &error)
{
    Q_UNUSED(error);
    if (!ok) {
        // 自动检查失败不打扰用户，下次启动再试。
        return;
    }

    if (!available) {
        m_updateVersion.clear();
        m_updateDownloadUrl = QUrl();
        m_updateReleaseUrl = QUrl();
        m_updateSize = 0;
        return;
    }

    m_updateVersion = version;
    m_updateNotes = notes;
    m_updateDownloadUrl = downloadUrl;
    m_updateReleaseUrl = releaseUrl;
    m_updateSize = size;
    promptUpdateInstall();
}

void MainWindow::promptUpdateInstall()
{
    QString notes = m_updateNotes.trimmed();
    if (notes.size() > 700) {
        notes = notes.left(700) + QStringLiteral("…");
    }

    QString text = QStringLiteral("发现新版本 v%1（当前 v%2）。")
                       .arg(m_updateVersion, QString::fromLatin1(kAppVersion));
    if (!notes.isEmpty()) {
        text += QStringLiteral("\n\n%1").arg(notes);
    }

    QMessageBox box(QMessageBox::Question, QStringLiteral("发现新版本"), text,
                    QMessageBox::NoButton, this);
    QPushButton *install = nullptr;
    if (m_updateDownloadUrl.isValid()) {
        install = box.addButton(QStringLiteral("下载并安装"), QMessageBox::AcceptRole);
    }
    QPushButton *page = nullptr;
    if (m_updateReleaseUrl.isValid()) {
        page = box.addButton(QStringLiteral("打开发布页"), QMessageBox::ActionRole);
    }
    box.addButton(QStringLiteral("稍后"), QMessageBox::RejectRole);
    box.exec();

    if (install && box.clickedButton() == install) {
        downloadUpdate();
    } else if (page && box.clickedButton() == page) {
        QDesktopServices::openUrl(m_updateReleaseUrl);
    }
}

void MainWindow::downloadUpdate()
{
    if (!m_updater || m_downloadingUpdate) {
        return;
    }
    if (!m_updateDownloadUrl.isValid()) {
        if (m_updateReleaseUrl.isValid()) {
            QDesktopServices::openUrl(m_updateReleaseUrl);
        }
        return;
    }

    m_downloadingUpdate = true;
    auto *dialog = new QProgressDialog(
        QStringLiteral("正在下载更新 v%1…").arg(m_updateVersion), QStringLiteral("取消"), 0,
        100, this);
    dialog->setWindowTitle(QStringLiteral("更新"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setMinimumDuration(0);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setValue(0);

    connect(m_updater, &Updater::downloadProgress, dialog,
            [dialog](qint64 received, qint64 total) {
                if (total > 0) {
                    dialog->setMaximum(100);
                    dialog->setValue(static_cast<int>(received * 100 / total));
                } else {
                    dialog->setMaximum(0);
                }
            });
    connect(dialog, &QProgressDialog::canceled, this, [this]() { m_updater->cancelDownload(); });
    connect(m_updater, &Updater::downloadFinished, dialog,
            [this, dialog](bool ok, const QString &path, const QString &error) {
                dialog->close();
                dialog->deleteLater();
                m_downloadingUpdate = false;
                if (!ok) {
                    if (error != QStringLiteral("已取消下载")) {
                        QMessageBox::warning(this, QStringLiteral("更新失败"), error);
                    }
                    return;
                }
                installUpdate(path);
            });

    dialog->show();
    m_updater->download(m_updateDownloadUrl, m_updateSize);
}

void MainWindow::installUpdate(const QString &path)
{
    if (path.isEmpty()) {
        return;
    }

    QMessageBox box(QMessageBox::Question, QStringLiteral("安装更新"),
                    QStringLiteral("新版本 v%1 已下载完成。\n\n"
                                   "安装程序会关闭客户端并完成升级，安装完成后可重新打开。\n\n"
                                   "是否现在安装？")
                        .arg(m_updateVersion),
                    QMessageBox::NoButton, this);
    QPushButton *install = box.addButton(QStringLiteral("立即安装"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("稍后"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() != install) {
        return;
    }

    if (!QProcess::startDetached(path, QStringList())) {
        QMessageBox::warning(this, QStringLiteral("更新失败"),
                             QStringLiteral("无法启动安装程序，请手动运行：\n%1").arg(path));
        return;
    }

    m_forceQuit = true;
    // 退出前还原系统代理，避免把整机网络留在死端口上。
    if (m_proxy) {
        m_proxy->shutdown();
    }
    qApp->quit();
}

/// 资源管理器右键菜单入口：解析 `--shell-action=<kind> <文件>`。
void MainWindow::showShellAction(const QStringList &arguments)
{
    const QString actionPrefix = QStringLiteral("--shell-action=");
    QString kind;
    QString path;
    for (int i = 1; i < arguments.size(); ++i) {
        const QString &arg = arguments.at(i);
        if (arg.startsWith(actionPrefix)) {
            kind = arg.mid(actionPrefix.size());
        } else if (arg == QStringLiteral("--shell-action") && i + 1 < arguments.size()) {
            kind = arguments.at(++i);
        } else if (!arg.startsWith(QStringLiteral("--")) && path.isEmpty()
                   && QFileInfo(arg).isFile()) {
            // 跳过 argv[0]（程序自身路径），只取真正选中的文件。
            path = QDir::fromNativeSeparators(arg);
        }
    }

    kind = kind.trimmed().toLower();
    if (kind.isEmpty() || path.isEmpty()) {
        return;
    }
    showFromTray();

    if (kind == QStringLiteral("upload-image") || kind == QStringLiteral("upload-video")
        || kind == QStringLiteral("upload-music")) {
        if (m_pageReady) {
            runShellAction(kind, path);
        } else {
            // 页面还没加载完成，等 loadFinished 后再上传。
            m_pendingShellAction = kind;
            m_pendingShellPath = path;
        }
        return;
    }
    runShellAction(kind, path);
}

void MainWindow::runShellAction(const QString &kind, const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        return;
    }
    if (kind == QStringLiteral("upload-image")) {
        startMediaUpload(path, QStringLiteral("image"));
    } else if (kind == QStringLiteral("upload-video")) {
        startMediaUpload(path, QStringLiteral("video"));
    } else if (kind == QStringLiteral("upload-music")) {
        startMediaUpload(path, QStringLiteral("music"));
    } else if (kind == QStringLiteral("compress-image")) {
        ImageCompressDialog dialog(this);
        dialog.setSourceFile(path);
        dialog.exec();
    } else if (kind == QStringLiteral("import-webpage")) {
        importHtmlFromPath(path);
    }
}

// ---------------------------------------------------------------------------
// 设置窗口
// ---------------------------------------------------------------------------
void MainWindow::openSettings()
{
    SettingsDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QSettings settings;
    const QString previousEngine =
        settings.value(QStringLiteral("video/engine"), QStringLiteral("cef")).toString();
    settings.setValue(QStringLiteral("notify/enabled"), dialog.notificationsEnabled());
    settings.setValue(QStringLiteral("bridge/enabled"), dialog.bridgeEnabled());
    settings.setValue(QStringLiteral("video/engine"), dialog.videoEngine());
    settings.setValue(QStringLiteral("stem/gpu"), dialog.stemGpu());
    const QString downloads = dialog.downloadDirectory();
    QDir().mkpath(downloads);
    settings.setValue(QStringLiteral("download/dir"), downloads);

    // 切回网页播放时关闭原生播放器，避免和网页里的视频同时出声。
    const bool nativeVideo = dialog.videoEngine() == QStringLiteral("mdk");
    if (!nativeVideo && m_videoPlayer) {
        m_videoPlayer->stopPlayback();
        m_videoPlayer->hide();
    }
    if (dialog.videoEngine() != previousEngine) {
        injectVideoBridge();
    }

    // 开关变化立即生效：关闭时移除页面里已经注入的开放接口对象。
    if (m_view) {
        if (dialog.bridgeEnabled()) {
            injectAppBridge(m_view);
        } else {
            m_view->runJavaScript(
                QStringLiteral("(function(){try{window.jsSpace=null;}catch(e){}})();"));
        }
    }
}

// ---------------------------------------------------------------------------
// 网页私有开放接口（window.jsSpace）
// ---------------------------------------------------------------------------
void MainWindow::injectAppBridge(JsspaceCefView *view)
{
    if (!view) {
        return;
    }
    if (!QSettings().value(QStringLiteral("bridge/enabled"), true).toBool()) {
        return;
    }
    if (view == m_view && !isTrustedPage(view->url())) {
        return;
    }

    const QString script = QStringLiteral(R"JS(
(function () {
  if (window.jsSpace) return;
  var pending = {};
  var seq = 0;
  window.__jsspaceResolve = function (id, ok, value) {
    var item = pending[id];
    if (!item) return;
    delete pending[id];
    if (ok) item.resolve(value);
    else item.reject(new Error((value && value.error) || '接口调用失败'));
  };
  function call(method, params) {
    return new Promise(function (resolve, reject) {
      if (typeof window.cefQuery !== 'function') {
        reject(new Error('当前环境不支持开放接口'));
        return;
      }
      var id = ++seq;
      pending[id] = { resolve: resolve, reject: reject };
      try {
        window.cefQuery({
          request: JSON.stringify({
            __jsspace: 'app',
            data: { id: id, method: method, params: params || {} }
          }),
          onFailure: function (code, message) {
            delete pending[id];
            reject(new Error(message || ('接口调用失败 (' + code + ')')));
          }
        });
      } catch (e) {
        delete pending[id];
        reject(e);
      }
    });
  }
  // 桌宠事件订阅：原生窗口通过 window.__jsspacePetEvent 把互动事件回调到这里。
  var petListeners = [];
  window.__jsspacePetEvent = function (id, type, data) {
    data = data || {};
    for (var i = 0; i < petListeners.length; i++) {
      var item = petListeners[i];
      if (item.type && item.type !== type) continue;
      try { item.fn(data, id, type); } catch (e) {}
    }
    try {
      document.dispatchEvent(new CustomEvent('jsspace-pet-event',
        { detail: { id: id, type: type, data: data } }));
    } catch (e) {}
  };

  window.jsSpace = {
    call: call,
    systemInfo: function () { return call('system.info'); },
    // 兼容两种写法：jsSpace.assets 与 jsSpace.asset。
    asset: null,
    openUrl: function (url) { return call('system.openUrl', { url: url }); },
    openPath: function (path) { return call('system.openPath', { path: path }); },
    notify: function (options) { return call('app.notify', options || {}); },
    raise: function () { return call('app.raise'); },
    window: {
      create: function (options) { return call('window.create', options || {}); },
      update: function (options) { return call('window.update', options || {}); },
      close: function (id) { return call('window.close', { id: id }); },
      list: function () { return call('window.list'); },
      moveBy: function (id, dx, dy) {
        return call('window.moveBy', { id: id, dx: dx, dy: dy });
      },
      setClickThrough: function (id, on) {
        return call('window.update', { id: id, clickThrough: !!on });
      }
    },
    assets: {
      pickImages: function (options) {
        var opts = options || {};
        return call('asset.pickImages',
          { multiple: opts.multiple === undefined ? true : !!opts.multiple });
      },
      pickAudio: function () { return call('asset.pickAudio'); },
      download: function (options) { return call('asset.download', options || {}); },
      list: function (type) { return call('asset.list', { type: type || '' }); },
      remove: function (name) { return call('asset.remove', { name: name }); },
      dir: function () { return call('asset.dir'); }
    },
    pet: {
      create: function (options) { return call('pet.create', options || {}); },
      play: function (options) { return call('pet.play', options || {}); },
      defineAnimation: function (options) { return call('pet.defineAnimation', options || {}); },
      animate: function (options) { return call('pet.animate', options || {}); },
      moveTo: function (options) { return call('pet.moveTo', options || {}); },
      moveBy: function (options) { return call('pet.moveBy', options || {}); },
      jump: function (options) { return call('pet.jump', options || {}); },
      shake: function (options) { return call('pet.shake', options || {}); },
      scale: function (options) { return call('pet.scale', options || {}); },
      opacity: function (options) { return call('pet.opacity', options || {}); },
      bubble: function (options) { return call('pet.bubble', options || {}); },
      say: function (options) {
        if (typeof options === 'string') { options = { text: options }; }
        return call('pet.bubble', options || {});
      },
      sound: function (options) { return call('pet.sound', options || {}); },
      stopSound: function (id) { return call('pet.stopSound', { id: id }); },
      followCursor: function (options) { return call('pet.followCursor', options || {}); },
      patrol: function (options) { return call('pet.patrol', options || {}); },
      stop: function (id) { return call('pet.stop', { id: id }); },
      hitbox: function (options) { return call('pet.hitbox', options || {}); },
      setClickThrough: function (options) { return call('pet.setClickThrough', options || {}); },
      state: function (id) { return call('pet.state', { id: id }); },
      on: function (type, fn) {
        if (typeof type === 'function') { fn = type; type = ''; }
        var item = { type: type || '', fn: fn };
        petListeners.push(item);
        return function () {
          var index = petListeners.indexOf(item);
          if (index >= 0) { petListeners.splice(index, 1); }
        };
      },
      off: function (type, fn) {
        for (var i = petListeners.length - 1; i >= 0; i--) {
          if ((!type || petListeners[i].type === type)
              && (!fn || petListeners[i].fn === fn)) {
            petListeners.splice(i, 1);
          }
        }
      }
    },
    live2d: {
      available: function () { return call('live2d.available'); },
      create: function (options) { return call('live2d.create', options || {}); },
      pickModel: function () { return call('live2d.pickModel'); },
      downloadModel: function (options) { return call('live2d.downloadModel', options || {}); },
      removeModel: function (name) { return call('live2d.removeModel', { name: name }); },
      playMotion: function (options) { return call('live2d.playMotion', options || {}); },
      expression: function (options) { return call('live2d.expression', options || {}); },
      lookAt: function (options) { return call('live2d.lookAt', options || {}); },
      parameter: function (options) { return call('live2d.parameter', options || {}); },
      mouth: function (options) { return call('live2d.mouth', options || {}); },
      reset: function (id) { return call('live2d.reset', { id: id }); },
      info: function (id) { return call('live2d.info', { id: id }); },
      state: function (id) { return call('live2d.state', { id: id }); },
      close: function (id) { return call('window.close', { id: id }); },
      // 窗口级操作直接复用桌宠接口（Live2D 窗口同样继承这些能力）。
      moveTo: function (options) { return call('pet.moveTo', options || {}); },
      moveBy: function (options) { return call('pet.moveBy', options || {}); },
      jump: function (options) { return call('pet.jump', options || {}); },
      scale: function (options) { return call('pet.scale', options || {}); },
      opacity: function (options) { return call('pet.opacity', options || {}); },
      bubble: function (options) { return call('pet.bubble', options || {}); },
      sound: function (options) { return call('pet.sound', options || {}); },
      stopSound: function (id) { return call('pet.stopSound', { id: id }); }
    }
  };
  window.jsSpace.asset = window.jsSpace.assets;
  // 页面侧可监听 document 的 'jsspace-ready' 事件确认桥接已注入。
  try {
    document.dispatchEvent(new Event('jsspace-ready'));
  } catch (e) {}
})();
)JS");
    view->runJavaScript(script);
}

void MainWindow::injectPetDragHelper(JsspaceCefView *view, const QString &id)
{
    if (!view) {
        return;
    }
    QString literal = id;
    literal.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    literal.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    const QString script = QStringLiteral(R"JS(
(function () {
  if (window.__jsspacePetDrag) return;
  window.__jsspacePetDrag = true;
  window.__jsspaceWindowId = "%1";
  var dragging = false, lastX = 0, lastY = 0;
  function blocked(target) {
    if (!target || !target.closest) return false;
    return !!target.closest('a,button,input,textarea,select,option,[data-jsspace-nodrag]');
  }
  document.addEventListener('mousedown', function (e) {
    if (e.button !== 0 || blocked(e.target)) return;
    dragging = true;
    lastX = e.screenX;
    lastY = e.screenY;
  }, true);
  window.addEventListener('mousemove', function (e) {
    if (!dragging) return;
    var dx = e.screenX - lastX, dy = e.screenY - lastY;
    lastX = e.screenX;
    lastY = e.screenY;
    if (!dx && !dy) return;
    try {
      window.jsSpace.call('window.moveBy', { id: window.__jsspaceWindowId, dx: dx, dy: dy });
    } catch (err) {}
  }, true);
  window.addEventListener('mouseup', function () { dragging = false; }, true);
})();
)JS")
                              .arg(literal);
    view->runJavaScript(script);
}

bool MainWindow::isTrustedPage(const QUrl &url) const
{
    if (!url.isValid()) {
        return false;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) {
        return false;
    }
    // 小程序资源即使被用户直接作为顶层网页打开，也不继承主站原生权限。
    const QString path = url.path().toLower();
    if (path == QStringLiteral("/miniapps") || path.startsWith(QStringLiteral("/miniapps/"))
        || path.startsWith(QStringLiteral("/api/miniapps/"))) {
        return false;
    }
    // 信任主域与它的全部子域（如 www.jsspace.xyz）；只比较主机名，端口不影响判定。
    const QString home = m_homeUrl.host().toLower();
    const QString host = url.host().toLower();
    return !home.isEmpty()
           && (host == home || host.endsWith(QStringLiteral(".") + home));
}

void MainWindow::closeCustomWindows()
{
    const QList<CustomWindow *> windows = m_customWindows.values();
    m_customWindows.clear();
    m_customViews.clear();
    for (CustomWindow *window : windows) {
        if (window) {
            window->close();
        }
    }
}

void MainWindow::handleAppRequest(JsspaceCefView *source, const QJsonObject &data)
{
    if (!source) {
        return;
    }

    const int id = data.value(QStringLiteral("id")).toInt();
    const QString method = data.value(QStringLiteral("method")).toString();
    const QJsonObject params = data.value(QStringLiteral("params")).toObject();

    const auto reply = [source, id](bool ok, const QJsonObject &payload) {
        QJsonObject body = payload;
        if (!ok && !body.contains(QStringLiteral("error"))) {
            body.insert(QStringLiteral("error"), QStringLiteral("接口调用失败"));
        }
        const QString json =
            QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
        source->runJavaScript(
            QStringLiteral("(function(){if(window.__jsspaceResolve){"
                           "window.__jsspaceResolve(%1,%2,%3);}})();")
                .arg(id)
                .arg(ok ? QStringLiteral("true") : QStringLiteral("false"))
                .arg(json));
    };
    const auto fail = [&reply](const QString &message) {
        QJsonObject error;
        error.insert(QStringLiteral("error"), message);
        reply(false, error);
    };

    if (!QSettings().value(QStringLiteral("bridge/enabled"), true).toBool()) {
        fail(QStringLiteral("开放接口已在设置中关闭"));
        return;
    }

    const bool mainView = (source == m_view);
    const bool petView = m_customViews.contains(source);
    if (!mainView && !petView) {
        fail(QStringLiteral("未知的调用来源"));
        return;
    }
    if (mainView && !isTrustedPage(source->url())) {
        fail(QStringLiteral("当前页面不在允许的站点"));
        return;
    }

    if (petView) {
        // 桌宠 / 自定义窗口只能操作自己，避免页面内容拿到系统能力。
        if (method != QStringLiteral("window.moveBy")
            && method != QStringLiteral("window.close")) {
            fail(QStringLiteral("当前窗口只允许移动或关闭自身"));
            return;
        }
        CustomWindow *self = nullptr;
        for (CustomWindow *window : m_customWindows) {
            if (window && window->view() == source) {
                self = window;
                break;
            }
        }
        if (!self) {
            fail(QStringLiteral("窗口已关闭"));
            return;
        }
        QJsonObject scoped = params;
        scoped.insert(QStringLiteral("id"), self->id());
        handleWindowCommand(source, method, scoped, reply);
        return;
    }

    if (method == QStringLiteral("system.info")) {
        QJsonObject info;
        info.insert(QStringLiteral("client"), QStringLiteral("JSSpace"));
        info.insert(QStringLiteral("version"), QString::fromLatin1(kAppVersion));
        info.insert(QStringLiteral("os"), QSysInfo::prettyProductName());
        info.insert(QStringLiteral("kernel"), QSysInfo::kernelVersion());
        info.insert(QStringLiteral("arch"), QSysInfo::currentCpuArchitecture());
        info.insert(QStringLiteral("hostname"), QSysInfo::machineHostName());
        info.insert(QStringLiteral("username"), qEnvironmentVariable("USERNAME"));
        info.insert(QStringLiteral("cpuThreads"), QThread::idealThreadCount());
#ifdef Q_OS_WIN
        MEMORYSTATUSEX memoryStatus;
        ZeroMemory(&memoryStatus, sizeof(memoryStatus));
        memoryStatus.dwLength = sizeof(memoryStatus);
        if (GlobalMemoryStatusEx(&memoryStatus)) {
            info.insert(QStringLiteral("memoryTotalMB"),
                        static_cast<qint64>(memoryStatus.ullTotalPhys / (1024 * 1024)));
            info.insert(QStringLiteral("memoryAvailableMB"),
                        static_cast<qint64>(memoryStatus.ullAvailPhys / (1024 * 1024)));
        }
#endif
        if (QScreen *screen = QGuiApplication::primaryScreen()) {
            const QRect geometry = screen->geometry();
            info.insert(QStringLiteral("screenWidth"), geometry.width());
            info.insert(QStringLiteral("screenHeight"), geometry.height());
            info.insert(QStringLiteral("devicePixelRatio"), screen->devicePixelRatio());
        }
        info.insert(QStringLiteral("appDir"), QCoreApplication::applicationDirPath());
        info.insert(QStringLiteral("dataDir"),
                    QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        info.insert(QStringLiteral("pageUrl"), source->url().toString());
        reply(true, info);
        return;
    }

    if (method == QStringLiteral("system.openUrl")) {
        const QUrl url(params.value(QStringLiteral("url")).toString());
        const QString scheme = url.scheme().toLower();
        if (!url.isValid() || (scheme != QStringLiteral("http")
                               && scheme != QStringLiteral("https"))) {
            fail(QStringLiteral("只允许打开 http/https 链接"));
            return;
        }
        // 站内链接留在客户端内导航；只有站外链接才交给系统浏览器。
        const QUrl current = m_view ? m_view->url() : QUrl();
        if (m_view && !url.host().isEmpty() && url.host() == current.host()) {
            m_view->load(url);
            reply(true, QJsonObject());
            return;
        }
        if (!QDesktopServices::openUrl(url)) {
            fail(QStringLiteral("无法打开链接"));
            return;
        }
        reply(true, QJsonObject());
        return;
    }

    if (method == QStringLiteral("system.openPath")) {
        const QString path = params.value(QStringLiteral("path")).toString();
        const QFileInfo info(path);
        if (path.isEmpty() || !info.exists()) {
            fail(QStringLiteral("路径不存在"));
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(info.absoluteFilePath()))) {
            fail(QStringLiteral("无法打开路径"));
            return;
        }
        reply(true, QJsonObject());
        return;
    }

    if (method == QStringLiteral("app.notify")) {
        if (!QSettings().value(QStringLiteral("notify/enabled"), true).toBool()) {
            fail(QStringLiteral("通知已在设置中关闭"));
            return;
        }
        if (!m_notifier) {
            fail(QStringLiteral("通知不可用"));
            return;
        }
        QVariantMap payload = params.toVariantMap();
        payload.insert(QStringLiteral("type"), QStringLiteral("web"));
        m_notifier->notify(payload);
        reply(true, QJsonObject());
        return;
    }

    if (method == QStringLiteral("app.raise")) {
        showFromTray();
        reply(true, QJsonObject());
        return;
    }

    if (handleAssetCommand(source, method, params, reply)) {
        return;
    }

    if (handleLive2DCommand(source, method, params, reply)) {
        return;
    }

    if (handlePetCommand(source, method, params, reply)) {
        return;
    }

    if (handleWindowCommand(source, method, params, reply)) {
        return;
    }

    fail(QStringLiteral("未知接口: ") + method);
}

bool MainWindow::handleWindowCommand(
    JsspaceCefView *source, const QString &method, const QJsonObject &params,
    const std::function<void(bool, const QJsonObject &)> &reply)
{
    const auto fail = [&reply, &method](const QString &message) {
        startupTrace(QStringLiteral("app fail %1: %2").arg(method, message));
        QJsonObject error;
        error.insert(QStringLiteral("error"), message);
        reply(false, error);
    };

    startupTrace(QStringLiteral("app call %1").arg(method));

    if (method == QStringLiteral("window.create") || method == QStringLiteral("pet.create")) {
        if (source != m_view) {
            fail(QStringLiteral("当前窗口无权创建新窗口"));
            return true;
        }
        if (m_customWindows.size() + m_petWindows.size() >= 8) {
            fail(QStringLiteral("最多同时创建 8 个窗口"));
            return true;
        }

        const bool pet = method == QStringLiteral("pet.create");
        QString id = params.value(QStringLiteral("id")).toString().trimmed();
        id.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")),
                   QStringLiteral("_"));
        if (id.isEmpty()) {
            id = QStringLiteral("w%1").arg(++m_customWindowSeq);
        }
        if (m_customWindows.contains(id) || m_petWindows.contains(id)) {
            fail(QStringLiteral("窗口 id 已存在: ") + id);
            return true;
        }

        // sprite 模式：不嵌入 CEF，用 Qt 直接绘制图片/序列帧，支持真透明与特效。
        if (pet && params.value(QStringLiteral("mode")).toString().toLower()
                       == QStringLiteral("sprite")) {
            PetWindow::Options petOptions;
            petOptions.size =
                QSize(qBound(16, params.value(QStringLiteral("width")).toInt(200), 2000),
                      qBound(16, params.value(QStringLiteral("height")).toInt(200), 2000));
            petOptions.position =
                QPoint(params.value(QStringLiteral("x")).toInt(-1),
                       params.value(QStringLiteral("y")).toInt(-1));
            petOptions.frameless = params.value(QStringLiteral("frameless")).toBool(true);
            petOptions.alwaysOnTop =
                params.value(QStringLiteral("alwaysOnTop")).toBool(true);
            petOptions.skipTaskbar =
                params.value(QStringLiteral("skipTaskbar")).toBool(true);
            petOptions.clickThrough =
                params.value(QStringLiteral("clickThrough")).toBool(false);
            petOptions.draggable = params.value(QStringLiteral("draggable")).toBool(true);
            petOptions.fps = params.value(QStringLiteral("fps")).toInt(8);
            petOptions.loop = params.value(QStringLiteral("loop")).toBool(true);

            const QJsonArray frames = params.value(QStringLiteral("frames")).toArray();
            if (!frames.isEmpty()) {
                for (const QJsonValue value : frames) {
                    QString local;
                    if (!assetService()->resolveLocal(value.toString(), &local)) {
                        fail(QStringLiteral("frames 必须是素材库里的本地文件：")
                             + value.toString());
                        return true;
                    }
                    petOptions.frames.append(local);
                }
            } else {
                QString local;
                if (!assetService()->resolveLocal(
                        params.value(QStringLiteral("image")).toString(), &local)) {
                    fail(QStringLiteral(
                        "image 必须是素材库里的本地文件，请先用 assets.download / "
                        "assets.pickImages 导入"));
                    return true;
                }
                petOptions.image = local;
            }

            const QJsonObject hitbox = params.value(QStringLiteral("hitbox")).toObject();
            if (!hitbox.isEmpty()) {
                const int hx = hitbox.value(QStringLiteral("x")).toInt();
                const int hy = hitbox.value(QStringLiteral("y")).toInt();
                const int hw = hitbox.value(QStringLiteral("w"))
                                   .toInt(hitbox.value(QStringLiteral("width")).toInt());
                const int hh = hitbox.value(QStringLiteral("h"))
                                   .toInt(hitbox.value(QStringLiteral("height")).toInt());
                if (hw > 0 && hh > 0) {
                    petOptions.hitbox = QRect(hx, hy, hw, hh);
                }
            }

            auto *window = new PetWindow(id, petOptions);
            m_petWindows.insert(id, window);
            connect(window, &PetWindow::closed, this, [this](const QString &windowId) {
                m_petWindows.remove(windowId);
                savePetSpecs();
            });
            savePetSpecs();
            connect(window, &PetWindow::petEvent, this, &MainWindow::dispatchPetEvent);
            reply(true, window->state());
            return true;
        }

        CustomWindow::Options options;
        options.html = params.value(QStringLiteral("html")).toString();
        const QString urlText = params.value(QStringLiteral("url")).toString().trimmed();
        if (!urlText.isEmpty()) {
            options.url = QUrl(urlText);
        }
        if (options.html.isEmpty() && !options.url.isValid()) {
            fail(QStringLiteral("必须提供 html 或 url"));
            return true;
        }
        if (options.html.isEmpty() && !isTrustedPage(options.url)) {
            fail(QStringLiteral("url 只允许本站页面，外部内容请用 html 传入"));
            return true;
        }

        int width = params.value(QStringLiteral("width")).toInt(0);
        int height = params.value(QStringLiteral("height")).toInt(0);
        if (width <= 0) {
            width = pet ? 280 : 480;
        }
        if (height <= 0) {
            height = pet ? 280 : 360;
        }
        options.size = QSize(qBound(80, width, 2000), qBound(80, height, 2000));
        options.position = QPoint(params.value(QStringLiteral("x")).toInt(-1),
                                  params.value(QStringLiteral("y")).toInt(-1));
        options.frameless = params.value(QStringLiteral("frameless")).toBool(true);
        options.alwaysOnTop = params.value(QStringLiteral("alwaysOnTop")).toBool(true);
        options.skipTaskbar = params.value(QStringLiteral("skipTaskbar")).toBool(true);
        options.transparent = params.value(QStringLiteral("transparent")).toBool(false);
        options.clickThrough = params.value(QStringLiteral("clickThrough")).toBool(false);
        const bool draggable = params.value(QStringLiteral("draggable")).toBool(pet);
        const bool trusted = !options.html.isEmpty() || isTrustedPage(options.url);

        auto *window = new CustomWindow(id, options);
        m_customWindows.insert(id, window);
        m_customViews.insert(window->view());

        connect(window, &CustomWindow::closed, this, [this](const QString &windowId) {
            if (CustomWindow *closed = m_customWindows.take(windowId)) {
                m_customViews.remove(closed->view());
            }
        });

        JsspaceCefView *windowView = window->view();
        connect(windowView, &JsspaceCefView::bridgeMessage, this,
                [this, windowView](const QString &kind, const QJsonObject &data) {
                    handleBridgeMessage(windowView, kind, data);
                });
        connect(window, &CustomWindow::viewLoaded, this,
                [this, windowView, id, trusted, draggable](JsspaceCefView *) {
                    if (!trusted) {
                        return;
                    }
                    injectAppBridge(windowView);
                    if (draggable) {
                        injectPetDragHelper(windowView, id);
                    }
                });

        reply(true, window->state());
        return true;
    }

    if (method == QStringLiteral("window.update")) {
        const QString id = params.value(QStringLiteral("id")).toString();
        if (CustomWindow *window = m_customWindows.value(id, nullptr)) {
            window->applyUpdate(params);
            reply(true, window->state());
            return true;
        }
        if (PetWindow *window = m_petWindows.value(id, nullptr)) {
            window->applyUpdate(params);
            reply(true, window->state());
            return true;
        }
        fail(QStringLiteral("窗口不存在: ") + id);
        return true;
    }

    if (method == QStringLiteral("window.moveBy")) {
        const QString id = params.value(QStringLiteral("id")).toString();
        const int dx = params.value(QStringLiteral("dx")).toInt();
        const int dy = params.value(QStringLiteral("dy")).toInt();
        if (CustomWindow *window = m_customWindows.value(id, nullptr)) {
            window->move(window->x() + dx, window->y() + dy);
            reply(true, window->state());
            return true;
        }
        if (PetWindow *window = m_petWindows.value(id, nullptr)) {
            window->move(window->x() + dx, window->y() + dy);
            reply(true, window->state());
            return true;
        }
        fail(QStringLiteral("窗口不存在: ") + id);
        return true;
    }

    if (method == QStringLiteral("window.close")) {
        const QString id = params.value(QStringLiteral("id")).toString();
        if (CustomWindow *window = m_customWindows.value(id, nullptr)) {
            window->close();
            reply(true, QJsonObject());
            return true;
        }
        if (PetWindow *window = m_petWindows.value(id, nullptr)) {
            window->close();
            reply(true, QJsonObject());
            return true;
        }
        fail(QStringLiteral("窗口不存在: ") + id);
        return true;
    }

    if (method == QStringLiteral("window.list")) {
        QJsonArray list;
        for (CustomWindow *window : m_customWindows) {
            if (window) {
                list.append(window->state());
            }
        }
        for (PetWindow *window : m_petWindows) {
            if (window) {
                list.append(window->state());
            }
        }
        QJsonObject result;
        result.insert(QStringLiteral("windows"), list);
        reply(true, result);
        return true;
    }

    return false;
}

AssetService *MainWindow::assetService()
{
    if (!m_assets) {
        m_assets = new AssetService(this);
    }
    return m_assets;
}

void MainWindow::closePetWindows()
{
    const QList<PetWindow *> windows = m_petWindows.values();
    m_petWindows.clear();
    for (PetWindow *window : windows) {
        if (window) {
            window->close();
        }
    }
}

PetWindow *MainWindow::findPet(const QJsonObject &params) const
{
    const QString id = params.value(QStringLiteral("id")).toString();
    if (!id.isEmpty()) {
        return m_petWindows.value(id, nullptr);
    }
    // 只有一个桌宠时允许省略 id，方便页面写更短的调用。
    if (m_petWindows.size() == 1) {
        return m_petWindows.constBegin().value();
    }
    return nullptr;
}

bool MainWindow::handleAssetCommand(
    JsspaceCefView *source, const QString &method, const QJsonObject &params,
    const std::function<void(bool, const QJsonObject &)> &reply)
{
    if (!method.startsWith(QStringLiteral("asset."))) {
        return false;
    }
    if (source != m_view) {
        QJsonObject error;
        error.insert(QStringLiteral("error"), QStringLiteral("只有主页面可以管理素材"));
        reply(false, error);
        return true;
    }

    // 选择文件与外部下载都是异步的，页面可能已经跳走，这里用 QPointer 兜底。
    const QPointer<JsspaceCefView> guard(source);
    const auto safeReply = [guard, reply](bool ok, const QJsonObject &payload) {
        if (guard) {
            reply(ok, payload);
        }
    };
    const auto fail = [&safeReply](const QString &message) {
        QJsonObject error;
        error.insert(QStringLiteral("error"), message);
        safeReply(false, error);
    };

    AssetService *assets = assetService();

    if (method == QStringLiteral("asset.dir")) {
        QJsonObject result;
        result.insert(QStringLiteral("dir"), assets->rootDir());
        safeReply(true, result);
        return true;
    }

    if (method == QStringLiteral("asset.list")) {
        safeReply(true, assets->list(params.value(QStringLiteral("type")).toString()));
        return true;
    }

    if (method == QStringLiteral("asset.remove")) {
        QString error;
        if (!assets->removeAsset(params.value(QStringLiteral("name")).toString(), &error)) {
            fail(error);
            return true;
        }
        safeReply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("asset.pickImages")
        || method == QStringLiteral("asset.pickAudio")) {
        const bool audio = method == QStringLiteral("asset.pickAudio");
        const bool multiple =
            params.contains(QStringLiteral("multiple"))
                ? params.value(QStringLiteral("multiple")).toBool()
                : !audio;
        QString error;
        const QStringList files =
            assets->pick(this, audio ? QStringLiteral("audio") : QStringLiteral("image"),
                         multiple, &error);
        if (files.isEmpty() && !error.isEmpty()) {
            fail(error);
            return true;
        }

        QJsonArray list;
        for (const QString &path : files) {
            const QFileInfo info(path);
            QJsonObject item;
            item.insert(QStringLiteral("name"), info.fileName());
            item.insert(QStringLiteral("path"), info.absoluteFilePath());
            item.insert(QStringLiteral("type"),
                        audio ? QStringLiteral("audio") : QStringLiteral("image"));
            item.insert(QStringLiteral("size"), static_cast<double>(info.size()));
            list.append(item);
        }
        QJsonObject result;
        result.insert(QStringLiteral("files"), list);
        result.insert(QStringLiteral("path"), files.value(0));
        result.insert(QStringLiteral("dir"), assets->rootDir());
        safeReply(true, result);
        return true;
    }

    if (method == QStringLiteral("asset.download")) {
        const QString url = params.value(QStringLiteral("url")).toString();
        if (url.isEmpty()) {
            fail(QStringLiteral("缺少 url"));
            return true;
        }
        assets->download(
            url, params.value(QStringLiteral("name")).toString(),
            params.value(QStringLiteral("type")).toString(), this,
            [safeReply](bool ok, const QJsonObject &result, const QString &error) {
                if (ok) {
                    safeReply(true, result);
                } else {
                    QJsonObject payload;
                    payload.insert(QStringLiteral("error"), error);
                    safeReply(false, payload);
                }
            });
        return true;
    }

    fail(QStringLiteral("未知接口: ") + method);
    return true;
}

bool MainWindow::handleLive2DCommand(
    JsspaceCefView *source, const QString &method, const QJsonObject &params,
    const std::function<void(bool, const QJsonObject &)> &reply)
{
    if (!method.startsWith(QStringLiteral("live2d."))) {
        return false;
    }
    if (source != m_view) {
        QJsonObject error;
        error.insert(QStringLiteral("error"), QStringLiteral("只有主页面可以控制桌宠"));
        reply(false, error);
        return true;
    }

    const auto fail = [&reply, &method](const QString &message) {
        startupTrace(QStringLiteral("live2d fail %1: %2").arg(method, message));
        QJsonObject error;
        error.insert(QStringLiteral("error"), message);
        reply(false, error);
    };

    if (method == QStringLiteral("live2d.available")) {
        QJsonObject result;
        QStringList models;
#ifdef JSSPACE_HAS_LIVE2D
        result.insert(QStringLiteral("available"), true);
        const QDir builtinDir(QCoreApplication::applicationDirPath()
                              + QStringLiteral("/live2d"));
        const QFileInfoList dirs =
            builtinDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &dir : dirs) {
            const QFileInfoList files = QDir(dir.absoluteFilePath())
                .entryInfoList(QStringList{QStringLiteral("*.model3.json")}, QDir::Files);
            if (!files.isEmpty()) {
                models.append(dir.fileName());
            }
        }
        // 网页通过 live2d.downloadModel 下载到数据目录的模型也一并列出。
        for (const QString &name : assetService()->modelNames()) {
            if (!models.contains(name)) {
                models.append(name);
            }
        }
#else
        result.insert(QStringLiteral("available"), false);
#endif
        result.insert(QStringLiteral("models"), QJsonArray::fromStringList(models));
        reply(true, result);
        return true;
    }

#ifndef JSSPACE_HAS_LIVE2D
    fail(QStringLiteral("当前构建未启用 Live2D"));
    return true;
#else
    if (method == QStringLiteral("live2d.pickModel")) {
        const QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择 Live2D 模型文件夹"),
            QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
        QJsonObject result;
        result.insert(QStringLiteral("dir"), dir);
        reply(true, result);
        return true;
    }

    if (method == QStringLiteral("live2d.downloadModel")) {
        const QString url = params.value(QStringLiteral("url")).toString();
        if (url.isEmpty()) {
            fail(QStringLiteral("缺少 url"));
            return true;
        }
        assetService()->downloadModel(
            url, params.value(QStringLiteral("name")).toString(), this,
            [reply](bool ok, const QJsonObject &result, const QString &error) {
                if (ok) {
                    reply(true, result);
                } else {
                    QJsonObject payload;
                    payload.insert(QStringLiteral("error"), error);
                    reply(false, payload);
                }
            });
        return true;
    }

    if (method == QStringLiteral("live2d.removeModel")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        QString error;
        if (!assetService()->removeModel(name, &error)) {
            fail(error);
            return true;
        }
        QJsonObject result;
        result.insert(QStringLiteral("name"), name);
        reply(true, result);
        return true;
    }

    if (method == QStringLiteral("live2d.importLpk")) {
        // 页面直接给 .lpk 路径，客户端解密后放进模型目录
        const QString lpkPath = params.value(QStringLiteral("path")).toString();
        if (lpkPath.isEmpty()) {
            fail(QStringLiteral("缺少 path"));
            return true;
        }
        const QString modelName = params.value(QStringLiteral("name")).toString();
        const auto imported = LpkImport::importTo(
            lpkPath, assetService()->modelRootDir(), modelName, true);
        if (!imported.ok) {
            live2dTraceLog(QStringLiteral("live2d.importLpk 失败：%1").arg(imported.error));
            fail(imported.error);
            return true;
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("name"), imported.name);
        payload.insert(QStringLiteral("dir"), imported.modelDir);
        payload.insert(QStringLiteral("model"), imported.modelJson);
        payload.insert(QStringLiteral("motions"), imported.motions);
        payload.insert(QStringLiteral("expressions"), imported.expressions);
        payload.insert(QStringLiteral("textures"), imported.textures);
        reply(true, payload);
        return true;
    }

    if (method == QStringLiteral("live2d.create")) {
        if (m_customWindows.size() + m_petWindows.size() >= 8) {
            fail(QStringLiteral("最多同时创建 8 个窗口"));
            return true;
        }
        QString id = params.value(QStringLiteral("id")).toString().trimmed();
        id.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")),
                   QStringLiteral("_"));
        if (id.isEmpty()) {
            id = QStringLiteral("l%1").arg(++m_customWindowSeq);
        }
        // 同名窗口还在时不要直接报错：网页往往已经丢了句柄，
        // 这里把现有窗口的状态还回去，让页面重新接管即可。
        if (auto *existing = qobject_cast<Live2DWindow *>(m_petWindows.value(id, nullptr))) {
            live2dTraceLog(QStringLiteral("live2d.create 命中已有窗口，直接复用：%1").arg(id));
            reply(true, existing->state());
            return true;
        }
        if (m_customWindows.contains(id) || m_petWindows.contains(id)) {
            live2dTraceLog(QStringLiteral("live2d.create 窗口 id 冲突：%1").arg(id));
            fail(QStringLiteral("窗口 id 已存在: ") + id);
            return true;
        }

        QString name = params.value(QStringLiteral("model")).toString().trimmed();
        const QString folder = params.value(QStringLiteral("dir")).toString().trimmed();
        const auto findModelJson = [](const QString &dir) -> QString {
            QDir directory(dir);
            if (!directory.exists()) {
                return QString();
            }
            const QFileInfoList list = directory.entryInfoList(
                QStringList{QStringLiteral("*.model3.json")}, QDir::Files, QDir::Name);
            return list.isEmpty() ? QString() : list.first().absoluteFilePath();
        };

        QString modelPath;
        if (!name.isEmpty()
            && (name.endsWith(QStringLiteral(".model3.json"), Qt::CaseInsensitive)
                || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))) {
            const QFileInfo info(name);
            modelPath = info.isDir() ? findModelJson(info.absoluteFilePath())
                                     : info.absoluteFilePath();
        } else if (!folder.isEmpty()) {
            modelPath = findModelJson(folder);
        } else {
            if (name.isEmpty()) {
                name = QStringLiteral("Haru");
            }
            modelPath = findModelJson(QCoreApplication::applicationDirPath()
                                      + QStringLiteral("/live2d/") + name);
            if (modelPath.isEmpty()) {
                // 退回到 live2d.downloadModel 下载到数据目录的模型。
                modelPath = assetService()->findModelJson(name);
            }
        }
        if (modelPath.isEmpty()) {
            fail(QStringLiteral("未找到 model3.json：请用 live2d.pickModel 选择模型文件夹，"
                                "或指定内置模型名（如 Haru）"));
            return true;
        }
        // 缺纹理是「召唤即崩溃」最常见的原因，建窗口前先拦下来。
        const QString packageError = live2dValidatePackage(modelPath);
        if (!packageError.isEmpty()) {
            live2dTraceLog(QStringLiteral("模型包校验失败：%1（%2）")
                               .arg(packageError, modelPath));
            fail(packageError);
            return true;
        }
        live2dTraceLog(QStringLiteral("live2d.create 开始建窗口：id=%1 model=%2 %3x%4 pos=(%5,%6)")
                           .arg(id, modelPath)
                           .arg(params.value(QStringLiteral("width")).toInt(320))
                           .arg(params.value(QStringLiteral("height")).toInt(420))
                           .arg(params.value(QStringLiteral("x")).toInt(-1))
                           .arg(params.value(QStringLiteral("y")).toInt(-1)));

        PetWindow::Options options;
        options.size =
            QSize(qBound(64, params.value(QStringLiteral("width")).toInt(320), 2000),
                  qBound(64, params.value(QStringLiteral("height")).toInt(420), 2000));
        options.position = QPoint(params.value(QStringLiteral("x")).toInt(-1),
                                  params.value(QStringLiteral("y")).toInt(-1));
        options.frameless = params.value(QStringLiteral("frameless")).toBool(true);
        options.alwaysOnTop = params.value(QStringLiteral("alwaysOnTop")).toBool(true);
        options.skipTaskbar = params.value(QStringLiteral("skipTaskbar")).toBool(true);
        options.clickThrough = params.value(QStringLiteral("clickThrough")).toBool(false);
        options.draggable = params.value(QStringLiteral("draggable")).toBool(true);

        auto *window = new Live2DWindow(id, options, modelPath);
        live2dTraceLog(QStringLiteral("live2d.create 窗口已创建并显示：%1").arg(id));
        m_petWindows.insert(id, window);
        connect(window, &PetWindow::closed, this, [this](const QString &windowId) {
            m_petWindows.remove(windowId);
            savePetSpecs();
        });
        savePetSpecs();
        connect(window, &PetWindow::petEvent, this, &MainWindow::dispatchPetEvent);
        reply(true, window->state());
        return true;
    }

    // 其余接口都需要定位到一个 Live2D 窗口。
    Live2DWindow *window = nullptr;
    const QString id = params.value(QStringLiteral("id")).toString();
    if (!id.isEmpty()) {
        window = qobject_cast<Live2DWindow *>(m_petWindows.value(id, nullptr));
    } else if (m_petWindows.size() == 1) {
        window = qobject_cast<Live2DWindow *>(m_petWindows.constBegin().value());
    }
    if (!window) {
        fail(QStringLiteral("Live2D 桌宠不存在：") + id);
        return true;
    }
    Live2DCanvas *canvas = window->canvas();
    if (!canvas) {
        fail(QStringLiteral("Live2D 画布未就绪"));
        return true;
    }

    if (method == QStringLiteral("live2d.playMotion")) {
        const QString group = params.value(QStringLiteral("group")).toString();
        if (group.isEmpty()) {
            fail(QStringLiteral("缺少 group"));
            return true;
        }
        if (!canvas->playMotion(group, params.value(QStringLiteral("index")).toInt(-1),
                                params.value(QStringLiteral("priority")).toInt(2))) {
            fail(QStringLiteral("动作播放失败，请检查动作组名：") + group);
            return true;
        }
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.expression")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        const bool random = params.value(QStringLiteral("random")).toBool(name.isEmpty());
        if (!canvas->setExpression(name, random)) {
            fail(QStringLiteral("表情不存在：") + name);
            return true;
        }
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.lookAt")) {
        canvas->setLookAt(static_cast<float>(
                              params.value(QStringLiteral("x")).toDouble()),
                          static_cast<float>(
                              params.value(QStringLiteral("y")).toDouble()));
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.parameter")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            fail(QStringLiteral("缺少参数名 name"));
            return true;
        }
        canvas->setParameter(
            name,
            static_cast<float>(params.value(QStringLiteral("value")).toDouble()),
            static_cast<float>(params.value(QStringLiteral("weight")).toDouble(1.0)));
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.mouth")) {
        const double value = params.value(QStringLiteral("value")).toDouble();
        canvas->setLipSync(value < 0.0
                               ? -1.0f
                               : static_cast<float>(qBound(0.0, value, 1.0)));
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.reset")) {
        canvas->resetParameters();
        reply(true, QJsonObject());
        return true;
    }

    if (method == QStringLiteral("live2d.info")) {
        QJsonObject info = canvas->info();
        info.insert(QStringLiteral("id"), window->id());
        info.insert(QStringLiteral("path"), window->modelPath());
        reply(true, info);
        return true;
    }

    if (method == QStringLiteral("live2d.state")) {
        reply(true, window->state());
        return true;
    }

    fail(QStringLiteral("未知接口: ") + method);
    return true;
#endif
}

bool MainWindow::handlePetCommand(
    JsspaceCefView *source, const QString &method, const QJsonObject &params,
    const std::function<void(bool, const QJsonObject &)> &reply)
{
    if (!method.startsWith(QStringLiteral("pet."))) {
        return false;
    }
    // pet.create 走窗口创建流程（见 handleWindowCommand）。
    if (method == QStringLiteral("pet.create")) {
        return false;
    }
    if (source != m_view) {
        QJsonObject error;
        error.insert(QStringLiteral("error"), QStringLiteral("只有主页面可以控制桌宠"));
        reply(false, error);
        return true;
    }

    const auto fail = [&reply, &method](const QString &message) {
        startupTrace(QStringLiteral("pet fail %1: %2").arg(method, message));
        QJsonObject error;
        error.insert(QStringLiteral("error"), message);
        reply(false, error);
    };
    const auto ok = [&reply]() { reply(true, QJsonObject()); };

    PetWindow *pet = findPet(params);
    if (!pet) {
        fail(QStringLiteral("桌宠不存在：请提供 id，或先创建桌宠"));
        return true;
    }

    const auto resolveFrames = [this](const QJsonArray &frames, QStringList *out,
                                      QString *error) -> bool {
        for (const QJsonValue value : frames) {
            QString local;
            if (!assetService()->resolveLocal(value.toString(), &local)) {
                *error = QStringLiteral("素材必须是素材库里的本地文件：") + value.toString();
                return false;
            }
            out->append(local);
        }
        return true;
    };

    if (method == QStringLiteral("pet.play")) {
        const QJsonArray frames = params.value(QStringLiteral("frames")).toArray();
        if (frames.isEmpty()) {
            fail(QStringLiteral("缺少 frames"));
            return true;
        }
        QStringList local;
        QString error;
        if (!resolveFrames(frames, &local, &error)) {
            fail(error);
            return true;
        }
        pet->setFrames(local, params.value(QStringLiteral("fps")).toInt(8),
                       params.value(QStringLiteral("loop")).toBool(true));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.defineAnimation")) {
        const QString name = params.value(QStringLiteral("name")).toString().trimmed();
        const QJsonArray frames = params.value(QStringLiteral("frames")).toArray();
        if (name.isEmpty() || frames.isEmpty()) {
            fail(QStringLiteral("需要 name 和 frames"));
            return true;
        }
        QStringList local;
        QString error;
        if (!resolveFrames(frames, &local, &error)) {
            fail(error);
            return true;
        }
        pet->defineAnimation(name, local, params.value(QStringLiteral("fps")).toInt(8),
                             params.value(QStringLiteral("loop")).toBool(true));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.animate")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        if (!pet->playAnimation(name)) {
            fail(QStringLiteral("动画不存在：") + name);
            return true;
        }
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.moveTo")) {
        pet->moveToPoint(
            QPoint(params.value(QStringLiteral("x")).toInt(pet->x()),
                   params.value(QStringLiteral("y")).toInt(pet->y())),
            params.value(QStringLiteral("duration")).toInt(400),
            params.value(QStringLiteral("easing")).toString());
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.moveBy")) {
        pet->moveByDelta(params.value(QStringLiteral("dx")).toInt(),
                         params.value(QStringLiteral("dy")).toInt(),
                         params.value(QStringLiteral("duration")).toInt(400),
                         params.value(QStringLiteral("easing")).toString());
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.jump")) {
        pet->jump(params.value(QStringLiteral("height")).toInt(60),
                  params.value(QStringLiteral("duration")).toInt(600));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.shake")) {
        pet->shake(params.value(QStringLiteral("intensity")).toInt(8),
                   params.value(QStringLiteral("duration")).toInt(400));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.scale")) {
        pet->scaleTo(params.value(QStringLiteral("factor")).toDouble(1.0),
                     params.value(QStringLiteral("duration")).toInt(300));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.opacity")) {
        pet->fadeTo(params.value(QStringLiteral("value")).toDouble(1.0),
                    params.value(QStringLiteral("duration")).toInt(300));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.bubble")) {
        pet->showBubble(params.value(QStringLiteral("text")).toString(),
                        params.value(QStringLiteral("duration")).toInt(3000),
                        params.value(QStringLiteral("style")).toObject());
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.sound")) {
        QString local;
        const QString name = params.value(QStringLiteral("name")).toString();
        const QString url = params.value(QStringLiteral("url")).toString();
        if (!assetService()->resolveLocal(name.isEmpty() ? url : name, &local)) {
            fail(QStringLiteral("声音素材不存在，请先用 assets.download / assets.pickAudio 导入"));
            return true;
        }
        qreal volume = params.value(QStringLiteral("volume")).toDouble(0.8);
        if (volume > 1.0) {
            volume /= 100.0; // 同时兼容 0-1 与 0-100 两种写法
        }
        pet->playSound(local, volume, params.value(QStringLiteral("loop")).toBool(false));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.stopSound")) {
        pet->stopSound();
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.followCursor")) {
        pet->setFollowCursor(params.value(QStringLiteral("enabled")).toBool(true),
                             params.value(QStringLiteral("offsetX")).toInt(0),
                             params.value(QStringLiteral("offsetY")).toInt(0));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.patrol")) {
        QRect area;
        if (QScreen *screen = QGuiApplication::screenAt(pet->geometry().center())) {
            area = screen->availableGeometry();
        } else if (QScreen *primary = QGuiApplication::primaryScreen()) {
            area = primary->availableGeometry();
        }
        const int left = params.value(QStringLiteral("left")).toInt(area.left());
        const int right =
            params.value(QStringLiteral("right")).toInt(area.right() - pet->width());
        pet->patrol(left, right, params.value(QStringLiteral("speed")).toInt(60));
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.stop")) {
        pet->stopMotion();
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.hitbox")) {
        const int x = params.value(QStringLiteral("x")).toInt();
        const int y = params.value(QStringLiteral("y")).toInt();
        const int w = params.value(QStringLiteral("w"))
                          .toInt(params.value(QStringLiteral("width")).toInt());
        const int h = params.value(QStringLiteral("h"))
                          .toInt(params.value(QStringLiteral("height")).toInt());
        pet->setHitbox(w > 0 && h > 0 ? QRect(x, y, w, h) : QRect());
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.setClickThrough")) {
        pet->setClickThrough(params.value(QStringLiteral("enabled")).toBool());
        ok();
        return true;
    }

    if (method == QStringLiteral("pet.state")) {
        reply(true, pet->state());
        return true;
    }

    fail(QStringLiteral("未知接口: ") + method);
    return true;
}

void MainWindow::dispatchPetEvent(const QString &id, const QString &type,
                                  const QJsonObject &data)
{
    if (!m_view || id.isEmpty() || type.isEmpty()) {
        return;
    }
    // 把字符串安全转成 JS 字面量：借 QJsonArray 转义后再去掉方括号。
    const auto quote = [](const QString &text) {
        QJsonArray array;
        array.append(text);
        const QString json =
            QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
        return json.mid(1, json.size() - 2);
    };
    const QString payload =
        QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    m_view->runJavaScript(
        QStringLiteral("(function(){if(window.__jsspacePetEvent){"
                       "window.__jsspacePetEvent(%1,%2,%3);}})();")
            .arg(quote(id), quote(type), payload));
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

// ----------------------------------------------------------------- 桌宠预览
void MainWindow::openLive2DPreview()
{
#ifdef JSSPACE_HAS_LIVE2D
    auto *dialog = new Live2DPreviewDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(dialog, &Live2DPreviewDialog::summonRequested, this,
            [this](const QString &modelJson) {
                PetWindow::Options options;
                options.size = QSize(520, 702);
                options.position = QPoint(-1, -1);
                options.frameless = true;
                options.alwaysOnTop = true;
                options.skipTaskbar = true;
                options.clickThrough = false;
                options.draggable = true;
                QString id = QStringLiteral("preview");
                int seq = 1;
                while (m_petWindows.contains(id)) {
                    id = QStringLiteral("preview%1").arg(++seq);
                }
                auto *window = new Live2DWindow(id, options, modelJson);
                m_petWindows.insert(id, window);
                connect(window, &PetWindow::closed, this, [this](const QString &windowId) {
                    m_petWindows.remove(windowId);
                    savePetSpecs();
                });
                connect(window, &PetWindow::petEvent, this, &MainWindow::dispatchPetEvent);
                savePetSpecs();
                live2dTraceLog(QStringLiteral("预览窗口召唤到桌面：%1（%2）").arg(id, modelJson));
            });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
#else
    QMessageBox::information(this, QStringLiteral("桌宠预览"),
                             QStringLiteral("当前构建未启用 Live2D（缺少 Cubism SDK）"));
#endif
}

// ------------------------------------------------------------- 桌宠存活周期
void MainWindow::savePetSpecs()
{
#ifdef JSSPACE_HAS_LIVE2D
    QJsonArray specs;
    for (PetWindow *base : m_petWindows) {
        auto *window = qobject_cast<Live2DWindow *>(base);
        if (!window) {
            continue;   // 精灵桌宠依赖素材路径，暂不持久化
        }
        const QJsonObject state = window->state();
        QJsonObject spec;
        spec.insert(QStringLiteral("id"), state.value(QStringLiteral("id")).toString());
        spec.insert(QStringLiteral("model"), window->modelPath());
        spec.insert(QStringLiteral("x"), state.value(QStringLiteral("x")).toInt());
        spec.insert(QStringLiteral("y"), state.value(QStringLiteral("y")).toInt());
        spec.insert(QStringLiteral("width"), state.value(QStringLiteral("width")).toInt());
        spec.insert(QStringLiteral("height"), state.value(QStringLiteral("height")).toInt());
        spec.insert(QStringLiteral("alwaysOnTop"),
                    state.value(QStringLiteral("alwaysOnTop")).toBool(true));
        spec.insert(QStringLiteral("clickThrough"),
                    state.value(QStringLiteral("clickThrough")).toBool(false));
        specs.append(spec);
    }
    QSettings settings;
    settings.setValue(QStringLiteral("pets/specs"),
                      QString::fromUtf8(QJsonDocument(specs).toJson(QJsonDocument::Compact)));
#endif
}

void MainWindow::restorePetSpecs()
{
#ifdef JSSPACE_HAS_LIVE2D
    QSettings settings;
    const QByteArray raw =
        settings.value(QStringLiteral("pets/specs")).toString().toUtf8();
    if (raw.isEmpty()) {
        return;
    }
    const QJsonArray specs = QJsonDocument::fromJson(raw).array();
    int restored = 0;
    for (const QJsonValue &value : specs) {
        const QJsonObject spec = value.toObject();
        const QString modelPath = spec.value(QStringLiteral("model")).toString();
        const QString id = spec.value(QStringLiteral("id")).toString();
        if (modelPath.isEmpty() || id.isEmpty() || m_petWindows.contains(id)) {
            continue;
        }
        if (!QFileInfo::exists(modelPath) || !live2dValidatePackage(modelPath).isEmpty()) {
            live2dTraceLog(QStringLiteral("恢复桌宠跳过（模型不可用）：%1").arg(modelPath));
            continue;
        }
        PetWindow::Options options;
        options.size = QSize(spec.value(QStringLiteral("width")).toInt(520),
                             spec.value(QStringLiteral("height")).toInt(702));
        options.position = QPoint(spec.value(QStringLiteral("x")).toInt(-1),
                                  spec.value(QStringLiteral("y")).toInt(-1));
        options.frameless = true;
        options.alwaysOnTop = spec.value(QStringLiteral("alwaysOnTop")).toBool(true);
        options.skipTaskbar = true;
        options.clickThrough = spec.value(QStringLiteral("clickThrough")).toBool(false);
        options.draggable = true;
        auto *window = new Live2DWindow(id, options, modelPath);
        m_petWindows.insert(id, window);
        connect(window, &PetWindow::closed, this, [this](const QString &windowId) {
            m_petWindows.remove(windowId);
            savePetSpecs();
        });
        connect(window, &PetWindow::petEvent, this, &MainWindow::dispatchPetEvent);
        ++restored;
    }
    live2dTraceLog(QStringLiteral("恢复上次桌宠 %1 个").arg(restored));
#endif
}