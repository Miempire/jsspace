import 'package:flutter/material.dart';

import 'push_background.dart';
import 'web_shell.dart';

/// 全局 ScaffoldMessenger，供下载等后台任务提示使用。
final GlobalKey<ScaffoldMessengerState> scaffoldMessengerKey =
    GlobalKey<ScaffoldMessengerState>();

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  PushBackground.init();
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
