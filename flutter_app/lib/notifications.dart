import 'dart:convert';
import 'dart:io' show Platform;

import 'package:flutter_local_notifications/flutter_local_notifications.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// 通知偏好：由「我的 → 通知设置」页面写入，系统通知展示时读取。
class NotificationPrefs {
  NotificationPrefs._();

  static const String enabledKey = 'notify_enabled';
  static const String soundKey = 'notify_sound';
  static const String vibrateKey = 'notify_vibrate';

  static Future<bool> enabled() async =>
      (await SharedPreferences.getInstance()).getBool(enabledKey) ?? true;

  static Future<bool> sound() async =>
      (await SharedPreferences.getInstance()).getBool(soundKey) ?? true;

  static Future<bool> vibrate() async =>
      (await SharedPreferences.getInstance()).getBool(vibrateKey) ?? true;
}

/// 客户端系统通知入口：网页通过 `window.jsSpaceNotify({...})` 调用。
class AppNotifications {
  AppNotifications._();

  static final FlutterLocalNotificationsPlugin _plugin =
      FlutterLocalNotificationsPlugin();

  static void Function(String url)? _onOpenUrl;
  static int _seq = 0;
  static String? _launchPayload;
  static bool _initialized = false;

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
    _initialized = true;

    // 冷启动：应用由通知点击拉起时，取出通知携带的链接。
    try {
      final launch = await _plugin.getNotificationAppLaunchDetails();
      if (launch != null && launch.didNotificationLaunchApp) {
        _launchPayload = launch.notificationResponse?.payload;
      }
    } catch (_) {}

    final androidImpl = _plugin.resolvePlatformSpecificImplementation<
        AndroidFlutterLocalNotificationsPlugin>();
    await androidImpl?.requestNotificationsPermission();

    final macOSImpl = _plugin.resolvePlatformSpecificImplementation<
        MacOSFlutterLocalNotificationsPlugin>();
    await macOSImpl?.requestPermissions(alert: true, badge: true, sound: true);

    final payload = takeLaunchUrl();
    if (payload != null) {
      _onOpenUrl?.call(payload);
    }
  }

  /// 当前系统是否允许本应用展示通知（仅 Android 可判断）。
  static Future<bool?> notificationsEnabled() async {
    if (!Platform.isAndroid) {
      return null;
    }
    try {
      final impl = _plugin.resolvePlatformSpecificImplementation<
          AndroidFlutterLocalNotificationsPlugin>();
      return await impl?.areNotificationsEnabled();
    } catch (_) {
      return null;
    }
  }

  /// 后台隔离区初始化：只建立通知通道，不请求权限、不注册回调。
  static Future<void> initBackground() async {
    if (_initialized) {
      return;
    }
    const android = AndroidInitializationSettings('@mipmap/ic_launcher');
    await _plugin.initialize(const InitializationSettings(android: android));
    _initialized = true;
  }

  /// 取出冷启动通知携带的链接；读取后清空。
  static String? takeLaunchUrl() {
    final value = _launchPayload;
    _launchPayload = null;
    return value;
  }

  /// 处理网页传来的通知请求，支持 JSON 字符串或 Map。
  ///
  /// 字段：title / body / url / type / tag；返回是否真正展示。
  static Future<bool> handle(Object? payload) async {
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
      return false;
    }

    final title = (data['title'] ?? '静水空间').toString();
    final body = (data['body'] ?? '').toString();
    final url = (data['url'] ?? '').toString();
    final type = (data['type'] ?? 'message').toString();
    final tag = data['tag'];
    final id = tag == null ? (_seq++ & 0x7fffffff) : tag.toString().hashCode & 0x7fffffff;

    if (!await NotificationPrefs.enabled()) {
      return false;
    }
    final sound = await NotificationPrefs.sound();
    final vibrate = await NotificationPrefs.vibrate();

    final details = NotificationDetails(
      android: AndroidNotificationDetails(
        'jsspace_$type',
        _channelName(type),
        channelDescription: '静水空间 $type 通知',
        importance: Importance.high,
        priority: Priority.high,
        playSound: sound,
        enableVibration: vibrate,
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
    return true;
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
