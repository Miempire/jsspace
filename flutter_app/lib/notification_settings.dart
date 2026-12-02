import 'package:flutter/material.dart';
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

/// 通知设置页：控制是否接收通知，以及提示音与震动。
class NotificationSettingsPage extends StatefulWidget {
  const NotificationSettingsPage({super.key});

  @override
  State<NotificationSettingsPage> createState() =>
      _NotificationSettingsPageState();
}

class _NotificationSettingsPageState extends State<NotificationSettingsPage> {
  bool _loading = true;
  bool _enabled = true;
  bool _sound = true;
  bool _vibrate = true;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    final prefs = await SharedPreferences.getInstance();
    if (!mounted) return;
    setState(() {
      _enabled = prefs.getBool(NotificationPrefs.enabledKey) ?? true;
      _sound = prefs.getBool(NotificationPrefs.soundKey) ?? true;
      _vibrate = prefs.getBool(NotificationPrefs.vibrateKey) ?? true;
      _loading = false;
    });
  }

  Future<void> _update(String key, bool value) async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setBool(key, value);
    if (!mounted) return;
    setState(() {
      if (key == NotificationPrefs.enabledKey) {
        _enabled = value;
      } else if (key == NotificationPrefs.soundKey) {
        _sound = value;
      } else if (key == NotificationPrefs.vibrateKey) {
        _vibrate = value;
      }
    });
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Scaffold(
      appBar: AppBar(title: const Text('通知设置')),
      body: ListView(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
        children: [
          Card(
            elevation: 0,
            margin: EdgeInsets.zero,
            shape: RoundedRectangleBorder(
              borderRadius: BorderRadius.circular(18),
            ),
            clipBehavior: Clip.antiAlias,
            child: Column(
              children: [
                SwitchListTile(
                  title: const Text('接收通知'),
                  subtitle: const Text('关闭后不再显示任何系统通知'),
                  value: _enabled,
                  onChanged: _loading
                      ? null
                      : (value) =>
                          _update(NotificationPrefs.enabledKey, value),
                ),
                const Divider(height: 1),
                SwitchListTile(
                  title: const Text('提示音'),
                  subtitle: const Text('收到通知时播放提示音'),
                  value: _sound,
                  onChanged: _loading
                      ? null
                      : (value) => _update(NotificationPrefs.soundKey, value),
                ),
                const Divider(height: 1),
                SwitchListTile(
                  title: const Text('震动'),
                  subtitle: const Text('收到通知时震动提醒'),
                  value: _vibrate,
                  onChanged: _loading
                      ? null
                      : (value) =>
                          _update(NotificationPrefs.vibrateKey, value),
                ),
              ],
            ),
          ),
          const SizedBox(height: 16),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 6),
            child: Text(
              '通知内容来自站点推送中心，后台按系统调度定期检查。'
              '系统级通知权限与免打扰设置由 Android 系统控制。',
              style: TextStyle(
                fontSize: 12,
                height: 1.6,
                color: theme.colorScheme.outline,
              ),
            ),
          ),
        ],
      ),
    );
  }
}
