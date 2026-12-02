import 'dart:io';

import 'package:audio_service/audio_service.dart';
import 'package:flutter/material.dart';

import 'music_player.dart';
import 'push_background.dart';
import 'web_shell.dart';

/// 全局 ScaffoldMessenger，供下载等后台任务提示使用。
final GlobalKey<ScaffoldMessengerState> scaffoldMessengerKey =
    GlobalKey<ScaffoldMessengerState>();

/// 全局导航上下文，供下载确认等弹窗使用。
final GlobalKey<NavigatorState> navigatorKey = GlobalKey<NavigatorState>();

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await PushBackground.init();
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

  @override
  Widget build(BuildContext context) {
    // 与站点青绿色主题保持一致。
    const seed = Color(0xFF14B8A6);
    return MaterialApp(
      title: '静水空间',
      debugShowCheckedModeBanner: false,
      scaffoldMessengerKey: scaffoldMessengerKey,
      navigatorKey: navigatorKey,
      theme: ThemeData(
        useMaterial3: true,
        colorSchemeSeed: seed,
        brightness: Brightness.light,
      ),
      darkTheme: ThemeData(
        useMaterial3: true,
        colorSchemeSeed: seed,
        brightness: Brightness.dark,
      ),
      themeMode: ThemeMode.system,
      home: const WebShell(),
    );
  }
}
