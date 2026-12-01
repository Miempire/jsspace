import 'dart:collection';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:url_launcher/url_launcher.dart';

import 'downloads.dart';
import 'notifications.dart';

/// 站点入口，可在构建时用 --dart-define=JSSPACE_SERVER_URL=... 覆盖。
const String kServerUrl = String.fromEnvironment(
  'JSSPACE_SERVER_URL',
  defaultValue: 'https://jsspace.xyz:8443',
);

class _ShellTab {
  const _ShellTab(this.label, this.icon, this.path);

  final String label;
  final IconData icon;
  final String path;
}

/// 底部导航，覆盖站点的主要入口。
const List<_ShellTab> _tabs = <_ShellTab>[
  _ShellTab('首页', Icons.home_outlined, '/'),
  _ShellTab('文章', Icons.article_outlined, '/Posts'),
  _ShellTab('UML', Icons.account_tree_outlined, '/uml'),
  _ShellTab('资源', Icons.folder_outlined, '/Resources'),
  _ShellTab('我的', Icons.person_outline, '/mine'),
];

/// 隐藏站点自带的顶部导航与页脚，让界面保持原生客户端观感。
const String _hideChromeScript = r'''
(function () {
  var id = 'jsspace-app-shell';
  if (document.getElementById(id)) return;
  var style = document.createElement('style');
  style.id = id;
  style.textContent = [
    'header.topbar{display:none!important}',
    '.nav-backdrop,.nav-toggle{display:none!important}',
    'footer.footer{display:none!important}',
    'body{padding-top:0!important}',
    '.page,.main,.container{max-width:100%!important}'
  ].join('');
  document.documentElement.appendChild(style);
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
        window.flutter_inappwebview.callHandler('jsSpaceNotify', payload);
        return true;
      }
    } catch (e) {}
    return false;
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

class WebShell extends StatefulWidget {
  const WebShell({super.key});

  @override
  State<WebShell> createState() => _WebShellState();
}

class _WebShellState extends State<WebShell> {
  InAppWebViewController? _controller;
  double _progress = 0;
  bool _loading = true;
  String? _error;
  int _tabIndex = 0;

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
  );

  static final List<UserScript> _userScripts = <UserScript>[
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
  ];

  @override
  void initState() {
    super.initState();
    AppNotifications.init(onOpenUrl: (url) {
      final target = _base.resolve(url).toString();
      _controller?.loadUrl(urlRequest: URLRequest(url: WebUri(target)));
    });
  }

  String _urlFor(int index) => _base.resolve(_tabs[index].path).toString();

  Future<void> _selectTab(int index) async {
    if (index == _tabIndex) {
      await _controller?.reload();
      return;
    }
    setState(() {
      _tabIndex = index;
      _error = null;
    });
    await _controller?.loadUrl(
      urlRequest: URLRequest(url: WebUri(_urlFor(index))),
    );
  }

  void _syncTabFromUrl(WebUri? url) {
    if (url == null) return;
    final path = url.path.isEmpty ? '/' : url.path.toLowerCase();
    var next = 0;
    for (var i = 0; i < _tabs.length; i++) {
      final target = _tabs[i].path.toLowerCase();
      final matched = target == '/' ? path == '/' : path.startsWith(target);
      if (matched) {
        next = i;
        break;
      }
    }
    if (next != _tabIndex && mounted) {
      setState(() => _tabIndex = next);
    }
  }

  Future<void> _handleSystemBack() async {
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
    setState(() => _error = null);
    await _controller?.reload();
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
          child: Stack(
            children: [
              InAppWebView(
                initialSettings: _settings,
                initialUserScripts: UnmodifiableListView(_userScripts),
                initialUrlRequest: URLRequest(url: WebUri(_urlFor(0))),
                onWebViewCreated: (controller) {
                  _controller = controller;
                  controller.addJavaScriptHandler(
                    handlerName: 'jsSpaceNotify',
                    callback: (args) async {
                      if (args.isNotEmpty) {
                        await AppNotifications.handle(args.first);
                      }
                      return null;
                    },
                  );
                },
                onLoadStart: (controller, url) {
                  if (!mounted) return;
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
                  if (mounted) {
                    setState(() {
                      _loading = false;
                      _progress = 1;
                      _error = null;
                    });
                  }
                  await controller.evaluateJavascript(source: _hideChromeScript);
                  _syncTabFromUrl(url);
                },
                onReceivedError: (controller, request, error) {
                  if (request.isForMainFrame != true || !mounted) return;
                  setState(() {
                    _loading = false;
                    _error = '${error.description}';
                  });
                },
                onUpdateVisitedHistory: (controller, url, isReload) {
                  _syncTabFromUrl(url);
                },
                onDownloadStartRequest: (controller, request) {
                  JsDownload.start(
                    request.url.toString(),
                    request.suggestedFilename,
                  );
                },
                shouldOverrideUrlLoading: (controller, action) async {
                  final uri = action.request.url;
                  if (uri == null) return NavigationActionPolicy.ALLOW;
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
              if (_loading)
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
              if (_error != null) _buildError(context),
            ],
          ),
        ),
        bottomNavigationBar: NavigationBar(
          height: 62,
          selectedIndex: _tabIndex,
          onDestinationSelected: _selectTab,
          labelBehavior: NavigationDestinationLabelBehavior.alwaysShow,
          destinations: [
            for (final tab in _tabs)
              NavigationDestination(icon: Icon(tab.icon), label: tab.label),
          ],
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
                child: const Text('返回首页'),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
