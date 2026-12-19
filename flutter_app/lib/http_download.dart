import 'dart:async';
import 'dart:io';
import 'dart:math' as math;

import 'package:dio/dio.dart';

/// 抗丢包的 HTTP 下载器：
/// - 支持 `Range` 时按多连接分块并发下载，聚合带宽；
/// - 任一分段中断/卡住只从断点重试，不会整文件重来；
/// - 服务端不支持 `Range` 时退回单流重试。
class HttpDownload {
  HttpDownload({
    required this.url,
    this.headers = const <String, String>{},
    this.connections = 3,
  });

  final String url;
  final Map<String, String> headers;
  final int connections;

  /// 单段最小 8MB，避免小文件开太多连接。
  static const int _minSegment = 8 * 1024 * 1024;
  static const int _maxSegments = 4;
  static const int _maxRetries = 6;

  static const Duration _connectTimeout = Duration(seconds: 20);
  static const Duration _receiveTimeout = Duration(seconds: 25);

  /// 下载到 [path]，[onProgress] 回调累计字节与总字节（总字节未知时为 -1）。
  Future<void> toFile(
    String path, {
    void Function(int received, int total)? onProgress,
  }) async {
    final temp = File('$path.downloading');
    if (await temp.exists()) {
      await temp.delete();
    }
    final probe = await _probe();
    if (probe.contentType.contains('text/html')) {
      // 登录态失效时服务端会重定向到登录页，避免把登录页当成文件保存。
      throw HttpException('登录状态已失效，请重新登录后再试');
    }
    final total = probe.total;
    var segmented = false;
    if (probe.ranges && total > 0) {
      try {
        await _downloadSegments(temp, total, onProgress);
        segmented = true;
      } on _RangeUnsupported {
        if (await temp.exists()) {
          await temp.delete();
        }
      }
    }
    if (!segmented) {
      await _downloadPlain(temp, onProgress);
    }
    final target = File(path);
    if (await target.exists()) {
      await target.delete();
    }
    await temp.rename(path);
  }

  Dio _dio() {
    return Dio(
      BaseOptions(
        connectTimeout: _connectTimeout,
        receiveTimeout: _receiveTimeout,
        followRedirects: true,
        // 让服务端不要对分块请求做压缩，否则 Range 偏移会错位。
        headers: <String, dynamic>{
          ...headers,
          HttpHeaders.acceptEncodingHeader: 'identity',
        },
      ),
    );
  }

  Future<_Probe> _probe() async {
    final dio = _dio();
    try {
      final response = await dio.head<void>(
        url,
        options: Options(validateStatus: (status) => status != null && status < 500),
      );
      final length = int.tryParse(
            response.headers.value(HttpHeaders.contentLengthHeader) ?? '',
          ) ??
          -1;
      final accept = (response.headers.value('accept-ranges') ?? '')
          .toLowerCase()
          .contains('bytes');
      return _Probe(
        length,
        accept,
        (response.headers.value(HttpHeaders.contentTypeHeader) ?? '').toLowerCase(),
      );
    } catch (_) {
      // HEAD 被拒绝时用一次 Range 探测。
    }
    final response = await dio.get<ResponseBody>(
      url,
      options: Options(
        headers: <String, dynamic>{...headers, HttpHeaders.rangeHeader: 'bytes=0-0'},
        responseType: ResponseType.stream,
        validateStatus: (status) => status != null && status < 400,
      ),
    );
    final contentRange = response.headers.value('content-range') ?? '';
    final total = _totalFromContentRange(contentRange);
    final subscription = response.data?.stream.listen((_) {});
    await subscription?.cancel();
    return _Probe(
      total,
      contentRange.isNotEmpty,
      (response.headers.value(HttpHeaders.contentTypeHeader) ?? '').toLowerCase(),
    );
  }

  static int _totalFromContentRange(String value) {
    final slash = value.lastIndexOf('/');
    if (slash < 0) return -1;
    return int.tryParse(value.substring(slash + 1).trim()) ?? -1;
  }

  Future<void> _downloadSegments(
    File temp,
    int total,
    void Function(int received, int total)? onProgress,
  ) async {
    var count = total ~/ _minSegment + (total % _minSegment == 0 ? 0 : 1);
    count = math.min(connections, math.max(1, count));
    count = math.min(count, _maxSegments);
    final per = (total / count).ceil();
    final raf = await temp.open(mode: FileMode.write);
    await raf.truncate(total);
    var received = 0;
    final futures = <Future<void>>[];
    try {
      for (var index = 0; index < count; index++) {
        final start = index * per;
        final end = math.min(total - 1, start + per - 1);
        if (start > end) break;
        futures.add(
          _downloadRange(
            raf,
            start,
            end,
            firstSegment: index == 0,
            onDelta: (delta) {
              received += delta;
              onProgress?.call(received, total);
            },
          ),
        );
      }
      await Future.wait(futures);
    } finally {
      await raf.close();
    }
  }

  Future<void> _downloadRange(
    RandomAccessFile raf,
    int start,
    int end, {
    required bool firstSegment,
    required void Function(int delta) onDelta,
  }) async {
    var position = start;
    var attempt = 0;
    while (position <= end) {
      try {
        final response = await _dio().get<ResponseBody>(
          url,
          options: Options(
            headers: <String, dynamic>{
              ...headers,
              HttpHeaders.rangeHeader: 'bytes=$position-$end',
            },
            responseType: ResponseType.stream,
            validateStatus: (status) => status == 206 || status == 200,
          ),
        );
        if (response.statusCode == 200 && !firstSegment) {
          // 服务端忽略了 Range，只能整文件单流下载。
          throw const _RangeUnsupported();
        }
        await for (final chunk in response.data!.stream) {
          if (chunk.isEmpty) continue;
          final remaining = end - position + 1;
          final data = chunk.length <= remaining ? chunk : chunk.sublist(0, remaining);
          // 同 isolate 内同步写入，避免多个分段互相覆盖文件指针。
          raf.setPositionSync(position);
          raf.writeFromSync(data);
          position += data.length;
          onDelta(data.length);
          if (position > end) break;
        }
      } catch (error) {
        if (error is _RangeUnsupported) rethrow;
        // 线路丢包导致连接中断：保留断点，退避后继续。
      }
      if (position > end) return;
      attempt++;
      if (attempt > _maxRetries) {
        throw HttpException('网络连接反复中断，已重试 $_maxRetries 次');
      }
      await Future<void>.delayed(Duration(seconds: math.min(12, 1 << attempt)));
    }
  }

  Future<void> _downloadPlain(
    File temp,
    void Function(int received, int total)? onProgress,
  ) async {
    var attempt = 0;
    while (true) {
      try {
        await _dio().download(
          url,
          temp.path,
          options: Options(
            headers: <String, dynamic>{...headers},
            validateStatus: (status) =>
                status != null && status >= 200 && status < 400,
          ),
          onReceiveProgress: (received, total) {
            onProgress?.call(received, total);
          },
        );
        return;
      } catch (error) {
        attempt++;
        if (attempt > 3) rethrow;
        if (await temp.exists()) {
          await temp.delete();
        }
        await Future<void>.delayed(Duration(seconds: math.min(10, 1 << attempt)));
      }
    }
  }
}

class _Probe {
  const _Probe(this.total, this.ranges, this.contentType);

  final int total;
  final bool ranges;
  final String contentType;
}

class _RangeUnsupported implements Exception {
  const _RangeUnsupported();
}
