import 'dart:convert';
import 'dart:io';

import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:http/http.dart' as http;

import 'config.dart';
import 'share_receiver.dart';

/// 把分享进来的文件按类型上传到站点对应位置：
/// 图片 / 视频走素材库分片上传，音频走音乐分片上传，其余文件走文件页上传。
class ShareUploader {
  ShareUploader._();

  static const int _chunkSize = 8 * 1024 * 1024;

  static String get _base {
    final text = kServerUrl.trim();
    return text.endsWith('/') ? text.substring(0, text.length - 1) : text;
  }

  /// 读取 WebView 的登录 Cookie，拼成请求头（原生上传不带 WebView 的 Cookie）。
  static Future<String> _cookieHeader() async {
    try {
      final cookies = await CookieManager.instance().getCookies(url: WebUri(kServerUrl));
      return cookies.map((c) => '${c.name}=${c.value}').join('; ');
    } catch (_) {
      return '';
    }
  }

  static String _baseName(String name) {
    final dot = name.lastIndexOf('.');
    return dot > 0 ? name.substring(0, dot) : name;
  }

  static Map<String, dynamic> _decode(http.Response res) {
    try {
      final data = jsonDecode(utf8.decode(res.bodyBytes));
      if (data is Map<String, dynamic>) return data;
      if (data is Map) return Map<String, dynamic>.from(data);
    } catch (_) {}
    return <String, dynamic>{};
  }

  static String _errorOf(Map<String, dynamic> data, String fallback) {
    final error = (data['error'] ?? '').toString().trim();
    return error.isNotEmpty ? error : fallback;
  }

  /// 通用分片上传：init → 逐片上传 → complete。
  static Future<void> _chunkedUpload({
    required SharedFile file,
    required String csrf,
    required String initPath,
    required String chunkPath,
    required String completePath,
    required Map<String, dynamic> initBody,
    void Function(int percent)? onProgress,
  }) async {
    final cookie = await _cookieHeader();
    final headers = <String, String>{'Cookie': cookie, 'X-CSRF-TOKEN': csrf};
    final total = file.size;
    final chunks = total <= 0 ? 1 : ((total + _chunkSize - 1) ~/ _chunkSize);
    final body = Map<String, dynamic>.from(initBody)
      ..['fileName'] = file.name
      ..['size'] = total
      ..['chunks'] = chunks
      ..['chunkSize'] = _chunkSize;

    final initRes = await http.post(
      Uri.parse('$_base$initPath'),
      headers: {...headers, 'Content-Type': 'application/json'},
      body: jsonEncode(body),
    );
    final init = _decode(initRes);
    final uploadId = (init['uploadId'] ?? '').toString();
    if (initRes.statusCode != 200 || uploadId.isEmpty) {
      throw Exception(initRes.statusCode == 401 ? '请先登录后再上传' : _errorOf(init, '上传初始化失败'));
    }

    final raf = File(file.path).openSync();
    try {
      for (var i = 0; i < chunks; i++) {
        final start = i * _chunkSize;
        final end = (start + _chunkSize < total) ? start + _chunkSize : total;
        raf.setPositionSync(start);
        final bytes = raf.readSync(end - start);
        final res = await http.post(
          Uri.parse('$_base$chunkPath/$uploadId/chunk?index=$i'),
          headers: {...headers, 'Content-Type': 'application/octet-stream'},
          body: bytes,
        );
        if (res.statusCode != 200) {
          final data = _decode(res);
          throw Exception(res.statusCode == 401 ? '请先登录后再上传' : _errorOf(data, '第 ${i + 1} 个分片上传失败'));
        }
        onProgress?.call(((i + 1) * 100 / chunks).round());
      }
    } finally {
      raf.closeSync();
    }

    final doneRes = await http.post(
      Uri.parse('$_base$completePath/$uploadId/complete'),
      headers: headers,
    );
    if (doneRes.statusCode != 200) {
      final data = _decode(doneRes);
      throw Exception(doneRes.statusCode == 401 ? '请先登录后再上传' : _errorOf(data, '上传完成确认失败'));
    }
  }

  /// 图片 / 视频 → 素材库。
  static Future<void> uploadMedia(
    SharedFile file,
    String csrf, {
    void Function(int percent)? onProgress,
  }) {
    return _chunkedUpload(
      file: file,
      csrf: csrf,
      initPath: '/api/media/upload/init',
      chunkPath: '/api/media/upload',
      completePath: '/api/media/upload',
      initBody: {
        'name': _baseName(file.name),
        'preset': 'standard',
        'transcode': true,
      },
      onProgress: onProgress,
    );
  }

  /// 音频 → 音乐库。
  static Future<void> uploadMusic(
    SharedFile file,
    String csrf, {
    void Function(int percent)? onProgress,
  }) {
    return _chunkedUpload(
      file: file,
      csrf: csrf,
      initPath: '/api/music/upload/init',
      chunkPath: '/api/music/upload',
      completePath: '/api/music/upload',
      initBody: {
        'title': _baseName(file.name),
        'artist': '',
      },
      onProgress: onProgress,
    );
  }

  /// 其他文件 → 文件页（服务端只允许管理员上传，非管理员会收到 401）。
  static Future<String> uploadFile(SharedFile file, String csrf) async {
    final cookie = await _cookieHeader();
    final request = http.MultipartRequest('POST', Uri.parse('$_base/api/files/upload'));
    request.headers.addAll({'Cookie': cookie, 'X-CSRF-TOKEN': csrf});
    request.fields['name'] = _baseName(file.name);
    request.fields['category'] = '';
    request.fields['description'] = '';
    request.files.add(await http.MultipartFile.fromPath('file', file.path, filename: file.name));
    final res = await http.Response.fromStream(await request.send());
    final data = _decode(res);
    if (res.statusCode != 200) {
      if (res.statusCode == 401) {
        throw Exception('需要管理员账号才能上传到文件页');
      }
      throw Exception(_errorOf(data, '上传到文件页失败'));
    }
    return (data['url'] ?? '').toString();
  }
}
