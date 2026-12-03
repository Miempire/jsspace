import 'package:flutter/material.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'notifications.dart';
import 'push_background.dart';

/// 通知设置页：控制是否接收通知，以及提示音与震动；可立即拉取推送。
class NotificationSettingsPage extends StatefulWidget {
  const NotificationSettingsPage({super.key, this.onCheckNow});

  /// 立即从服务器拉取推送，返回本次新提醒的数量。
  final Future<int> Function()? onCheckNow;

  @override
  State<NotificationSettingsPage> createState() =>
      _NotificationSettingsPageState();
}

class _NotificationSettingsPageState extends State<NotificationSettingsPage> {
  bool _loading = true;
  bool _checking = false;
  bool _enabled = true;
  bool _sound = true;
  bool _vibrate = true;
  bool? _permission;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    final prefs = await SharedPreferences.getInstance();
    final permission = await AppNotifications.notificationsEnabled();
    if (!mounted) return;
    setState(() {
      _enabled = prefs.getBool(NotificationPrefs.enabledKey) ?? true;
      _sound = prefs.getBool(NotificationPrefs.soundKey) ?? true;
      _vibrate = prefs.getBool(NotificationPrefs.vibrateKey) ?? true;
      _permission = permission;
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
    if (key == NotificationPrefs.enabledKey) {
      // 关闭通知时同时停止前台保活服务，避免无意义的耗电。
      await PushBackground.syncKeepAlive();
    }
  }

  Future<void> _checkNow() async {
    final check = widget.onCheckNow;
    if (check == null || _checking) {
      return;
    }
    setState(() => _checking = true);
    try {
      final count = await check();
      if (!mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(
        content: Text(count > 0
            ? '已收到 $count 条新推送'
            : '暂无新推送，请确认已登录且推送处于启用状态'),
      ));
    } finally {
      if (mounted) {
        setState(() => _checking = false);
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Scaffold(
      appBar: AppBar(title: const Text('通知设置')),
      body: ListView(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
        children: [
          if (_permission == false) ...[
            Card(
              elevation: 0,
              margin: EdgeInsets.zero,
              color: theme.colorScheme.errorContainer,
              shape: RoundedRectangleBorder(
                borderRadius: BorderRadius.circular(14),
              ),
              child: ListTile(
                leading: Icon(Icons.warning_amber_rounded,
                    color: theme.colorScheme.onErrorContainer),
                title: Text(
                  '系统通知权限未开启',
                  style: TextStyle(color: theme.colorScheme.onErrorContainer),
                ),
                subtitle: Text(
                  '当前系统不允许「静水空间」发送通知，请在系统设置中开启后重试。',
                  style: TextStyle(color: theme.colorScheme.onErrorContainer),
                ),
              ),
            ),
            const SizedBox(height: 12),
          ],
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
                const Divider(height: 1),
                ListTile(
                  leading: const Icon(Icons.sync),
                  title: const Text('立即检查推送'),
                  subtitle: const Text('从服务器拉取最新推送并在本机提醒'),
                  trailing: _checking
                      ? const SizedBox(
                          width: 18,
                          height: 18,
                          child: CircularProgressIndicator(strokeWidth: 2),
                        )
                      : const Icon(Icons.refresh),
                  onTap: widget.onCheckNow == null || _checking
                      ? null
                      : _checkNow,
                ),
              ],
            ),
          ),
          const SizedBox(height: 16),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 6),
            child: Text(
              '应用在前台时每 45 秒检查一次；登录后会启动前台保活服务，'
              '通知栏显示常驻提示，并在后台每 20 秒检查一次推送。'
              '部分手机仍需在系统设置中允许自启动与忽略电池优化。通知内容来自站点推送中心。',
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
