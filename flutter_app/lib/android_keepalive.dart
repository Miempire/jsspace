import 'dart:io' show Platform;

import 'package:flutter/services.dart';

/// Android 后台常驻服务桥接。
///
/// 原生前台服务按固定间隔拉取推送，应用退到后台后仍能及时收到提醒；
/// 同时负责把通知点击携带的站点链接回传给 Flutter。
class AndroidKeepAlive {
  AndroidKeepAlive._();

  static const MethodChannel _channel = MethodChannel('jsspace/keepalive');
  static void Function(String url)? _onOpenUrl;

  /// 注册通知点击回调，并读取冷启动时通知携带的链接。
  static Future<void> init({void Function(String url)? onOpenUrl}) async {
    if (!Platform.isAndroid) {
      return;
    }
    _onOpenUrl = onOpenUrl;
    _channel.setMethodCallHandler((call) async {
      if (call.method == 'openUrl') {
        final url = call.arguments as String? ?? '';
        if (url.isNotEmpty) {
          _onOpenUrl?.call(url);
        }
      }
      return null;
    });
    try {
      final url = await _channel.invokeMethod<String>('takePendingUrl');
      if (url != null && url.isNotEmpty) {
        _onOpenUrl?.call(url);
      }
    } catch (_) {}
  }

  /// 启动前台保活服务，[baseUrl] 为站点地址。
  static Future<void> start(String baseUrl) async {
    if (!Platform.isAndroid) {
      return;
    }
    try {
      await _channel.invokeMethod('start', {'baseUrl': baseUrl});
    } catch (_) {}
  }

  /// 停止前台保活服务（退出登录或关闭通知时调用）。
  static Future<void> stop() async {
    if (!Platform.isAndroid) {
      return;
    }
    try {
      await _channel.invokeMethod('stop');
    } catch (_) {}
  }
}
