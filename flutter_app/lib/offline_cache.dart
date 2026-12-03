import 'dart:convert';
import 'dart:io';

import 'package:path_provider/path_provider.dart';

/// 页面离线快照缓存。
///
/// 把最近成功加载过的页面 HTML 存在本地，断网时用快照还原界面，
/// 避免客户端只剩一张错误页、完全无法使用。
class OfflineCache {
  OfflineCache._();

  static const int _maxEntries = 30;
  static Directory? _dir;

  static Future<Directory> _ensureDir() async {
    final cached = _dir;
    if (cached != null) return cached;
    final base = await getApplicationSupportDirectory();
    final dir = Directory('${base.path}/offline_pages');
    if (!await dir.exists()) {
      await dir.create(recursive: true);
    }
    _dir = dir;
    return dir;
  }

  /// FNV-1a 哈希：跨版本稳定，避免 String.hashCode 变化导致旧快照失联。
  static String _key(String url) {
    var hash = 0x811c9dc5;
    for (final unit in utf8.encode(url)) {
      hash ^= unit;
      hash = (hash * 0x01000193) & 0xFFFFFFFF;
    }
    return hash.toRadixString(16).padLeft(8, '0');
  }

  static Future<void> save(String url, String html) async {
    if (url.isEmpty || !url.startsWith('http')) return;
    if (html.length < 512) return;
    try {
      final dir = await _ensureDir();
      await File('${dir.path}/${_key(url)}.html')
          .writeAsString(html, flush: true);
      await _prune(dir);
    } catch (_) {}
  }

  static Future<String?> load(String url) async {
    if (url.isEmpty || !url.startsWith('http')) return null;
    try {
      final dir = await _ensureDir();
      final file = File('${dir.path}/${_key(url)}.html');
      if (!await file.exists()) return null;
      final html = await file.readAsString();
      return html.length < 512 ? null : html;
    } catch (_) {
      return null;
    }
  }

  static Future<void> clear() async {
    try {
      final dir = await _ensureDir();
      await for (final item in dir.list()) {
        await item.delete(recursive: true);
      }
    } catch (_) {}
  }

  /// 只保留最近 30 个页面，避免快照无限增长。
  static Future<void> _prune(Directory dir) async {
    try {
      final files = <File>[];
      await for (final item in dir.list()) {
        if (item is File && item.path.endsWith('.html')) {
          files.add(item);
        }
      }
      if (files.length <= _maxEntries) return;
      files.sort(
        (a, b) => a.statSync().modified.compareTo(b.statSync().modified),
      );
      for (var i = 0; i < files.length - _maxEntries; i++) {
        await files[i].delete();
      }
    } catch (_) {}
  }
}
