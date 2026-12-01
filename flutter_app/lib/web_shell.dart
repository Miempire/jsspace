import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:url_launcher/url_launcher.dart';

import 'downloads.dart';

/// 站点入口，可在构建时用 --dart-define=JSSPACE_SERVER_URL=... 覆盖。
const String kServerUrl = String.fromEnvironment(
  'JSSPACE_SERVER_URL',
  defaultValue: 'https://jsspace.xyz:8443',
);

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
  bool _canGoBack = false;

  late final Uri _home = Uri.parse(kServerUrl);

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

  Future<void> _syncHistory() async {
    final controller = _controller;
    if (controller == null) return;
    final canBack = await controller.canGoBack();
    if (mounted && canBack != _canGoBack) {
      setState(() => _canGoBack = canBack);
    }
  }

  Future<void> _reload() async {
    setState(() => _error = null);
    await _controller?.reload();
  }

  Future<void> _goHome() async {
    setState(() => _error = null);
    await _controller?.loadUrl(urlRequest: URLRequest(url: WebUri(kServerUrl)));
  }

  Future<bool> _handleBack() async {
    final controller = _controller;
    if (controller != null && await controller.canGoBack()) {
      await controller.goBack();
      return true;
    }
    return false;
  }

  Future<void> _openInBrowser() async {
    final current = await _controller?.getUrl();
    final target = current ?? WebUri(kServerUrl);
    await launchUrl(Uri.parse(target.toString()), mode: LaunchMode.externalApplication);
  }

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    final progressValue =
        _progress > 0 && _progress < 1 ? _progress : null;

    return PopScope(
      canPop: false,
      onPopInvokedWithResult: (didPop, result) async {
        if (didPop) return;
        final handled = await _handleBack();
        if (!handled) {
          await SystemNavigator.pop();
        }
      },
      child: Scaffold(
        appBar: AppBar(
          titleSpacing: 12,
          title: Row(
            children: [
              Icon(Icons.water_drop_outlined, size: 20, color: colors.primary),
              const SizedBox(width: 8),
              const Text('静水空间'),
            ],
          ),
          actions: [
            IconButton(
              tooltip: '后退',
              onPressed: _canGoBack ? () => _controller?.goBack() : null,
              icon: const Icon(Icons.arrow_back_ios_new, size: 20),
            ),
            IconButton(
              tooltip: '刷新',
              onPressed: _reload,
              icon: const Icon(Icons.refresh),
            ),
            IconButton(
              tooltip: '主页',
              onPressed: _goHome,
              icon: const Icon(Icons.home_outlined),
            ),
            PopupMenuButton<String>(
              tooltip: '更多',
              onSelected: (value) {
                if (value == 'browser') {
                  _openInBrowser();
                }
              },
              itemBuilder: (context) => const [
                PopupMenuItem<String>(
                  value: 'browser',
                  child: ListTile(
                    dense: true,
                    contentPadding: EdgeInsets.zero,
                    leading: Icon(Icons.open_in_browser),
                    title: Text('在浏览器中打开'),
                  ),
                ),
              ],
            ),
          ],
          bottom: PreferredSize(
            preferredSize: const Size.fromHeight(2),
            child: _loading
                ? LinearProgressIndicator(value: progressValue, minHeight: 2)
                : const SizedBox(height: 2),
          ),
        ),
        body: Stack(
          children: [
            InAppWebView(
              initialSettings: _settings,
              initialUrlRequest: URLRequest(url: WebUri(kServerUrl)),
              onWebViewCreated: (controller) {
                _controller = controller;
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
                await _syncHistory();
              },
              onReceivedError: (controller, request, error) {
                if (request.isForMainFrame != true || !mounted) return;
                setState(() {
                  _loading = false;
                  _error = '${error.description}';
                });
              },
              onUpdateVisitedHistory: (controller, url, isReload) {
                _syncHistory();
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
                if (scheme == 'http' || scheme == 'https') {
                  // 站点内部（含服务器后台动态添加的页面）继续在壳内打开。
                  if (uri.host == _home.host) {
                    return NavigationActionPolicy.ALLOW;
                  }
                  await launchUrl(uri, mode: LaunchMode.externalApplication);
                  return NavigationActionPolicy.CANCEL;
                }
                // tel: / mailto: / 自定义协议交给系统处理。
                await launchUrl(uri, mode: LaunchMode.externalApplication);
                return NavigationActionPolicy.CANCEL;
              },
            ),
            if (_error != null) _buildError(context),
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
                onPressed: _goHome,
                child: const Text('返回首页'),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
