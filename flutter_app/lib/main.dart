import 'dart:io';

import 'package:audio_service/audio_service.dart';
import 'package:flutter/material.dart';

import 'music_player.dart';
import 'push_background.dart';
import 'site_theme.dart';
import 'web_shell.dart';

/// 全局 ScaffoldMessenger，供下载等后台任务提示使用。
final GlobalKey<ScaffoldMessengerState> scaffoldMessengerKey =
    GlobalKey<ScaffoldMessengerState>();

/// 全局导航上下文，供下载确认等弹窗使用。
final GlobalKey<NavigatorState> navigatorKey = GlobalKey<NavigatorState>();

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await PushBackground.init();
  // 读取上次站点外观对应的固定深色配色，首帧就使用正确主题。
  await SiteTheme.load();
  // 同时向站点拉一次最新外观；失败时沿用缓存，等网页加载后由探测脚本补齐。
  SiteTheme.refreshFromServer();
  // Android 上把网页音乐交给原生播放器，通知栏可控制播放。
  if (Platform.isAndroid) {
    try {
      musicHandler = await AudioService.init<JsMusicHandler>(
        builder: JsMusicHandler.new,
        config: const AudioServiceConfig(
          androidNotificationChannelId: 'xyz.jsspace.music',
          androidNotificationChannelName: '音乐播放',
          androidNotificationChannelDescription: '在通知栏切换曲目与调整播放状态',
          androidNotificationOngoing: true,
          androidStopForegroundOnPause: true,
        ),
      );
    } catch (e) {
      // 初始化失败时回退为网页内播放，并记录原因供界面提示。
      musicInitError = e.toString();
    }
  }
  runApp(const JsSpaceApp());
}

class JsSpaceApp extends StatelessWidget {
  const JsSpaceApp({super.key});

  ThemeData _theme(SitePalette p) {
    // 以站点主色生成深色基底，再用站点预设的完整色板覆盖，保证各级容器色协调。
    final base = ColorScheme.fromSeed(seedColor: p.accent, brightness: Brightness.dark);
    final scheme = base.copyWith(
      primary: p.accent,
      onPrimary: p.accentInk,
      secondary: p.blue,
      onSecondary: p.accentInk,
      surface: p.surface,
      onSurface: p.text,
      error: p.danger,
      onError: Colors.white,
      outline: p.border,
      outlineVariant: p.border,
      surfaceContainerLowest: p.bg,
      surfaceContainerLow: p.surface,
      surfaceContainer: p.surface,
      surfaceContainerHigh: p.surface2,
      surfaceContainerHighest: p.surface3,
      onSurfaceVariant: p.muted,
      primaryContainer: p.accentDim,
      onPrimaryContainer: p.accentInk,
    );
    return ThemeData(
      useMaterial3: true,
      brightness: Brightness.dark,
      colorScheme: scheme,
      scaffoldBackgroundColor: p.bg,
      appBarTheme: AppBarTheme(
        backgroundColor: p.surface,
        foregroundColor: p.text,
        centerTitle: false,
        scrolledUnderElevation: 0,
        elevation: 0,
      ),
      cardTheme: CardThemeData(
        elevation: 0,
        color: p.surface2,
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(22)),
      ),
      inputDecorationTheme: InputDecorationTheme(
        filled: true,
        fillColor: p.surface2,
        border: OutlineInputBorder(borderRadius: BorderRadius.circular(18), borderSide: BorderSide.none),
        enabledBorder: OutlineInputBorder(borderRadius: BorderRadius.circular(18), borderSide: BorderSide.none),
        focusedBorder: OutlineInputBorder(
          borderRadius: BorderRadius.circular(18),
          borderSide: BorderSide(color: p.accent),
        ),
        contentPadding: const EdgeInsets.symmetric(horizontal: 18, vertical: 16),
      ),
      listTileTheme: const ListTileThemeData(contentPadding: EdgeInsets.symmetric(horizontal: 20, vertical: 4)),
      dividerTheme: DividerThemeData(color: p.border),
      snackBarTheme: SnackBarThemeData(
        behavior: SnackBarBehavior.floating,
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(16)),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    return ValueListenableBuilder<SitePalette>(
      valueListenable: sitePalette,
      builder: (context, palette, _) {
        final theme = _theme(palette);
        return MaterialApp(
          title: '静水空间',
          debugShowCheckedModeBanner: false,
          scaffoldMessengerKey: scaffoldMessengerKey,
          navigatorKey: navigatorKey,
          // 安卓端固定使用站点当前外观对应的深色系：不跟随系统浅色，也不做动态换色，省电且无频闪。
          theme: theme,
          darkTheme: theme,
          themeMode: ThemeMode.dark,
          home: const WebShell(),
        );
      },
    );
  }
}
