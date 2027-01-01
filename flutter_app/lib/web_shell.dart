import 'dart:async';
import 'dart:collection';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:url_launcher/url_launcher.dart';

import 'android_keepalive.dart';
import 'config.dart';
import 'miniapps_page.dart';
import 'downloads.dart';
import 'local_music.dart';
import 'main.dart' show scaffoldMessengerKey;
import 'music_player.dart';
import 'notification_settings.dart';
import 'notifications.dart';
import 'offline_cache.dart';
import 'pet_bridge.dart';
import 'pet_page.dart';
import 'push_background.dart';
import 'share_receiver.dart';
import 'share_sheet.dart';
import 'site_theme.dart';
import 'stem_page.dart';

export 'config.dart' show kServerUrl;

class _ShellTab {
  const _ShellTab(this.label, this.icon, this.path, {this.local = false});

  final String label;
  final IconData icon;
  final String path;
  final bool local;
}

/// 底部导航只保留核心入口，其余入口走站点自带导航栏。
const List<_ShellTab> _tabs = <_ShellTab>[
  _ShellTab('文章', Icons.article_outlined, '/Posts'),
  _ShellTab('视频', Icons.play_circle_outline, '/Videos'),
  _ShellTab('音乐', Icons.music_note_outlined, '/Music'),
  _ShellTab('小程序', Icons.widgets_outlined, '', local: true),
  _ShellTab('我的', Icons.person_outline, '', local: true),
];

/// 保留站点顶部导航，仅隐藏页脚并放宽内容宽度。
const String _hideChromeScript = r'''
(function () {
  var id = 'jsspace-app-shell';
  if (document.getElementById(id)) return;
  var style = document.createElement('style');
  style.id = id;
  style.textContent = [
    'footer.footer{display:none!important}',
    '.page,.main,.container{max-width:100%!important}'
  ].join('');
  document.documentElement.appendChild(style);
})();
''';

/// 生成离线页面快照：把已加载的样式表内容内联进 HTML 并去掉脚本，
/// 断网回放时不依赖网络请求，页面配色和样式保持原样。
const String _snapshotScript = r'''
(function () {
  try {
    var clone = document.documentElement.cloneNode(true);
    var liveLinks = [].slice.call(document.querySelectorAll('link[rel~="stylesheet"]'));
    var cloneLinks = [].slice.call(clone.querySelectorAll('link[rel~="stylesheet"]'));
    var inlineCss = [];
    cloneLinks.forEach(function (link, index) {
      var live = liveLinks[index];
      var sheet = live ? live.sheet : null;
      var css = '';
      if (sheet) {
        try {
          var rules = sheet.cssRules;
          for (var i = 0; i < rules.length; i++) {
            css += rules[i].cssText + '\n';
          }
        } catch (e) {
          css = '';
        }
      }
      if (css) {
        inlineCss.push(css);
        if (link.parentNode) link.parentNode.removeChild(link);
      }
    });
    if (inlineCss.length) {
      var style = document.createElement('style');
      style.setAttribute('data-jsspace-snapshot', '1');
      style.textContent = inlineCss.join('\n');
      var head = clone.querySelector('head');
      if (head) {
        head.appendChild(style);
      } else {
        clone.insertBefore(style, clone.firstChild);
      }
    }
    // 离线回放时脚本请求会失败，直接移除，避免脚本错误打断页面渲染。
    [].slice.call(clone.querySelectorAll('script')).forEach(function (script) {
      if (script.parentNode) script.parentNode.removeChild(script);
    });
    // 去掉预加载类链接，减少离线时的无效请求。
    [].slice.call(clone.querySelectorAll('link[rel="preload"],link[rel="modulepreload"],link[rel="prefetch"]')).forEach(function (link) {
      if (link.parentNode) link.parentNode.removeChild(link);
    });
    return '<!DOCTYPE html>\n' + clone.outerHTML;
  } catch (e) {
    return '<!DOCTYPE html>\n' + document.documentElement.outerHTML;
  }
})()
''';

/// 读取站点当前登录用户，供「我的」本地页面展示。
/// 移动端站点会把顶栏操作区整体移入抽屉，因此不能只查 .topbar。
const String _userProbeScript = r'''
(function () {
  try {
    var link = document.querySelector('.topbar .usermenu') ||
      document.querySelector('.nav-drawer .usermenu') ||
      document.querySelector('.usermenu');
    var avatar = link ? link.querySelector('.avatar') : null;
    var nameNode = link ? link.querySelector('.userlink') : null;
    var name = nameNode ? (nameNode.textContent || '').trim() : '';
    if (!name && link) {
      name = (link.textContent || '').trim();
      if (avatar) {
        name = name.replace((avatar.textContent || '').trim(), '').trim();
      }
    }
    var payload = {
      name: name,
      url: link ? (link.getAttribute('href') || '') : '',
      avatar: avatar ? (avatar.textContent || '').trim() : ''
    };
    if (window.flutter_inappwebview && window.flutter_inappwebview.callHandler) {
      window.flutter_inappwebview.callHandler('jsSpaceUser', JSON.stringify(payload));
    }
  } catch (e) {}
})();
''';

/// 读取站点当前外观预设（body 上的 theme-* 类与 :root 计算色值），
/// 供安卓端把原生界面固定成对应的深色系（动态主题不跟随动画，省电）。
const String _themeProbeScript = r'''
(function () {
  try {
    var rootStyle = getComputedStyle(document.documentElement);
    function cssVar(name) { return (rootStyle.getPropertyValue(name) || '').trim(); }
    var bodyCls = document.body ? (' ' + document.body.className + ' ') : ' ';
    var key = '';
    bodyCls.split(/\s+/).forEach(function (c) {
      if (c.indexOf('theme-') === 0 && c !== 'theme-light' && c !== 'theme-flow' && c !== 'theme-dark') {
        key = c.slice(6);
      }
    });
    var payload = {
      key: key,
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
    if (window.flutter_inappwebview && window.flutter_inappwebview.callHandler) {
      window.flutter_inappwebview.callHandler('jsSpaceTheme', JSON.stringify(payload));
    }
  } catch (e) {}
})();
''';

/// 注入通知桥接：网页可调用 window.jsSpaceNotify({...})，
/// 也兼容标准 Notification API。
const String _notifyBridgeScript = r'''
(function () {
  if (window.jsSpaceNotify) return;
  window.jsSpaceNotify = function (options) {
    try {
      var payload = (typeof options === 'string') ? options : JSON.stringify(options || {});
      if (window.flutter_inappwebview && window.flutter_inappwebview.callHandler) {
        // 返回 Promise<bool>：网页据此决定是否回执，避免通知未展示却被消费。
        return window.flutter_inappwebview.callHandler('jsSpaceNotify', payload);
      }
    } catch (e) {}
    return Promise.resolve(false);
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
})();
''';

/// Android 上把网页音频交给原生播放器：拦截播放事件，收集曲目后转交，
/// 并暂停网页里的音频避免与原生播放器重叠。
const String _musicBridgeScript = r'''
(function () {
  if (window.__jsspaceNativeMusic) return;
  window.__jsspaceNativeMusic = true;

  function post(payload) {
    try {
      if (window.flutter_inappwebview && window.flutter_inappwebview.callHandler) {
        window.flutter_inappwebview.callHandler('jsSpaceMusic', JSON.stringify(payload));
      }
    } catch (e) {}
  }

  function streamUrlOf(raw) {
    try {
      var u = new URL(raw || '', location.href);
      if (/^\/media\/audio\/[^\/]+$/.test(u.pathname)) {
        u.pathname = u.pathname + '/stream';
        u.search = '';
      }
      return u.href;
    } catch (e) {
      return raw || '';
    }
  }

  function streamUrl(audio) {
    return streamUrlOf(audio.currentSrc || audio.src || '');
  }

  // 新版音乐页用自定义播放器，曲目信息挂在 [data-track-id] 节点上，优先按它组队列。
  function scanTracks() {
    var nodes = Array.prototype.slice.call(
      document.querySelectorAll('[data-track-id][data-track-src]'),
    );
    var seen = {};
    var list = [];
    nodes.forEach(function (node) {
      var url = streamUrlOf(node.getAttribute('data-track-src') || '');
      if (!url || seen[url]) return;
      seen[url] = true;
      list.push({
        url: url,
        title: (node.getAttribute('data-track-title') || '').trim() || ('音频 ' + (list.length + 1)),
        artist: (node.getAttribute('data-track-artist') || '').trim(),
      });
    });
    return list;
  }

  function scanAudio() {
    var nodes = Array.prototype.slice.call(document.querySelectorAll('audio'));
    return nodes.map(function (audio, index) {
      var row = audio.closest('.music-row') || audio.closest('.audio-embed');
      var info = row ? (row.querySelector('.music-info') || row) : null;
      var titleNode = info ? info.querySelector('h4') : null;
      var artistNode = info ? info.querySelector('.meta span') : null;
      var title = titleNode ? (titleNode.textContent || '').trim() : '';
      var artist = artistNode ? (artistNode.textContent || '').trim() : '';
      return {
        url: streamUrl(audio),
        title: title || ('音频 ' + (index + 1)),
        artist: artist
      };
    });
  }

  function scan() {
    var list = scanTracks();
    return list.length > 0 ? list : scanAudio();
  }

  document.addEventListener('play', function (event) {
    var audio = event.target;
    if (!audio || audio.tagName !== 'AUDIO') return;
    handoff(audio);
  }, true);

  // WebView 无法解码某些格式时不会触发 play，点击音频控件同样交给原生。
  document.addEventListener('click', function (event) {
    var el = event.target;
    if (!el || !el.closest) return;
    var audio = el.closest('audio');
    if (audio) handoff(audio);
  }, true);

  var lastAt = 0;
  function handoff(audio) {
    if (!audio || audio.tagName !== 'AUDIO') return;
    var now = Date.now();
    if (now - lastAt < 700) return;
    lastAt = now;
    var list = scan();
    if (list.length === 0) return;
    // 用当前音频地址在曲目列表里定位，兼容自定义播放器只有一个 audio 节点的情况。
    var target = streamUrl(audio);
    var index = -1;
    for (var i = 0; i < list.length; i++) {
      if (list[i].url === target) {
        index = i;
        break;
      }
    }
    if (index < 0) {
      var nodes = Array.prototype.slice.call(document.querySelectorAll('audio'));
      index = nodes.indexOf(audio);
      if (index < 0) index = 0;
    }
    // 记住交给原生播放器的元素，原生失败时可回退到网页内播放。
    window.__jsspaceNativeAudio = audio;
    try { audio.pause(); } catch (e) {}
    post({ list: list, index: index });
  }
})();
''';

/// 原生播放失败（例如不支持的音频格式）时，恢复网页内播放。
const String _resumeWebAudioScript = r'''
(function () {
  try {
    var audio = window.__jsspaceNativeAudio;
    if (audio && audio.paused) {
      audio.play();
    }
  } catch (e) {}
})();
''';

class WebShell extends StatefulWidget {
  const WebShell({super.key});

  @override
  State<WebShell> createState() => _WebShellState();
}

class _WebShellState extends State<WebShell> with WidgetsBindingObserver {
  InAppWebViewController? _controller;
  final _pets = PetBridge();
  double _progress = 0;
  bool _loading = true;
  String? _error;
  int _tabIndex = 0;
  String _userName = '';
  String _userAvatar = '';
  String _userProfileUrl = '';
  String? _pendingLaunchUrl;
  Timer? _pushTimer;
  /// 站点外观轮询：在别的设备切换风格后，底部导航与原生界面自动跟上。
  Timer? _themeTimer;
  /// 原生音乐播放进度回传网页的定时器。
  Timer? _musicTimer;
  bool _pushChecking = false;
  /// 当前是否处于断网/离线状态（页面可能来自本地快照）。
  bool _offline = false;
  /// 本次加载是否为离线快照回放，用于避免把快照再次覆盖保存。
  bool _cachedPage = false;

  /// 账号信息本地副本，断网时「我的」页仍有内容可展示。
  static const String _userNameKey = 'jsspace_user_name';
  static const String _userAvatarKey = 'jsspace_user_avatar';
  static const String _userProfileKey = 'jsspace_user_profile';

  late final Uri _base = Uri.parse(kServerUrl);

  static final InAppWebViewSettings _settings = InAppWebViewSettings(
    javaScriptEnabled: true,
    domStorageEnabled: true,
    databaseEnabled: true,
    cacheEnabled: true,
    mediaPlaybackRequiresUserGesture: false,
    allowsInlineMediaPlayback: true,
    supportZoom: true,
    useHybridComposition: true,
    allowFileAccess: true,
    allowContentAccess: true,
    javaScriptCanOpenWindowsAutomatically: true,
    supportMultipleWindows: false,
    useShouldOverrideUrlLoading: true,
  );

  late final List<UserScript> _userScripts = <UserScript>[
    UserScript(
      source: _notifyBridgeScript,
      injectionTime: UserScriptInjectionTime.AT_DOCUMENT_START,
      forMainFrameOnly: false,
    ),
    UserScript(
      source: _hideChromeScript,
      injectionTime: UserScriptInjectionTime.AT_DOCUMENT_END,
      forMainFrameOnly: false,
    ),
    if (Platform.isAndroid)
      UserScript(
        source: _musicBridgeScript,
        injectionTime: UserScriptInjectionTime.AT_DOCUMENT_START,
        forMainFrameOnly: false,
      ),
  ];

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    AppNotifications.init(onOpenUrl: _openUrlFromNotification);
    AndroidKeepAlive.init(onOpenUrl: _openUrlFromNotification);
    // 接收系统分享面板发来的文本、图片、视频与文件。
    ShareReceiver.init(onShare: _handleShare);
    _startPushPolling();
    // 每 30 秒拉一次站点外观；切页、回到前台时也会立即刷新。
    _themeTimer = Timer.periodic(
      const Duration(seconds: 30),
      (_) => SiteTheme.refreshFromServer(),
    );
    // 原生播放器接管音乐后，网页只能靠这条通道拿到进度与控制状态。
    _musicTimer = Timer.periodic(
      const Duration(milliseconds: 500),
      (_) => _pushMusicState(),
    );
    _restoreUser();
  }

  /// 把原生播放器的位置、时长与播放状态回传给网页。
  void _pushMusicState() {
    final handler = musicHandler;
    final controller = _controller;
    if (handler == null || controller == null || !handler.hasSession) {
      return;
    }
    final snapshot = handler.snapshot();
    if (snapshot == null) {
      return;
    }
    final payload = jsonEncode(snapshot);
    unawaited(
      controller
          .evaluateJavascript(
            source: 'window.jsSpaceMusicState && window.jsSpaceMusicState($payload);',
          )
          .then((_) {}, onError: (Object _) {}),
    );
  }

  /// 处理其他应用分享进来的内容：纯链接直接打开，纯文本复制，带文件时弹出确认面板。
  void _handleShare(SharedPayload payload) {
    if (!mounted) return;
    if (payload.files.isEmpty) {
      final url = payload.firstUrl;
      if (url != null) {
        _openPath(url);
        return;
      }
      if (payload.text.isNotEmpty) {
        Clipboard.setData(ClipboardData(text: payload.text));
        _showMusicTip('已复制分享的文本');
      }
      return;
    }
    showShareSheet(
      context,
      payload,
      readCsrf: _readCsrfToken,
      openPath: _openPath,
    );
  }

  /// 读取当前页面的防伪令牌，供原生上传请求携带。
  Future<String> _readCsrfToken() async {
    try {
      final value = await _controller?.evaluateJavascript(
        source: "document.querySelector('meta[name=\"csrf-token\"]')?.getAttribute('content')||''",
      );
      if (value is String) return value;
    } catch (_) {}
    return '';
  }

  /// 通知点击或后台推送携带的站内链接，交给当前 WebView 打开。
  void _openUrlFromNotification(String url) {
    if (url.isEmpty) {
      return;
    }
    final resolved = _base.resolve(url);
    if (_isMiniAppUrl(resolved)) {
      if (mounted) unawaited(_selectTab(3));
      return;
    }
    final target = resolved.toString();
    if (_controller == null) {
      _pendingLaunchUrl = target;
      return;
    }
    _controller?.loadUrl(urlRequest: URLRequest(url: WebUri(target)));
  }

  /// 断网启动时先展示上次保存的账号信息，避免「我的」页只剩未登录。
  Future<void> _restoreUser() async {
    try {
      final prefs = await SharedPreferences.getInstance();
      final name = prefs.getString(_userNameKey) ?? '';
      final avatar = prefs.getString(_userAvatarKey) ?? '';
      final profile = prefs.getString(_userProfileKey) ?? '';
      if (!mounted || (name.isEmpty && profile.isEmpty)) return;
      setState(() {
        _userName = name;
        _userAvatar = avatar;
        _userProfileUrl = profile;
      });
    } catch (_) {}
  }

  /// 前台轮询推送：后台周期任务不可控，应用打开时保证 20 秒内送达。
  void _startPushPolling() {
    _pushTimer?.cancel();
    _pushTimer = Timer.periodic(const Duration(seconds: 20), (_) {
      _checkPushNow();
    });
    _checkPushNow();
  }

  Future<int> _checkPushNow() async {
    if (!Platform.isAndroid || _pushChecking) {
      return 0;
    }
    _pushChecking = true;
    try {
      return await PushBackground.pullNow();
    } catch (_) {
      return 0;
    } finally {
      _pushChecking = false;
    }
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      _checkPushNow();
      SiteTheme.refreshFromServer();
      _probeTheme();
    }
  }

  /// 立即读取当前网页的 body 主题类与计算色值，回传原生侧刷新配色。
  Future<void> _probeTheme() async {
    final controller = _controller;
    if (controller == null) {
      return;
    }
    try {
      await controller.evaluateJavascript(source: _themeProbeScript);
    } catch (_) {}
  }

  @override
  void dispose() {
    if (Platform.isAndroid) _pets.dispose();
    _pushTimer?.cancel();
    _themeTimer?.cancel();
    _musicTimer?.cancel();
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  String _urlFor(int index) => _base.resolve(_tabs[index].path).toString();

  Future<void> _selectTab(int index) async {
    // 切页时顺手同步一次站点外观，刚在网页后台改过风格也能立刻生效。
    unawaited(SiteTheme.refreshFromServer());
    if (!_tabs[index].local) {
      unawaited(_probeTheme());
    }
    if (_tabs[index].local) {
      setState(() {
        _tabIndex = index;
        _error = null;
      });
      return;
    }
    final controller = _controller;
    final target = _tabs[index].path.toLowerCase();
    final current = await controller?.getUrl();
    final path = (current?.path ?? '').toLowerCase();
    final onTab = target == '/'
        ? path == '/'
        : (path == target || path.startsWith('$target/'));
    if (onTab) {
      if (mounted) setState(() { _tabIndex = index; _error = null; });
      // 已在目标栏目内（含详情页）时重新载入当前页面。
      await controller?.reload();
      return;
    }
    setState(() {
      _tabIndex = index;
      _error = null;
    });
    await controller?.loadUrl(
      urlRequest: URLRequest(url: WebUri(_urlFor(index))),
    );
  }

  Future<bool> _bridgeAllowed(InAppWebViewController controller) async {
    final uri = await controller.getUrl();
    return uri != null && uri.scheme == _base.scheme &&
      uri.host == _base.host && uri.port == _base.port && !_isMiniAppUrl(uri);
  }

  bool _isMiniAppUrl(Uri uri) =>
      uri.path.toLowerCase() == '/miniapps' ||
      uri.path.toLowerCase().startsWith('/miniapps/') ||
      uri.path.toLowerCase().startsWith('/api/miniapps');

  /// 从本地页面跳回网页并加载指定路径。
  Future<void> _openPath(String path) async {
    final resolved = _base.resolve(path);
    if (_isMiniAppUrl(resolved)) {
      await _selectTab(3);
      return;
    }
    final target = resolved.toString();
    setState(() {
      _tabIndex = 0;
      _error = null;
      _loading = true;
    });
    await _controller?.loadUrl(urlRequest: URLRequest(url: WebUri(target)));
  }

  Future<void> _clearCache() async {
    await _controller?.clearCache();
    await OfflineCache.clear();
    await _controller?.evaluateJavascript(
      source: 'try{localStorage.clear();sessionStorage.clear();}catch(e){}',
    );
    if (!mounted) return;
    ScaffoldMessenger.of(context).showSnackBar(
      const SnackBar(content: Text('缓存已清除')),
    );
  }

  /// 退出登录：清除 WebView 与本机的登录态，然后回到站点首页。
  Future<void> _logout() async {
    try {
      await CookieManager.instance().deleteAllCookies();
    } catch (_) {}
    try {
      final prefs = await SharedPreferences.getInstance();
      await prefs.remove(_userNameKey);
      await prefs.remove(_userAvatarKey);
      await prefs.remove(_userProfileKey);
      await prefs.remove(PushBackground.cookieKey);
    } catch (_) {}
    if (!mounted) return;
    setState(() {
      _userName = '';
      _userAvatar = '';
      _userProfileUrl = '';
      _tabIndex = 0;
      _error = null;
    });
    await PushBackground.syncAuthCookie();
    await _controller?.loadUrl(
      urlRequest: URLRequest(url: WebUri('$kServerUrl/')),
    );
    _showMusicTip('已退出登录');
  }

  void _openNotificationSettings() {
    Navigator.of(context).push(
      MaterialPageRoute<void>(
        builder: (_) => NotificationSettingsPage(onCheckNow: _checkPushNow),
      ),
    );
  }

  /// 音乐栏目内的本机 AI 分轨入口：默认对当前播放曲目分轨。
  Future<void> _openStemPage() async {
    final snapshot = musicHandler?.snapshot();
    final url = (snapshot?['url'] ?? '').toString();
    final title = (snapshot?['title'] ?? '').toString();
    await Navigator.of(context).push(
      MaterialPageRoute<void>(
        builder: (_) => StemPage(
          sourceUrl: url.isEmpty ? null : url,
          title: title,
        ),
      ),
    );
  }

  /// 设置页里的「本地音乐」入口：管理本机曲库并后台分轨。
  Future<void> _openLocalMusic() async {
    await Navigator.of(context).push(
      MaterialPageRoute<void>(builder: (_) => const LocalMusicPage()),
    );
  }

  void _syncTabFromUrl(WebUri? url) {
    if (url == null || _tabs[_tabIndex].local) return;
    final path = url.path.isEmpty ? '/' : url.path.toLowerCase();
    var next = -1;
    for (var i = 0; i < _tabs.length; i++) {
      if (_tabs[i].local) continue;
      final target = _tabs[i].path.toLowerCase();
      final matched = target == '/' ? path == '/' : path.startsWith(target);
      if (matched) {
        next = i;
        break;
      }
    }
    if (next >= 0 && next != _tabIndex && mounted) {
      setState(() => _tabIndex = next);
    }
  }

  Future<void> _handleSystemBack() async {
    if (_tabs[_tabIndex].local) {
      await _selectTab(0);
      return;
    }
    final controller = _controller;
    if (controller != null && await controller.canGoBack()) {
      await controller.goBack();
      return;
    }
    if (_tabIndex != 0) {
      await _selectTab(0);
      return;
    }
    await SystemNavigator.pop();
  }

  Future<void> _reload() async {
    setState(() {
      _error = null;
      _offline = false;
    });
    await _controller?.reload();
  }

  /// 音乐播放切换原生/网页时的提示，便于定位设备上的播放问题。
  void _showMusicTip(String text) {
    scaffoldMessengerKey.currentState?.showSnackBar(
      SnackBar(content: Text(text), duration: const Duration(seconds: 8)),
    );
  }

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    final progressValue = _progress > 0 && _progress < 1 ? _progress : null;

    return PopScope(
      canPop: false,
      onPopInvokedWithResult: (didPop, result) async {
        if (didPop) return;
        await _handleSystemBack();
      },
      child: Scaffold(
        body: SafeArea(
          top: true,
          bottom: false,
          // 桌面端使用左侧导航栏，布局与 Windows 客户端保持一致；移动端继续用底部导航。
          child: Row(
            children: [
              if (Platform.isMacOS) ...[
                NavigationRail(
                  selectedIndex: _tabIndex,
                  onDestinationSelected: _selectTab,
                  labelType: NavigationRailLabelType.all,
                  destinations: [
                    for (final tab in _tabs)
                      NavigationRailDestination(
                        icon: Icon(tab.icon),
                        label: Text(tab.label),
                      ),
                  ],
                ),
                const VerticalDivider(width: 1),
              ],
              Expanded(
                child: Stack(
                  children: [
              IndexedStack(
                index: _tabIndex == 3 ? 2 : (_tabs[_tabIndex].local ? 1 : 0),
                children: [
                  InAppWebView(
                initialSettings: _settings,
                initialUserScripts: UnmodifiableListView(_userScripts),
                initialUrlRequest: URLRequest(url: WebUri(_urlFor(0))),
                onWebViewCreated: (controller) {
                  _controller = controller;
                  if (Platform.isAndroid) {
                    _pets.attach(context, controller, () => _bridgeAllowed(controller));
                  }
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceNotify',
                    callback: (args) async {
                      if (!await _bridgeAllowed(controller) || args.isEmpty) return false;
                      return AppNotifications.handle(args.first);
                    },
                  );
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceMusic',
                    callback: (args) async {
                      if (!await _bridgeAllowed(controller) || args.isEmpty) return null;
                      final handler = musicHandler;
                      if (handler == null) {
                        _showMusicTip(
                          '原生播放器未初始化：${musicInitError.isEmpty ? '未知原因' : musicInitError}',
                        );
                        // 原生播放器不可用时恢复网页内播放，避免暂停后无声。
                        await controller.evaluateJavascript(
                          source: _resumeWebAudioScript,
                        );
                        return null;
                      }
                      try {
                        // 原生播放器不会带 WebView 的 Cookie，媒体接口需要登录态。
                        final cookies = await CookieManager.instance()
                            .getCookies(url: WebUri(kServerUrl));
                        handler.setCookieHeader(
                          cookies
                              .map((c) => '${c.name}=${c.value}')
                              .join('; '),
                        );
                        await handler.openPlaylist(args.first.toString());
                        _showMusicTip('已切换为原生播放，通知栏可控制');
                      } catch (e) {
                        _showMusicTip('原生播放失败：$e');
                        // 原生播放失败时恢复网页内播放，保证音频仍可收听。
                        await controller.evaluateJavascript(
                          source: _resumeWebAudioScript,
                        );
                      }
                      return null;
                    },
                  );
                  // 网页进度条/按钮发出的控制指令，转交给原生播放器。
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceMusicCommand',
                    callback: (args) async {
                      if (!await _bridgeAllowed(controller) || args.isEmpty) return null;
                      final handler = musicHandler;
                      if (handler == null) return null;
                      try {
                        final data = jsonDecode(args.first.toString())
                            as Map<String, dynamic>;
                        await handler.command(data);
                        _pushMusicState();
                      } catch (_) {}
                      return null;
                    },
                  );
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceUser',
                    callback: (args) async {
                      if (!await _bridgeAllowed(controller) || args.isEmpty) return null;
                      try {
                        final data = jsonDecode(args.first.toString())
                            as Map<String, dynamic>;
                        if (!mounted) return null;
                        final name = (data['name'] ?? '').toString();
                        final avatar = (data['avatar'] ?? '').toString();
                        final profile = (data['url'] ?? '').toString();
                        if (name == _userName &&
                            avatar == _userAvatar &&
                            profile == _userProfileUrl) {
                          return null;
                        }
                        setState(() {
                          _userName = name;
                          _userAvatar = avatar;
                          _userProfileUrl = profile;
                        });
                        // 本地留一份账号信息，断网时「我的」页仍能展示。
                        final prefs = await SharedPreferences.getInstance();
                        await prefs.setString(_userNameKey, name);
                        await prefs.setString(_userAvatarKey, avatar);
                        await prefs.setString(_userProfileKey, profile);
                      } catch (_) {}
                      return null;
                    },
                  );
                  // 站点外观预设：原生界面固定成对应深色系（动态主题取基准色）。
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceTheme',
                    callback: (args) async {
                      if (!await _bridgeAllowed(controller) || args.isEmpty) return null;
                      await SiteTheme.applyProbe(args.first.toString());
                      return null;
                    },
                  );
                  final pending = _pendingLaunchUrl;
                  if (pending != null) {
                    _pendingLaunchUrl = null;
                    controller.loadUrl(
                      urlRequest: URLRequest(url: WebUri(pending)),
                    );
                  }
                },
                onLoadStart: (controller, url) {
                  _pets.reset();
                  if (!mounted) return;
                  if (url != null && _isMiniAppUrl(url)) {
                    unawaited(controller.stopLoading());
                    unawaited(_selectTab(3));
                    return;
                  }
                  setState(() {
                    _loading = true;
                    _progress = 0;
                  });
                },
                onProgressChanged: (controller, progress) {
                  if (!mounted) return;
                  setState(() => _progress = progress / 100);
                },
                onLoadStop: (controller, url) async {
                  final fromCache = _cachedPage;
                  _cachedPage = false;
                  if (mounted) {
                    setState(() {
                      _loading = false;
                      _progress = 1;
                      _error = null;
                      // 快照回放时保留离线提示，真实加载成功才解除。
                      if (!fromCache) _offline = false;
                    });
                  }
                  await controller.evaluateJavascript(source: _hideChromeScript);
                  if (Platform.isAndroid && !fromCache && mounted && await _bridgeAllowed(controller)) {
                    await _pets.inject(controller, _base.origin);
                  }
                  await controller.evaluateJavascript(source: _userProbeScript);
                  await controller.evaluateJavascript(source: _themeProbeScript);
                  if (!fromCache) {
                    // 保存页面快照（内联样式表），断网时可用它还原带样式的界面。
                    try {
                      final html = await controller.evaluateJavascript(
                        source: _snapshotScript,
                      );
                      if (html is String && html.isNotEmpty) {
                        await OfflineCache.save(url?.toString() ?? '', html);
                      }
                    } catch (_) {}
                  }
                  // 同步登录 Cookie，让 Android 后台任务可以拉取推送。
                  await PushBackground.syncAuthCookie();
                  _checkPushNow();
                  _syncTabFromUrl(url);
                },
                onReceivedError: (controller, request, error) async {
                  if (request.isForMainFrame != true || !mounted) return;
                  final failedUrl = request.url?.toString() ?? '';
                  // 断网时优先后退到本地快照，界面仍然可用。
                  final cached = await OfflineCache.load(failedUrl);
                  if (!mounted) return;
                  if (cached != null) {
                    setState(() {
                      _loading = false;
                      _error = null;
                      _offline = true;
                      _cachedPage = true;
                    });
                    await controller.loadData(
                      data: cached,
                      mimeType: 'text/html',
                      encoding: 'utf-8',
                      baseUrl: WebUri(failedUrl),
                    );
                    return;
                  }
                  setState(() {
                    _loading = false;
                    _error = '${error.description}';
                    _offline = true;
                  });
                },
                onUpdateVisitedHistory: (controller, url, isReload) {
                  _syncTabFromUrl(url);
                  // 登录/退出等页面变化后同步最新用户状态与站点外观。
                  controller.evaluateJavascript(source: _userProbeScript);
                  controller.evaluateJavascript(source: _themeProbeScript);
                },
                onDownloadStartRequest: (controller, request) async {
                  if (!await _bridgeAllowed(controller) ||
                      _isMiniAppUrl(Uri.parse(request.url.toString()))) return;
                  JsDownload.start(
                    request.url.toString(),
                    request.suggestedFilename,
                  );
                },
                shouldOverrideUrlLoading: (controller, action) async {
                  final uri = action.request.url;
                  if (uri == null) return NavigationActionPolicy.ALLOW;
                  if (_isMiniAppUrl(uri)) {
                    if (action.isForMainFrame != false) unawaited(_selectTab(3));
                    return NavigationActionPolicy.CANCEL;
                  }
                  final scheme = uri.scheme.toLowerCase();
                  // 站点内外链接一律在应用内打开，不做浏览器跳转。
                  if (scheme == 'http' || scheme == 'https') {
                    return NavigationActionPolicy.ALLOW;
                  }
                  // tel: / mailto: 等系统协议交给系统处理。
                  await launchUrl(uri, mode: LaunchMode.externalApplication);
                  return NavigationActionPolicy.CANCEL;
                },
                  ),
                  _MineView(
                    userName: _userName,
                    avatar: _userAvatar,
                    profileUrl: _userProfileUrl,
                    onOpen: _openPath,
                    onClearCache: _clearCache,
                    onLogout: _logout,
                    onOpenNotificationSettings: _openNotificationSettings,
                    onOpenLocalMusic: _openLocalMusic,
                    onOpenMiniApps: () => _selectTab(3),
                  ),
                  MiniAppsPage(onLogin: () => _openPath('/Login')),
                ],
              ),
              if (_loading && _progress < .15 && !_tabs[_tabIndex].local)
                Positioned.fill(child: IgnorePointer(child: ColoredBox(
                  color: colors.surface,
                  child: Center(child: Column(mainAxisSize: MainAxisSize.min, children: [
                    Container(padding: const EdgeInsets.all(22),
                      decoration: BoxDecoration(color: colors.primaryContainer,
                        borderRadius: BorderRadius.circular(28)),
                      child: Icon(Icons.water_drop_rounded, size: 42, color: colors.primary)),
                    const SizedBox(height: 24),
                    const Text('静水空间', style: TextStyle(fontSize: 20, fontWeight: FontWeight.w800)),
                    const SizedBox(height: 10),
                    Text('正在连接你的小世界', style: TextStyle(fontSize: 12, color: colors.onSurfaceVariant)),
                    const SizedBox(height: 24),
                    const SizedBox(width: 24, height: 24, child: CircularProgressIndicator(strokeWidth: 2)),
                  ])),
                ))),
              if (_loading && !_tabs[_tabIndex].local)
                Positioned(
                  top: 0,
                  left: 0,
                  right: 0,
                  child: LinearProgressIndicator(
                    value: progressValue,
                    minHeight: 2,
                    backgroundColor: colors.surfaceContainerHighest,
                  ),
                ),
              if (_offline && !_tabs[_tabIndex].local)
                Positioned(
                  top: 0,
                  left: 0,
                  right: 0,
                  child: Material(
                    color: colors.tertiaryContainer,
                    child: Padding(
                      padding: const EdgeInsets.fromLTRB(14, 8, 8, 8),
                      child: Row(
                        children: [
                          Icon(
                            Icons.cloud_off,
                            size: 16,
                            color: colors.onTertiaryContainer,
                          ),
                          const SizedBox(width: 8),
                          Expanded(
                            child: Text(
                              _error == null
                                  ? '当前离线，正在显示上次缓存的页面'
                                  : '网络不可用，请检查连接后重试',
                              style: TextStyle(
                                fontSize: 12,
                                color: colors.onTertiaryContainer,
                              ),
                            ),
                          ),
                          TextButton(
                            onPressed: _reload,
                            child: const Text('重试'),
                          ),
                        ],
                      ),
                    ),
                  ),
                ),
              if (_error != null && !_tabs[_tabIndex].local)
                _buildError(context),
                  ],
                ),
              ),
            ],
          ),
        ),
        floatingActionButton: _tabIndex == 2 && Platform.isAndroid && !_tabs[_tabIndex].local
            ? FloatingActionButton.extended(
                onPressed: _openStemPage,
                icon: const Icon(Icons.graphic_eq),
                label: const Text('AI 分轨'),
              )
            : null,
        // 底部导航直接由站点配色驱动：站点切换风格后立即换成对应深色系，不依赖主题默认值。
        bottomNavigationBar: Platform.isMacOS
            ? null
            : ValueListenableBuilder<SitePalette>(
                valueListenable: sitePalette,
                builder: (context, palette, _) {
                  final baseTheme = Theme.of(context);
                  return Theme(
                    data: baseTheme.copyWith(
                      navigationBarTheme: NavigationBarThemeData(
                        height: 76,
                        elevation: 0,
                        backgroundColor: palette.surface,
                        indicatorColor: palette.accentDim,
                        surfaceTintColor: Colors.transparent,
                        labelTextStyle: WidgetStateProperty.resolveWith((states) {
                          final selected = states.contains(WidgetState.selected);
                          return TextStyle(
                            fontSize: 12,
                            fontWeight: selected ? FontWeight.w700 : FontWeight.w500,
                            color: selected ? palette.accent : palette.muted,
                          );
                        }),
                        iconTheme: WidgetStateProperty.resolveWith((states) {
                          final selected = states.contains(WidgetState.selected);
                          return IconThemeData(
                            size: 24,
                            color: selected ? palette.accentInk : palette.muted,
                          );
                        }),
                      ),
                    ),
                    child: NavigationBar(
                      height: 76,
                      elevation: 0,
                      backgroundColor: palette.surface,
                      indicatorColor: palette.accentDim,
                      selectedIndex: _tabIndex,
                      onDestinationSelected: _selectTab,
                      labelBehavior: NavigationDestinationLabelBehavior.alwaysShow,
                      destinations: [
                        for (final tab in _tabs)
                          NavigationDestination(icon: Icon(tab.icon), label: tab.label),
                      ],
                    ),
                  );
                },
              ),
      ),
    );
  }

  Widget _buildError(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    return ColoredBox(
      color: theme.scaffoldBackgroundColor,
      child: Center(
        child: Padding(
          padding: const EdgeInsets.all(32),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(Icons.cloud_off, size: 56, color: colors.error),
              const SizedBox(height: 16),
              Text('无法加载页面', style: theme.textTheme.titleMedium),
              const SizedBox(height: 8),
              Text(
                '$_error\n请检查网络后重试',
                textAlign: TextAlign.center,
                style: TextStyle(color: colors.onSurfaceVariant, fontSize: 12),
              ),
              const SizedBox(height: 20),
              FilledButton.icon(
                onPressed: _reload,
                icon: const Icon(Icons.refresh),
                label: const Text('重试'),
              ),
              TextButton(
                onPressed: () => _selectTab(0),
                child: const Text('返回文章'),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

/// 「我的」本地页面：账号、通知、通用设置与服务信息。
class _MineView extends StatelessWidget {
  const _MineView({
    required this.userName,
    required this.avatar,
    required this.profileUrl,
    required this.onOpen,
    required this.onClearCache,
    required this.onLogout,
    required this.onOpenNotificationSettings,
    required this.onOpenLocalMusic,
    required this.onOpenMiniApps,
  });

  final String userName;
  final String avatar;
  final String profileUrl;
  final void Function(String path) onOpen;
  final Future<void> Function() onClearCache;
  final Future<void> Function() onLogout;
  final VoidCallback onOpenNotificationSettings;
  final VoidCallback onOpenLocalMusic;
  final VoidCallback onOpenMiniApps;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    final display = userName.isEmpty ? '未登录' : userName;
    final initial = avatar.isNotEmpty
        ? avatar.substring(0, 1)
        : (userName.isNotEmpty ? userName.substring(0, 1) : '静');

    return ListView(
      padding: const EdgeInsets.fromLTRB(16, 20, 16, 28),
      children: [
        Container(
          padding: const EdgeInsets.all(18),
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(22),
            gradient: LinearGradient(
              begin: Alignment.topLeft,
              end: Alignment.bottomRight,
              colors: [colors.primary, colors.tertiary],
            ),
          ),
          child: Row(
            children: [
              CircleAvatar(
                radius: 26,
                backgroundColor: colors.onPrimary.withValues(alpha: 0.18),
                child: Text(
                  initial,
                  style: TextStyle(
                    fontSize: 20,
                    fontWeight: FontWeight.w700,
                    color: colors.onPrimary,
                  ),
                ),
              ),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      display,
                      style: TextStyle(
                        fontSize: 17,
                        fontWeight: FontWeight.w700,
                        color: colors.onPrimary,
                      ),
                    ),
                    const SizedBox(height: 2),
                    Text(
                      userName.isEmpty ? '登录后可同步个人资料' : '静水空间',
                      style: TextStyle(
                        fontSize: 12,
                        color: colors.onPrimary.withValues(alpha: 0.8),
                      ),
                    ),
                  ],
                ),
              ),
              FilledButton.tonal(
                onPressed: () =>
                    onOpen(profileUrl.isNotEmpty ? profileUrl : '/Login'),
                child: Text(userName.isEmpty ? '登录' : '主页'),
              ),
            ],
          ),
        ),
        const SizedBox(height: 20),
        Row(children: [
          Expanded(child: _quickAction(context, Icons.widgets_rounded, '小程序', '发现一点新鲜', onOpenMiniApps)),
          const SizedBox(width: 12),
          Expanded(child: _quickAction(context, Icons.library_music_rounded, '本地音乐', '你的随身曲库', onOpenLocalMusic)),
        ]),
        const SizedBox(height: 24),
        _sectionTitle(context, '账号'),
        _card(children: [
          _tile(
            context,
            icon: Icons.person_outline,
            title: '个人主页',
            subtitle: '查看公开资料与内容',
            onTap: () => onOpen(profileUrl.isNotEmpty ? profileUrl : '/Login'),
          ),
          _tile(
            context,
            icon: Icons.lock_outline,
            title: '修改密码',
            subtitle: '在网页端安全修改',
            onTap: () => onOpen('/Account'),
          ),
          _tile(
            context,
            icon: Icons.dashboard_customize_outlined,
            title: '我的网页',
            subtitle: '管理个人页面与素材',
            onTap: () => onOpen('/Mine'),
          ),
          if (userName.isNotEmpty)
            _tile(
              context,
              icon: Icons.logout,
              title: '退出登录',
              subtitle: '清除本机登录状态',
              onTap: () => onLogout(),
            ),
        ]),
        const SizedBox(height: 18),
        _sectionTitle(context, '通知'),
        _card(children: [
          _tile(
            context,
            icon: Icons.notifications_outlined,
            title: '通知设置',
            subtitle: '接收通知、提示音与震动',
            onTap: onOpenNotificationSettings,
          ),
        ]),
        const SizedBox(height: 18),
        _sectionTitle(context, '音乐'),
        _card(children: [
          _tile(
            context,
            icon: Icons.library_music_outlined,
            title: '本地音乐',
            subtitle: '播放本机歌曲、后台 AI 分轨与试听',
            onTap: onOpenLocalMusic,
          ),
        ]),
        const SizedBox(height: 18),
        _sectionTitle(context, '通用'),
        _card(children: [
          if (Platform.isAndroid)
            _tile(
              context,
              icon: Icons.pets_outlined,
              title: '桌宠',
              subtitle: '悬浮窗授权、添加与管理桌宠',
              onTap: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const PetPage())),
            ),
          _tile(
            context,
            icon: Icons.cleaning_services_outlined,
            title: '清除缓存',
            subtitle: '清理网页缓存与本地存储',
            onTap: () => onClearCache(),
          ),
          _tile(
            context,
            icon: Icons.info_outline,
            title: '关于',
            subtitle: '版本与说明',
            onTap: () => _showAbout(context),
          ),
          _tile(
            context,
            icon: Icons.privacy_tip_outlined,
            title: '隐私',
            subtitle: '我们如何处理你的数据',
            onTap: () => _showPrivacy(context),
          ),
        ]),
        const SizedBox(height: 22),
        Center(
          child: Text(
            '静水空间客户端 v1.8.0',
            style: TextStyle(fontSize: 11, color: colors.outline),
          ),
        ),
      ],
    );
  }

  Widget _quickAction(BuildContext context, IconData icon, String title,
      String subtitle, VoidCallback onTap) {
    final colors = Theme.of(context).colorScheme;
    return Card(margin: EdgeInsets.zero, clipBehavior: Clip.antiAlias,
      child: InkWell(onTap: onTap, child: Padding(
        padding: const EdgeInsets.all(18), child: Column(
          crossAxisAlignment: CrossAxisAlignment.start, children: [
            Icon(icon, color: colors.primary, size: 28),
            const SizedBox(height: 14),
            Text(title, style: const TextStyle(fontWeight: FontWeight.w800)),
            const SizedBox(height: 4),
            Text(subtitle, style: TextStyle(fontSize: 11, color: colors.onSurfaceVariant)),
          ]))));
  }

  Widget _sectionTitle(BuildContext context, String text) {
    return Padding(
      padding: const EdgeInsets.only(left: 6, bottom: 8),
      child: Text(
        text,
        style: TextStyle(
          fontSize: 12,
          fontWeight: FontWeight.w700,
          letterSpacing: 1,
          color: Theme.of(context).colorScheme.outline,
        ),
      ),
    );
  }

  Widget _card({required List<Widget> children}) {
    return Card(
      elevation: 0,
      margin: EdgeInsets.zero,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(18)),
      clipBehavior: Clip.antiAlias,
      child: Column(children: children),
    );
  }

  Widget _tile(
    BuildContext context, {
    required IconData icon,
    required String title,
    required String subtitle,
    required VoidCallback onTap,
  }) {
    return ListTile(
      leading: Icon(icon),
      title: Text(title),
      subtitle: Text(subtitle),
      trailing: const Icon(Icons.chevron_right, size: 20),
      onTap: onTap,
    );
  }

  void _showAbout(BuildContext context) {
    showDialog<void>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('关于'),
        content: const Text(
          '静水空间客户端 v1.8.0\n\n'
          '基于 Flutter 与 InAppWebView 构建，用于访问 jsspace.xyz 站点。\n'
          '支持文章、视频浏览与系统通知。',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('知道了'),
          ),
        ],
      ),
    );
  }

  void _showPrivacy(BuildContext context) {
    showDialog<void>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('隐私'),
        content: const Text(
          '客户端不收集任何额外个人信息。\n\n'
          '登录状态与站点缓存仅保存在本机，不会上传到第三方。\n'
          '通知内容由站点页面生成，仅在本机展示。',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('知道了'),
          ),
        ],
      ),
    );
  }
}
