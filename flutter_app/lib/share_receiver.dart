import 'dart:convert';
import 'dart:io';

import 'package:flutter/services.dart';

/// 其他应用分享进来的单个文件（已由原生端复制到应用缓存目录）。
class SharedFile {
  const SharedFile({
    required this.path,
    required this.name,
    required this.mime,
    required this.size,
  });

  final String path;
  final String name;
  final String mime;
  final int size;

  bool get isImage =>
      mime.startsWith('image/') ||
      _hasExt(const ['jpg', 'jpeg', 'png', 'gif', 'webp', 'bmp', 'heic', 'heif']);
  bool get isVideo =>
      mime.startsWith('video/') ||
      _hasExt(const ['mp4', 'mov', 'm4v', 'webm', 'mkv', 'avi', '3gp']);
  bool get isAudio =>
      mime.startsWith('audio/') ||
      _hasExt(const ['mp3', 'flac', 'wav', 'm4a', 'aac', 'ogg', 'opus']);

  /// 素材库（视频 / 图片）能接收的类型。
  bool get isMedia => isImage || isVideo;

  bool _hasExt(List<String> exts) {
    final dot = name.lastIndexOf('.');
    if (dot < 0) return false;
    return exts.contains(name.substring(dot + 1).toLowerCase());
  }
}

/// 一次系统分享携带的文本与文件清单。
class SharedPayload {
  const SharedPayload({
    required this.text,
    required this.subject,
    required this.mime,
    required this.files,
  });

  final String text;
  final String subject;
  final String mime;
  final List<SharedFile> files;

  /// 文本里的第一个 http(s) 链接。
  String? get firstUrl {
    final match = RegExp(r'https?://[^\s<>"\u3000]+').firstMatch(text);
    return match?.group(0);
  }
}

/// 接收 Android 系统分享面板发来的内容。
///
/// 原生端（MainActivity）负责把 content:// 流复制到缓存目录，再把文件清单
/// 通过 `jsspace/share` 通道交过来；冷启动时由 [init] 主动取一次待处理内容。
class ShareReceiver {
  ShareReceiver._();

  static const MethodChannel _channel = MethodChannel('jsspace/share');
  static void Function(SharedPayload payload)? _onShare;
  static bool _initialized = false;

  static Future<void> init({required void Function(SharedPayload payload) onShare}) async {
    if (!Platform.isAndroid) {
      return;
    }
    _onShare = onShare;
    if (!_initialized) {
      _initialized = true;
      _channel.setMethodCallHandler((call) async {
        if (call.method == 'shareReady' || call.method == 'onShare') {
          await _take();
        }
        return null;
      });
    }
    await _take();
  }

  static Future<void> _take() async {
    try {
      final raw = await _channel.invokeMethod<String>('takePendingShare');
      if (raw == null || raw.isEmpty) {
        return;
      }
      final decoded = jsonDecode(raw);
      if (decoded is! Map) {
        return;
      }
      final files = <SharedFile>[];
      final list = decoded['files'];
      if (list is List) {
        for (final item in list) {
          if (item is! Map) continue;
          final path = (item['path'] ?? '').toString();
          if (path.isEmpty) continue;
          final file = File(path);
          if (!file.existsSync()) continue;
          var name = (item['name'] ?? '').toString();
          if (name.isEmpty) {
            name = path.split(Platform.pathSeparator).last;
          }
          files.add(SharedFile(
            path: path,
            name: name,
            mime: (item['mime'] ?? '').toString(),
            size: int.tryParse('${item['size'] ?? 0}') ?? file.lengthSync(),
          ));
        }
      }
      final text = (decoded['text'] ?? '').toString();
      if (text.isEmpty && files.isEmpty) {
        return;
      }
      _onShare?.call(SharedPayload(
        text: text,
        subject: (decoded['subject'] ?? '').toString(),
        mime: (decoded['mime'] ?? '').toString(),
        files: files,
      ));
    } catch (_) {}
  }
}
