import 'dart:convert';
import 'dart:io';
import 'dart:ui';

import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';
import 'package:workmanager/workmanager.dart';

import 'android_keepalive.dart';
import 'notifications.dart';
import 'web_shell.dart' show kServerUrl;

/// Android 后台推送：定期从服务器拉取推送内容池中属于当前账号的条目，
/// 通过系统通知展示后回执。登录态复用 WebView 中的会话 Cookie。
class PushBackground {
  PushBackground._();

  static const String taskName = 'jsspacePush';
  static const String taskUniqueName = 'jsspace-push';
  static const String cookieKey = 'jsspace_auth_cookie';

  /// 在 main() 中调用：注册 15 分钟一次的周期任务。
  static Future<void> init() async {
    if (!Platform.isAndroid) {
      return;
    }
    try {
      await Workmanager().initialize(callbackDispatcher);
      await Workmanager().registerPeriodicTask(
        taskUniqueName,
        taskName,
        frequency: const Duration(minutes: 15),
        existingWorkPolicy: ExistingPeriodicWorkPolicy.update,
        constraints: Constraints(networkType: NetworkType.connected),
      );
    } catch (_) {
      // 后台任务注册失败不应影响应用启动。
    }
  }

  /// 读取当前登录 Cookie：优先取 WebView 会话，其次使用后台保存的副本。
  static Future<String> currentCookie() async {
    if (!Platform.isAndroid) {
      return '';
    }
    try {
      final cookies =
          await CookieManager.instance().getCookies(url: WebUri(kServerUrl));
      for (final cookie in cookies) {
        if (cookie.name == 'bc_auth' && cookie.value.isNotEmpty) {
          return 'bc_auth=${cookie.value}';
        }
      }
    } catch (_) {}
    final prefs = await SharedPreferences.getInstance();
    return prefs.getString(cookieKey) ?? '';
  }

  /// 应用在前台时主动拉取一次，返回本次展示的通知数量。
  static Future<int> pullNow() async {
    if (!Platform.isAndroid) {
      return 0;
    }
    final cookie = await currentCookie();
    if (cookie.isEmpty) {
      return 0;
    }
    return _pullAndNotify(cookie);
  }

  /// 从前台 WebView 读取登录 Cookie 并保存，供后台隔离区携带。
  static Future<void> syncAuthCookie() async {
    if (!Platform.isAndroid) {
      return;
    }
    try {
      final cookies =
          await CookieManager.instance().getCookies(url: WebUri(kServerUrl));
      String? value;
      for (final cookie in cookies) {
        if (cookie.name == 'bc_auth') {
          value = cookie.value;
          break;
        }
      }
      final prefs = await SharedPreferences.getInstance();
      if (value == null || value.isEmpty) {
        await prefs.remove(cookieKey);
      } else {
        await prefs.setString(cookieKey, 'bc_auth=$value');
      }
    } catch (_) {
      // 未登录或 Cookie 不可读时保持静默。
    }
    await syncKeepAlive();
  }

  /// 根据登录态与通知开关启停 Android 前台保活服务。
  static Future<void> syncKeepAlive() async {
    if (!Platform.isAndroid) {
      return;
    }
    final prefs = await SharedPreferences.getInstance();
    final enabled = prefs.getBool(NotificationPrefs.enabledKey) ?? true;
    final cookie = prefs.getString(cookieKey) ?? '';
    if (enabled && cookie.isNotEmpty) {
      await AndroidKeepAlive.start(kServerUrl);
    } else {
      await AndroidKeepAlive.stop();
    }
  }
}

@pragma('vm:entry-point')
void callbackDispatcher() {
  Workmanager().executeTask((task, inputData) async {
    if (task != PushBackground.taskName) {
      return true;
    }
    DartPluginRegistrant.ensureInitialized();
    try {
      final prefs = await SharedPreferences.getInstance();
      final cookie = prefs.getString(PushBackground.cookieKey) ?? '';
      if (cookie.isNotEmpty) {
        await _pullAndNotify(cookie);
      }
    } catch (_) {
      // 网络或服务端异常时保留任务，等待下一次周期。
    }
    return true;
  });
}

Future<int> _pullAndNotify(String cookie) async {
  final client = http.Client();
  try {
    final pending = await client
        .get(
          Uri.parse('$kServerUrl/api/push/pending'),
          headers: {
            HttpHeaders.cookieHeader: cookie,
            HttpHeaders.acceptHeader: 'application/json',
          },
        )
        .timeout(const Duration(seconds: 20));

    if (pending.statusCode == HttpStatus.unauthorized
        || pending.statusCode == HttpStatus.forbidden) {
      // 登录态失效，停止后台提醒，等下次打开应用重新同步。
      final prefs = await SharedPreferences.getInstance();
      await prefs.remove(PushBackground.cookieKey);
      return 0;
    }
    if (pending.statusCode != HttpStatus.ok) {
      return 0;
    }
    final contentType = pending.headers[HttpHeaders.contentTypeHeader] ?? '';
    if (!contentType.contains('application/json')) {
      // 未登录时接口会重定向到登录页，避免把 HTML 当 JSON 解析。
      return 0;
    }

    final data = jsonDecode(utf8.decode(pending.bodyBytes));
    final items = data is Map ? data['items'] : null;
    if (items is! List || items.isEmpty) {
      return 0;
    }

    await AppNotifications.initBackground();
    final acked = <String>[];
    var shown = 0;
    for (final raw in items) {
      if (raw is! Map) {
        continue;
      }
      final item = Map<String, dynamic>.from(raw);
      final id = (item['id'] ?? '').toString();
      final title = (item['title'] ?? '').toString();
      if (title.isEmpty) {
        continue;
      }
      final displayed = await AppNotifications.handle({
        'title': title,
        'body': (item['body'] ?? '').toString(),
        'url': (item['url'] ?? '').toString(),
        'type': (item['type'] ?? 'message').toString(),
        'tag': id.isEmpty ? null : id,
      });
      if (!displayed) {
        // 用户关掉了通知：不展示也不回执，等重新开启后再提醒。
        return 0;
      }
      shown++;
      if (id.isNotEmpty) {
        acked.add(id);
      }
    }

    if (acked.isEmpty) {
      return shown;
    }
    await client
        .post(
          Uri.parse('$kServerUrl/api/push/ack'),
          headers: {
            HttpHeaders.cookieHeader: cookie,
            HttpHeaders.contentTypeHeader: 'application/json',
          },
          body: jsonEncode({'ids': acked}),
        )
        .timeout(const Duration(seconds: 15));
    return shown;
  } finally {
    client.close();
  }
}
