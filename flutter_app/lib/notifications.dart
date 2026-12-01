import 'dart:convert';

import 'package:flutter_local_notifications/flutter_local_notifications.dart';

/// 客户端系统通知入口：网页通过 `window.jsSpaceNotify({...})` 调用。
class AppNotifications {
  AppNotifications._();

  static final FlutterLocalNotificationsPlugin _plugin =
      FlutterLocalNotificationsPlugin();

  static void Function(String url)? _onOpenUrl;
  static int _seq = 0;

  /// 初始化通知通道与权限，并注册点击回调。
  static Future<void> init({void Function(String url)? onOpenUrl}) async {
    _onOpenUrl = onOpenUrl;

    const android = AndroidInitializationSettings('@mipmap/ic_launcher');
    const macOS = DarwinInitializationSettings(
      requestAlertPermission: true,
      requestBadgePermission: true,
      requestSoundPermission: true,
    );

    await _plugin.initialize(
      const InitializationSettings(android: android, macOS: macOS),
      onDidReceiveNotificationResponse: (response) {
        final payload = response.payload;
        if (payload != null && payload.isNotEmpty) {
          _onOpenUrl?.call(payload);
        }
      },
    );

    final androidImpl = _plugin.resolvePlatformSpecificImplementation<
        AndroidFlutterLocalNotificationsPlugin>();
    await androidImpl?.requestNotificationsPermission();

    final macOSImpl = _plugin.resolvePlatformSpecificImplementation<
        MacOSFlutterLocalNotificationsPlugin>();
    await macOSImpl?.requestPermissions(alert: true, badge: true, sound: true);
  }

  /// 处理网页传来的通知请求，支持 JSON 字符串或 Map。
  ///
  /// 字段：title / body / url / type / tag
  static Future<void> handle(Object? payload) async {
    Map<String, dynamic> data;
    if (payload is String) {
      try {
        data = jsonDecode(payload) as Map<String, dynamic>;
      } catch (_) {
        data = <String, dynamic>{'title': '静水空间', 'body': payload};
      }
    } else if (payload is Map) {
      data = Map<String, dynamic>.from(payload);
    } else {
      return;
    }

    final title = (data['title'] ?? '静水空间').toString();
    final body = (data['body'] ?? '').toString();
    final url = (data['url'] ?? '').toString();
    final type = (data['type'] ?? 'message').toString();
    final tag = data['tag'];
    final id = tag == null ? (_seq++ & 0x7fffffff) : tag.toString().hashCode & 0x7fffffff;

    final details = NotificationDetails(
      android: AndroidNotificationDetails(
        'jsspace_$type',
        _channelName(type),
        channelDescription: '静水空间 $type 通知',
        importance: Importance.high,
        priority: Priority.high,
        styleInformation:
            body.isEmpty ? null : BigTextStyleInformation(body),
      ),
      macOS: const DarwinNotificationDetails(),
    );

    await _plugin.show(
      id,
      title,
      body.isEmpty ? null : body,
      details,
      payload: url.isEmpty ? null : url,
    );
  }

  static String _channelName(String type) {
    switch (type) {
      case 'news':
        return '新闻通知';
      case 'comment':
        return '评论通知';
      case 'schedule':
        return '课程提醒';
      default:
        return '消息通知';
    }
  }
}
