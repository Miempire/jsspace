import 'dart:async';
import 'dart:io';

import 'package:dio/dio.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:just_audio/just_audio.dart';
import 'package:path_provider/path_provider.dart';

import 'music_player.dart';

/// 本机 AI 分轨页：人声 / 伴奏两轨试听，可导出 WAV 或 M4A。
class StemPage extends StatefulWidget {
  const StemPage({
    super.key,
    this.sourceUrl,
    this.title,
    this.localPath,
    this.vocalsPath,
    this.instrumentalPath,
  });

  final String? sourceUrl;
  final String? title;
  final String? localPath;
  /// 已经分好的两轨路径（来自本地音乐页的后台分轨）。传了就跳过重复计算。
  final String? vocalsPath;
  final String? instrumentalPath;

  @override
  State<StemPage> createState() => _StemPageState();
}

class _StemPageState extends State<StemPage> {
  static const MethodChannel _channel = MethodChannel('jsspace/stem');

  String _stage = '准备中…';
  int _progress = 0;
  bool _running = false;
  bool _started = false;
  String _title = '';
  String _device = '';
  String _attempts = '';
  bool _cached = false;
  String? _vocalsPath;
  String? _instPath;
  /// 本页正在处理的音频路径，取消时按它精确停掉对应的分轨任务。
  String _separatePath = '';

  AudioPlayer? _vocalsPlayer;
  AudioPlayer? _instPlayer;
  Duration _position = Duration.zero;
  Duration _duration = Duration.zero;
  bool _playing = false;
  bool _seeking = false;
  double _vocalsVolume = 1.0;
  double _instVolume = 1.0;
  bool _vocalsMuted = false;
  bool _instMuted = false;
  final List<StreamSubscription<dynamic>> _subscriptions = [];
  bool _exporting = false;

  @override
  void initState() {
    super.initState();
    _channel.setMethodCallHandler(_handleCall);
    final url = widget.sourceUrl;
    final local = widget.localPath;
    final vocals = widget.vocalsPath;
    final inst = widget.instrumentalPath;
    _title = (widget.title ?? '').trim();
    if (vocals != null && vocals.isNotEmpty && inst != null && inst.isNotEmpty) {
      // 已有分轨结果（后台完成的或缓存命中）：直接用，不再解码与推理。
      WidgetsBinding.instance.addPostFrameCallback((_) {
        _useReadyStems(vocals, inst);
      });
    } else if (url != null && url.isNotEmpty) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        _downloadAndSeparate(url);
      });
    } else if (local != null && local.isNotEmpty) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        _separate(local);
      });
    }
  }

  @override
  void dispose() {
    for (final subscription in _subscriptions) {
      subscription.cancel();
    }
    _vocalsPlayer?.dispose();
    _instPlayer?.dispose();
    super.dispose();
  }

  Future<dynamic> _handleCall(MethodCall call) async {
    if (call.method == 'progress' && mounted) {
      final arguments = call.arguments;
      final value = arguments is Map
          ? (arguments['percent'] as num?)?.toInt() ?? 0
          : (arguments as num?)?.toInt() ?? 0;
      setState(() {
        _progress = 5 + (value * 90 ~/ 100);
        _stage = '正在分轨… $_progress%';
      });
    }
    return null;
  }

  /// 使用已经存在的两轨文件（后台分轨完成或缓存命中），不再重复计算。
  Future<void> _useReadyStems(String vocals, String inst) async {
    setState(() {
      _started = true;
      _running = false;
      _progress = 100;
      _stage = '已使用本地缓存的分轨结果';
      _cached = true;
    });
    try {
      await _setupPlayers(vocals, inst);
      if (!mounted) return;
      setState(() {});
    } catch (error) {
      _fail('加载分轨结果失败：$error');
    }
  }

  Future<void> _downloadAndSeparate(String url) async {
    setState(() {
      _started = true;
      _running = true;
      _stage = '正在下载音频…';
      _progress = 1;
    });
    try {
      final directory = await getTemporaryDirectory();
      final uri = Uri.tryParse(url);
      var name = uri?.pathSegments.isNotEmpty == true
          ? uri!.pathSegments.last
          : 'source.mp3';
      var extension = name.contains('.') ? name.split('.').last : 'mp3';
      if (extension.length > 5 || extension.contains('/')) {
        extension = 'mp3';
      }
      // 用地址生成固定的文件名：同一首歌的临时文件路径、修改时间都不变，
      // 分轨缓存才能命中，切回这首歌时不用重新下载与推理。
      final path = '${directory.path}/stem_${_stableKey(url)}.$extension';
      // 提前记住路径：下载阶段点取消时也只针对这首歌，不会误伤别的任务。
      _separatePath = path;
      final cached = File(path);
      final hasCache = await cached.exists() && await cached.length() > 1024;
      final dio = Dio(
        BaseOptions(
          followRedirects: true,
          responseType: ResponseType.bytes,
          receiveTimeout: const Duration(minutes: 5),
        ),
      );
      try {
        final cookies = await CookieManager.instance().getCookies(
          url: WebUri(url),
        );
        if (cookies.isNotEmpty) {
          dio.options.headers['Cookie'] =
              cookies.map((c) => '${c.name}=${c.value}').join('; ');
        }
      } catch (_) {}
      if (!hasCache) {
        await dio.download(
          url,
          path,
          onReceiveProgress: (received, total) {
            if (!mounted || total <= 0) return;
            setState(() {
              _progress = (received * 15 ~/ total).clamp(1, 15);
              _stage = '正在下载音频… ${received * 100 ~/ total}%';
            });
          },
        );
      } else {
        setState(() {
          _progress = 15;
          _stage = '已存在本机音频副本，直接分轨…';
        });
      }
      await _separate(path);
    } catch (error) {
      _fail('下载音频失败：$error');
    }
  }

  /// 生成稳定的文件名哈希（FNV-1a 64 位），同一地址每次结果一致。
  static String _stableKey(String value) {
    var hash = 0xcbf29ce484222325;
    for (final unit in value.codeUnits) {
      hash ^= unit;
      hash = hash * 0x100000001b3;
    }
    return hash.toUnsigned(64).toRadixString(16);
  }

  Future<void> _separate(String path) async {
    _separatePath = path;
    setState(() {
      _started = true;
      _running = true;
      _stage = '正在本地分轨…';
      _progress = 5;
    });
    try {
      final result = await _channel.invokeMapMethod<String, dynamic>(
        'separate',
        <String, dynamic>{'path': path},
      );
      final vocals = result?['vocals']?.toString();
      final inst = result?['instrumental']?.toString();
      final device = result?['device']?.toString() ?? '';
      final cached = result?['cached'] == true;
      final attempts = result?['attempts']?.toString() ?? '';
      if (vocals == null || inst == null) {
        throw StateError('分轨结果为空');
      }
      await _setupPlayers(vocals, inst);
      if (!mounted) return;
      setState(() {
        _running = false;
        _progress = 100;
        _device = device;
        _attempts = attempts;
        _cached = cached;
        _stage = cached
            ? '已使用本地缓存的分轨结果'
            : (device.isEmpty || device == 'CPU'
                ? '分轨完成（CPU 计算）'
                : '分轨完成（$device 加速）');
      });
    } on PlatformException catch (error) {
      _fail(error.message ?? '分轨失败');
    } catch (error) {
      _fail('分轨失败：$error');
    }
  }

  Future<void> _setupPlayers(String vocalsPath, String instPath) async {
    _vocalsPath = vocalsPath;
    _instPath = instPath;
    final vocals = AudioPlayer();
    final inst = AudioPlayer();
    _vocalsPlayer = vocals;
    _instPlayer = inst;
    await vocals.setFilePath(vocalsPath);
    await inst.setFilePath(instPath);
    await vocals.setVolume(_vocalsVolume);
    await inst.setVolume(_instVolume);
    _subscriptions.add(
      vocals.positionStream.listen((position) {
        if (!mounted || _seeking) return;
        setState(() => _position = position);
      }),
    );
    _subscriptions.add(
      vocals.durationStream.listen((duration) {
        if (!mounted || duration == null) return;
        setState(() => _duration = duration);
      }),
    );
    _subscriptions.add(
      vocals.playerStateStream.listen((state) {
        if (!mounted) return;
        final playing = state.playing &&
            state.processingState != ProcessingState.completed;
        if (playing != _playing) {
          setState(() => _playing = playing);
        }
      }),
    );
  }

  void _fail(String message) {
    if (!mounted) return;
    setState(() {
      _running = false;
      _stage = message;
      _progress = 0;
    });
  }

  Future<void> _pickLocalFile() async {
    String? path;
    try {
      path = await _channel.invokeMethod<String>('pickAudio');
    } on PlatformException catch (error) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(content: Text(error.message ?? '无法读取所选文件')),
        );
      }
      return;
    }
    if (path == null || path.isEmpty) return;
    if (_title.isEmpty) {
      _title = path.split('/').last.replaceAll(RegExp(r'\.[^.]+$'), '');
    }
    await _separate(path);
  }

  Future<void> _togglePlay() async {
    final vocals = _vocalsPlayer;
    final inst = _instPlayer;
    if (vocals == null || inst == null) return;
    if (_playing) {
      await vocals.pause();
      await inst.pause();
      return;
    }
    // 分轨试听时需要独占声音输出，先停掉正在播放的曲目。
    await musicHandler?.pause();
    await vocals.seek(_position);
    await inst.seek(_position);
    unawaited(vocals.play());
    unawaited(inst.play());
  }

  Future<void> _seekTo(Duration position) async {
    await _vocalsPlayer?.seek(position);
    await _instPlayer?.seek(position);
    if (mounted) {
      setState(() => _position = position);
    }
  }

  Future<void> _applyVolumes() async {
    await _vocalsPlayer?.setVolume(_vocalsMuted ? 0 : _vocalsVolume);
    await _instPlayer?.setVolume(_instMuted ? 0 : _instVolume);
  }

  Future<void> _export(String format) async {
    final vocals = _vocalsPath;
    final inst = _instPath;
    if (vocals == null || inst == null || _exporting) return;
    setState(() => _exporting = true);
    final base = _title.trim().isEmpty ? '分轨' : _title.trim();
    final messenger = ScaffoldMessenger.of(context);
    try {
      await _channel.invokeMethod<String>('export', <String, dynamic>{
        'path': vocals,
        'name': '$base-人声',
        'format': format,
      });
      await _channel.invokeMethod<String>('export', <String, dynamic>{
        'path': inst,
        'name': '$base-伴奏',
        'format': format,
      });
      messenger.showSnackBar(
        SnackBar(content: Text('已导出到「下载/JSSpace」目录（$format）')),
      );
    } on PlatformException catch (error) {
      messenger.showSnackBar(
        SnackBar(content: Text(error.message ?? '导出失败')),
      );
    } finally {
      if (mounted) {
        setState(() => _exporting = false);
      }
    }
  }

  Future<void> _cancel() async {
    try {
      await _channel.invokeMethod<bool>(
        'cancel',
        <String, dynamic>{'path': _separatePath},
      );
    } catch (_) {}
    if (mounted) {
      Navigator.of(context).pop();
    }
  }

  String _format(Duration duration) {
    final total = duration.inSeconds;
    final minutes = (total ~/ 60).toString().padLeft(2, '0');
    final seconds = (total % 60).toString().padLeft(2, '0');
    return '$minutes:$seconds';
  }

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    return Scaffold(
      appBar: AppBar(title: const Text('AI 分轨')),
      body: SafeArea(
        child: ListView(
          padding: const EdgeInsets.fromLTRB(16, 16, 16, 28),
          children: [
            Text(
              _title.isEmpty ? '音频分轨' : _title,
              style: Theme.of(context)
                  .textTheme
                  .titleMedium
                  ?.copyWith(fontWeight: FontWeight.w700),
            ),
            const SizedBox(height: 6),
            Text(
              '分轨在本机完成，音频不会上传。骁龙机型优先走 NPU，其次 GPU 加速，都不可用时自动回退 CPU。',
              style: TextStyle(fontSize: 12, color: colors.onSurfaceVariant),
            ),
            const SizedBox(height: 18),
            if (!_started) ...[
              _buildSourceChooser(context),
            ] else ...[
              LinearProgressIndicator(
                value: _running ? _progress / 100 : 1,
                minHeight: 6,
                borderRadius: BorderRadius.circular(4),
              ),
              const SizedBox(height: 10),
              Text(_stage, style: TextStyle(color: colors.onSurfaceVariant)),
              if (_running)
                Align(
                  alignment: Alignment.centerRight,
                  child: TextButton(
                    onPressed: _cancel,
                    child: const Text('取消'),
                  ),
                ),
            ],
            if (_vocalsPath != null) ...[
              const SizedBox(height: 18),
              Text(
                _cached
                    ? '分轨结果：复用上次的本地缓存（未重新计算）'
                    : '推理设备：${_device.isEmpty ? 'CPU' : _device}',
                style: TextStyle(fontSize: 12, color: colors.onSurfaceVariant),
              ),
              if (_attempts.isNotEmpty && !_cached) ...[
                const SizedBox(height: 4),
                Text(
                  '加速尝试：$_attempts',
                  style: TextStyle(fontSize: 11, color: colors.onSurfaceVariant),
                ),
              ],
              const SizedBox(height: 6),
              _buildTransport(context),
              const SizedBox(height: 8),
              _trackRow(
                context,
                title: '人声',
                muted: _vocalsMuted,
                volume: _vocalsVolume,
                onMute: (value) {
                  setState(() => _vocalsMuted = value);
                  _applyVolumes();
                },
                onVolume: (value) {
                  setState(() => _vocalsVolume = value);
                  _applyVolumes();
                },
              ),
              _trackRow(
                context,
                title: '伴奏',
                muted: _instMuted,
                volume: _instVolume,
                onMute: (value) {
                  setState(() => _instMuted = value);
                  _applyVolumes();
                },
                onVolume: (value) {
                  setState(() => _instVolume = value);
                  _applyVolumes();
                },
              ),
              const SizedBox(height: 18),
              Row(
                children: [
                  Expanded(
                    child: FilledButton.icon(
                      onPressed: _exporting ? null : () => _export('wav'),
                      icon: const Icon(Icons.save_alt),
                      label: const Text('导出 WAV'),
                    ),
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: OutlinedButton.icon(
                      onPressed: _exporting ? null : () => _export('m4a'),
                      icon: const Icon(Icons.audio_file_outlined),
                      label: const Text('导出 M4A'),
                    ),
                  ),
                ],
              ),
            ],
          ],
        ),
      ),
    );
  }

  Widget _buildSourceChooser(BuildContext context) {
    final snapshot = musicHandler?.snapshot();
    final url = (snapshot?['url'] ?? '').toString();
    final title = (snapshot?['title'] ?? '').toString();
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (url.isNotEmpty)
          FilledButton.icon(
            onPressed: () {
              _title = title;
              _downloadAndSeparate(url);
            },
            icon: const Icon(Icons.graphic_eq),
            label: Text(title.isEmpty ? '分轨当前播放的曲目' : '分轨：$title'),
          ),
        if (url.isNotEmpty) const SizedBox(height: 10),
        OutlinedButton.icon(
          onPressed: _pickLocalFile,
          icon: const Icon(Icons.folder_open),
          label: const Text('选择本地音频文件'),
        ),
      ],
    );
  }

  Widget _buildTransport(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    final max = _duration.inMilliseconds.toDouble();
    final value = _position.inMilliseconds.clamp(0, max <= 0 ? 0 : max).toDouble();
    return Column(
      children: [
        Row(
          children: [
            IconButton.filled(
              onPressed: _togglePlay,
              icon: Icon(_playing ? Icons.pause : Icons.play_arrow),
            ),
            Expanded(
              child: Slider(
                value: max <= 0 ? 0 : value,
                max: max <= 0 ? 1 : max,
                onChanged: (next) {
                  _seeking = true;
                  setState(() {
                    _position = Duration(milliseconds: next.round());
                  });
                },
                onChangeEnd: (next) async {
                  _seeking = false;
                  await _seekTo(Duration(milliseconds: next.round()));
                },
              ),
            ),
            Text(
              '${_format(_position)} / ${_format(_duration)}',
              style: TextStyle(
                fontSize: 12,
                color: colors.onSurfaceVariant,
                fontFeatures: const [FontFeature.tabularFigures()],
              ),
            ),
          ],
        ),
      ],
    );
  }

  Widget _trackRow(
    BuildContext context, {
    required String title,
    required bool muted,
    required double volume,
    required ValueChanged<bool> onMute,
    required ValueChanged<double> onVolume,
  }) {
    return Row(
      children: [
        SizedBox(
          width: 44,
          child: Text(title, style: const TextStyle(fontSize: 13)),
        ),
        Expanded(
          child: Slider(
            value: volume,
            onChanged: onVolume,
          ),
        ),
        IconButton(
          onPressed: () => onMute(!muted),
          icon: Icon(muted ? Icons.volume_off : Icons.volume_up),
          tooltip: '静音',
        ),
      ],
    );
  }
}
