import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:open_filex/open_filex.dart';
import 'package:path_provider/path_provider.dart';

import 'http_download.dart';
import 'main.dart' show navigatorKey, scaffoldMessengerKey;

/// 站点内文件下载：保存到系统下载目录（Android 为应用外部目录），完成后可一键打开。
class JsDownload {
  static bool _busy = false;

  static Future<void> start(String url, String? suggestedName) async {
    final messenger = scaffoldMessengerKey.currentState;
    if (_busy) {
      messenger?.showSnackBar(const SnackBar(content: Text('已有下载任务进行中')));
      return;
    }
    final name = _fileName(url, suggestedName);

    // Android 上下载前先给出确认提示，避免误触直接开始下载。
    final context = navigatorKey.currentContext;
    if (context != null && context.mounted) {
      final confirmed = await showDialog<bool>(
        context: context,
        builder: (dialogContext) => AlertDialog(
          title: const Text('下载文件'),
          content: Text('是否下载「$name」？\n文件将保存到应用的下载目录。'),
          actions: [
            TextButton(
              onPressed: () => Navigator.pop(dialogContext, false),
              child: const Text('取消'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(dialogContext, true),
              child: const Text('下载'),
            ),
          ],
        ),
      );
      if (confirmed != true) {
        return;
      }
    }

    _busy = true;
    try {
      final dir = await _targetDirectory();
      final target = File('${dir.path}${Platform.pathSeparator}$name');
      messenger?.showSnackBar(SnackBar(content: Text('开始下载：$name')));

      // 下载地址多为登录后接口，必须携带 WebView 会话 Cookie，否则只会拿到登录页。
      final cookie = await _cookieHeader(url);
      // 跨运营商线路丢包严重：分块并发 + 断点续传，中断只重试出问题的那一段。
      await HttpDownload(
        url: url,
        headers: <String, String>{
          if (cookie.isNotEmpty) HttpHeaders.cookieHeader: cookie,
          HttpHeaders.acceptHeader: '*/*',
        },
      ).toFile(
        target.path,
        onProgress: (received, total) {
          if (total <= 0) return;
          final percent = (received / total * 100).clamp(0, 100).toStringAsFixed(0);
          // 替换上一条提示，避免进度条堆叠。
          messenger
            ?..hideCurrentSnackBar()
            ..showSnackBar(
              SnackBar(
                content: Text('下载中：$name  $percent%'),
                duration: const Duration(milliseconds: 800),
              ),
            );
        },
      );

      messenger?.showSnackBar(
        SnackBar(
          content: Text('已保存到 ${target.path}'),
          duration: const Duration(seconds: 8),
          action: SnackBarAction(
            label: '打开',
            onPressed: () => OpenFilex.open(target.path),
          ),
        ),
      );
    } catch (error) {
      messenger?.showSnackBar(SnackBar(content: Text('下载失败：$error')));
    } finally {
      _busy = false;
    }
  }

  static Future<String> _cookieHeader(String url) async {
    try {
      final cookies =
          await CookieManager.instance().getCookies(url: WebUri(url));
      return cookies.map((cookie) => '${cookie.name}=${cookie.value}').join('; ');
    } catch (_) {
      return '';
    }
  }

  static Future<Directory> _targetDirectory() async {
    Directory base;
    if (Platform.isAndroid) {
      // 应用外部目录，无需存储权限，用户可在系统文件管理中访问。
      base = await getExternalStorageDirectory() ??
          await getApplicationDocumentsDirectory();
      base = Directory('${base.path}${Platform.pathSeparator}downloads');
    } else {
      base = await getDownloadsDirectory() ??
          await getApplicationDocumentsDirectory();
    }
    if (!await base.exists()) {
      await base.create(recursive: true);
    }
    return base;
  }

  static String _fileName(String url, String? suggestedName) {
    var name = (suggestedName ?? '').trim();
    if (name.isEmpty) {
      final path = Uri.tryParse(url)?.path ?? '';
      name = path.split('/').last;
    }
    name = Uri.decodeComponent(name).replaceAll(RegExp(r'[\\/:*?"<>|]'), '_');
    if (name.isEmpty || !name.contains('.')) {
      name = '${DateTime.now().millisecondsSinceEpoch}.bin';
    }
    return name;
  }
}
