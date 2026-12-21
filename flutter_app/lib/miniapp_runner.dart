import 'dart:async';
import 'dart:io';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'config.dart';
import 'miniapp_model.dart';

/// An independent WebView: no shell user scripts, native JS handlers, downloads,
/// external intents or permission grants are installed in this route.
class MiniAppRunner extends StatefulWidget {
  const MiniAppRunner({super.key, required this.app});
  final MiniApp app;
  @override
  State<MiniAppRunner> createState() => _MiniAppRunnerState();
}

class _MiniAppRunnerState extends State<MiniAppRunner> with WidgetsBindingObserver {
  InAppWebViewController? _controller;
  late final MiniAppUrlPolicy _policy;
  Uri? _launch;
  double _progress = 0;
  String? _error;
  Timer? _timeout;
  bool _closing = false;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    _policy = MiniAppUrlPolicy(Uri.parse(kServerUrl), widget.app.id);
    _launch = _policy.resolveLaunch(widget.app.launchUrl);
    if (_launch == null) _error = '此小程序的启动地址未通过校验';
    if (widget.app.orientation != 'auto') {
      unawaited(SystemChrome.setPreferredOrientations(widget.app.orientation == 'landscape'
        ? [DeviceOrientation.landscapeLeft, DeviceOrientation.landscapeRight]
        : [DeviceOrientation.portraitUp]));
    }
  }

  void _fail(String message) {
    _timeout?.cancel();
    if (mounted) setState(() { _error = message; _progress = 1; });
  }

  Future<void> _reload() async {
    if (_launch == null) return;
    setState(() { _error = null; _progress = 0; });
    await _controller?.loadUrl(urlRequest: URLRequest(url: WebUri(_launch.toString())));
  }

  Future<void> _back() async {
    // Host navigation is pinned to one URL; back always leaves the isolated route.
    if (_closing || !mounted) return;
    _closing = true;
    final controller = _controller;
    if (controller != null) {
      try {
        await controller.evaluateJavascript(source: 'window.jsspaceMiniHost?.setActive(false);')
          .timeout(const Duration(seconds: 1));
        await controller.stopLoading().timeout(const Duration(seconds: 1));
      } catch (_) { /* Exit remains available even after renderer failure. */ }
    }
    if (mounted) {
      setState(() {});
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) Navigator.of(context).pop();
      });
    }
  }

  Future<void> _setActive(bool active) async {
    final controller = _controller;
    if (controller == null) return;
    // pause/resume are not implemented by every platform (notably macOS).
    // Native media suspension must never prevent the SDK lifecycle notification.
    final nativePauseSupported = Platform.isAndroid || Platform.isWindows;
    if (active && nativePauseSupported) {
      try { await controller.resume(); } catch (_) { /* Continue the JS hook. */ }
    }
    try {
      await controller.evaluateJavascript(
        source: 'window.jsspaceMiniHost?.setActive($active);');
    } catch (_) { /* The renderer may already have been disposed. */ }
    if (!active && nativePauseSupported) {
      try { await controller.pause(); } catch (_) { /* Platform view disposed. */ }
    }
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      unawaited(_setActive(true));
    } else if (state == AppLifecycleState.paused || state == AppLifecycleState.inactive) {
      unawaited(_setActive(false));
    }
  }

  @override
  void dispose() {
    _timeout?.cancel();
    WidgetsBinding.instance.removeObserver(this);
    _controller = null;
    unawaited(SystemChrome.setPreferredOrientations([]));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    return PopScope(
      canPop: _closing,
      onPopInvokedWithResult: (didPop, result) { if (!didPop) _back(); },
      child: Scaffold(
        appBar: AppBar(
          leading: IconButton(onPressed: _back, tooltip: '退出小程序', icon: const Icon(Icons.close)),
          title: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
            Text(widget.app.name, style: const TextStyle(fontSize: 17, fontWeight: FontWeight.w700)),
            Text('隔离运行 · ${widget.app.category == 'game' ? '轻游戏' : '实用工具'}',
              style: TextStyle(fontSize: 11, color: colors.onSurfaceVariant)),
          ]),
          actions: [IconButton(onPressed: _reload, tooltip: '重新加载', icon: const Icon(Icons.refresh))],
        ),
        body: SafeArea(child: Column(children: [
          if (_progress < 1 && _error == null) LinearProgressIndicator(value: _progress > 0 ? _progress : null, minHeight: 3),
          Expanded(child: Stack(children: [
            if (_launch != null) InAppWebView(
              initialUrlRequest: URLRequest(url: WebUri(_launch.toString())),
              initialSettings: InAppWebViewSettings(
                javaScriptEnabled: true, domStorageEnabled: true,
                useShouldOverrideUrlLoading: true, supportMultipleWindows: false,
                javaScriptCanOpenWindowsAutomatically: false,
                allowFileAccess: false, allowContentAccess: false,
                allowFileAccessFromFileURLs: false, allowUniversalAccessFromFileURLs: false,
                mediaPlaybackRequiresUserGesture: true, geolocationEnabled: false,
                mixedContentMode: MixedContentMode.MIXED_CONTENT_NEVER_ALLOW,
                useHybridComposition: true,
              ),
              onWebViewCreated: (controller) => _controller = controller,
              onCreateWindow: (controller, action) async => false,
              onPermissionRequest: (controller, request) async => PermissionResponse(
                resources: request.resources, action: PermissionResponseAction.DENY),
              onGeolocationPermissionsShowPrompt: (controller, origin) async =>
                GeolocationPermissionShowPromptResponse(origin: origin, allow: false, retain: false),
              shouldOverrideUrlLoading: (controller, action) async {
                // The iframe sandbox is the server's responsibility; never
                // promote an iframe URL into a privileged native shell.
                if (action.isForMainFrame == false) return NavigationActionPolicy.ALLOW;
                final uri = Uri.tryParse(action.request.url?.toString() ?? '');
                if (uri != null && _policy.isStore(uri)) {
                  unawaited(_back());
                  return NavigationActionPolicy.CANCEL;
                }
                if (uri != null && _policy.allows(uri)) return NavigationActionPolicy.ALLOW;
                _fail('页面尝试离开隔离运行环境。若登录已过期，请退出后在「我的」重新登录。');
                return NavigationActionPolicy.CANCEL;
              },
              onLoadStart: (controller, url) {
                final uri = Uri.tryParse(url?.toString() ?? '');
                if (uri == null || !_policy.allows(uri)) {
                  unawaited(controller.stopLoading());
                  _fail('启动被中止，请检查登录状态后重试');
                  return;
                }
                _timeout?.cancel();
                _timeout = Timer(const Duration(seconds: 30), () => _fail('加载超时，请检查网络后重试'));
                if (mounted) setState(() => _progress = 0);
              },
              onProgressChanged: (controller, progress) {
                if (mounted) setState(() => _progress = progress / 100);
              },
              onLoadStop: (controller, url) {
                _timeout?.cancel();
                if (mounted) setState(() => _progress = 1);
              },
              onReceivedError: (controller, request, error) {
                if (request.isForMainFrame == true) _fail('连接中断，请检查网络后重试');
              },
              onReceivedHttpError: (controller, request, response) {
                if (request.isForMainFrame == true) _fail(
                  response.statusCode == 401 || response.statusCode == 403
                    ? '登录已过期，请退出后在「我的」重新登录'
                    : '小程序暂时不可用（${response.statusCode}）');
              },
            ),
            if (_error != null) Positioned.fill(child: ColoredBox(color: colors.surface,
              child: Center(child: Padding(padding: const EdgeInsets.all(32), child: Column(
                mainAxisSize: MainAxisSize.min, children: [
                  Icon(Icons.shield_outlined, size: 56, color: colors.primary),
                  const SizedBox(height: 20),
                  Text(_error!, textAlign: TextAlign.center), const SizedBox(height: 20),
                  FilledButton.icon(onPressed: _reload, icon: const Icon(Icons.refresh), label: const Text('重新加载')),
                  TextButton(onPressed: _back, child: const Text('退出小程序')),
                ]))))),
          ])),
        ])),
      ),
    );
  }
}
