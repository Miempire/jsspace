import 'dart:async';
import 'dart:collection';
import 'dart:convert';
import 'dart:io';
import 'dart:math';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'config.dart';
import 'miniapp_model.dart';

/// An independent WebView. Android injects a token-bound window.cefQuery bridge
/// only for the developer sport miniapp (sport.http / sport.pickGpx); shell
/// scripts, downloads, external navigation and permission grants stay disabled.
class MiniAppRunner extends StatefulWidget {
  const MiniAppRunner({super.key, required this.app});
  final MiniApp app;
  @override
  State<MiniAppRunner> createState() => _MiniAppRunnerState();
}

class _MiniAppRunnerState extends State<MiniAppRunner> with WidgetsBindingObserver {
  static const MethodChannel _sportChannel = MethodChannel('jsspace/sport');
  static const Set<String> _sportHttpHosts = {
    'run.gxapp.iydsj.com',
    'discovery.gxapp.iydsj.com',
    'gcaptcha4.geetest.com',
    'static.geetest.com',
    'restapi.amap.com',
  };

  InAppWebViewController? _controller;
  late final MiniAppUrlPolicy _policy;
  late final String _sportBridgeToken = _newSportBridgeToken();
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

  static String _newSportBridgeToken() {
    final random = Random.secure();
    return List<int>.generate(16, (_) => random.nextInt(256))
        .map((b) => b.toRadixString(16).padLeft(2, '0')).join();
  }

  String get _cefQueryScript {
    final token = jsonEncode(_sportBridgeToken);
    return '''
(function () {
  if (typeof window.cefQuery === 'function') return;
  var token = $token;
  window.cefQuery = function (query) {
    try {
      if (!query || typeof query.request !== 'string') {
        if (query && typeof query.onFailure === 'function') query.onFailure(-1, 'invalid request');
        return;
      }
      var bridge = window.flutter_inappwebview;
      if (!bridge || typeof bridge.callHandler !== 'function') {
        if (typeof query.onFailure === 'function') query.onFailure(-1, 'native bridge unavailable');
        return;
      }
      Promise.resolve(bridge.callHandler('jsspaceCefQuery', query.request, token)).then(
        function (raw) {
          if (typeof query.onSuccess === 'function') {
            query.onSuccess(typeof raw === 'string' ? raw : JSON.stringify(raw));
          }
        },
        function (error) {
          if (typeof query.onFailure === 'function') query.onFailure(-1, String(error || ''));
        }
      );
    } catch (error) {
      try {
        if (query && typeof query.onFailure === 'function') query.onFailure(-1, String(error || ''));
      } catch (_) {}
    }
  };
})();
''';
  }

  Future<bool> _sportPageAllowed(InAppWebViewController controller) async {
    final launch = _launch;
    if (launch == null) return false;
    final current = await controller.getUrl();
    if (current == null) return false;
    final uri = Uri.tryParse(current.toString());
    if (uri == null) return false;
    return _policy.allows(uri) && uri.path == launch.path;
  }

  Future<Map<String, dynamic>> _handleSportQuery(
      InAppWebViewController controller, String requestText) async {
    try {
      if (!Platform.isAndroid || !widget.app.id.startsWith('dev-')) {
        return {'error': 'unsupported_method'};
      }
      if (!await _sportPageAllowed(controller)) {
        return {'error': 'unsupported_method'};
      }
      final decoded = jsonDecode(requestText);
      if (decoded is! Map) return {'error': 'unsupported_method'};
      final payload = Map<String, dynamic>.from(decoded);
      if (payload['__jsspace'] != 'mini.sport') {
        return {'error': 'unsupported_method'};
      }
      final method = payload['method']?.toString() ?? '';
      final paramsValue = payload['params'];
      final params = paramsValue is Map
          ? Map<String, dynamic>.from(paramsValue)
          : <String, dynamic>{};
      if (method == 'capabilities') {
        return {'version': 1, 'pickGpx': true, 'http': true};
      }
      if (method == 'pickGpx') return await _pickGpx();
      if (method == 'http') return await _performSportHttp(params);
      return {'error': 'unsupported_method'};
    } catch (_) {
      return {'error': 'sport_failed'};
    }
  }

  Future<Map<String, dynamic>> _pickGpx() async {
    if (!Platform.isAndroid) return {'error': 'unsupported_method'};
    try {
      final result = await _sportChannel.invokeMethod<dynamic>('pickGpx');
      if (result is Map) return Map<String, dynamic>.from(result);
      return {'error': 'read_failed'};
    } on PlatformException catch (e) {
      if (e.code == 'busy') return {'error': 'busy'};
      if (e.code == 'cancelled') return {'error': 'cancelled'};
      return {'error': 'read_failed'};
    } on MissingPluginException {
      return {'error': 'unsupported_method'};
    }
  }

  Future<Map<String, dynamic>> _performSportHttp(Map<String, dynamic> params) async {
    final rawUrl = params['url']?.toString() ?? '';
    final uri = Uri.tryParse(rawUrl);
    if (uri == null || uri.scheme.toLowerCase() != 'https' ||
        !_sportHttpHosts.contains(uri.host.toLowerCase())) {
      return {'error': 'http_blocked'};
    }
    final method = (params['method']?.toString() ?? 'GET').toUpperCase();
    if (method != 'GET' && method != 'POST') return {'error': 'http_failed'};
    final bodyText = params['body']?.toString() ?? '';
    final bodyBytes = utf8.encode(bodyText);
    if (bodyBytes.length > 2 * 1024 * 1024) return {'error': 'http_too_large'};
    final headers = <String, String>{};
    final rawHeaders = params['headers'];
    if (rawHeaders is Map) {
      if (rawHeaders.length > 64) return {'error': 'http_failed'};
      for (final entry in rawHeaders.entries) {
        final name = entry.key.toString().trim();
        final value = entry.value.toString();
        if (name.isEmpty || name.contains('\r') || name.contains('\n') ||
            value.contains('\r') || value.contains('\n')) {
          return {'error': 'http_failed'};
        }
        final lower = name.toLowerCase();
        if (lower == 'host' || lower == 'content-length' ||
            lower == 'connection' || lower == 'transfer-encoding') {
          continue;
        }
        headers[name] = value;
      }
    }
    final client = HttpClient();
    client.connectionTimeout = const Duration(seconds: 12);
    try {
      final request = await client.openUrl(method, uri).timeout(const Duration(seconds: 20));
      headers.forEach((name, value) {
        try { request.headers.set(name, value, preserveHeaderCase: true); } catch (_) {}
      });
      if (method == 'POST') request.add(bodyBytes);
      final response = await request.close().timeout(const Duration(seconds: 25));
      const maxBytes = 4 * 1024 * 1024;
      if (response.contentLength > maxBytes) {
        await response.drain();
        return {'error': 'http_too_large'};
      }
      final bytes = <int>[];
      await for (final chunk in response.timeout(const Duration(seconds: 25))) {
        bytes.addAll(chunk);
        if (bytes.length > maxBytes) return {'error': 'http_too_large'};
      }
      final contentType = response.headers.contentType?.toString() ?? '';
      final result = <String, dynamic>{
        'status': response.statusCode,
        'contentType': contentType,
      };
      final lowerType = contentType.toLowerCase();
      if (lowerType.startsWith('image/') || lowerType.contains('octet-stream')) {
        result['base64'] = base64Encode(bytes);
      } else {
        result['body'] = utf8.decode(bytes, allowMalformed: true);
      }
      return result;
    } on TimeoutException {
      return {'error': 'http_timeout'};
    } catch (_) {
      return {'error': 'http_failed'};
    } finally {
      client.close(force: true);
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
              initialUserScripts: UnmodifiableListView<UserScript>(
                Platform.isAndroid
                  ? <UserScript>[
                      UserScript(
                        source: _cefQueryScript,
                        injectionTime: UserScriptInjectionTime.AT_DOCUMENT_START,
                        forMainFrameOnly: true,
                      ),
                    ]
                  : const <UserScript>[],
              ),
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
              onWebViewCreated: (controller) {
                _controller = controller;
                if (Platform.isAndroid) {
                  controller.addJavaScriptHandler(
                    handlerName: 'jsspaceCefQuery',
                    callback: (args) async {
                      if (args.length < 2 || args[1]?.toString() != _sportBridgeToken) {
                        return jsonEncode({'error': 'unsupported_method'});
                      }
                      final request = args.isNotEmpty ? args.first?.toString() ?? '' : '';
                      return jsonEncode(await _handleSportQuery(controller, request));
                    },
                  );
                }
              },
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
