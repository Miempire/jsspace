import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:just_audio/just_audio.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'music_player.dart';
import 'stem_page.dart';

/// 本机音乐库：扫描系统音乐目录 + 手动添加，支持边听边在后台分轨。
class LocalMusicPage extends StatefulWidget {
  const LocalMusicPage({super.key});

  @override
  State<LocalMusicPage> createState() => _LocalMusicPageState();
}

class _LocalMusicPageState extends State<LocalMusicPage> {
  static const MethodChannel _channel = MethodChannel('jsspace/local_music');
  static const String _tracksKey = 'local_music/tracks';
  static const String _hiddenKey = 'local_music/hidden';

  final AudioPlayer _player = AudioPlayer();
  final List<_Track> _tracks = [];
  final Set<String> _hidden = <String>{};
  final Map<String, _StemJob> _jobs = <String, _StemJob>{};
  final List<StreamSubscription<dynamic>> _subscriptions = [];

  String? _currentPath;
  bool _playing = false;
  Duration _position = Duration.zero;
  Duration _duration = Duration.zero;
  bool _scanning = false;
  bool _loaded = false;

  @override
  void initState() {
    super.initState();
    _channel.setMethodCallHandler(_handleCall);
    _subscriptions.add(
      _player.positionStream.listen((position) {
        if (!mounted) return;
        setState(() => _position = position);
      }),
    );
    _subscriptions.add(
      _player.durationStream.listen((duration) {
        if (!mounted || duration == null) return;
        setState(() => _duration = duration);
      }),
    );
    _subscriptions.add(
      _player.playerStateStream.listen((state) {
        if (!mounted) return;
        final playing =
            state.playing && state.processingState != ProcessingState.completed;
        if (playing != _playing) {
          setState(() => _playing = playing);
        }
        if (state.processingState == ProcessingState.completed) {
          _playNext();
        }
      }),
    );
    _load();
  }

  @override
  void dispose() {
    for (final subscription in _subscriptions) {
      subscription.cancel();
    }
    _player.dispose();
    super.dispose();
  }

  Future<dynamic> _handleCall(MethodCall call) async {
    if (call.method != 'progress' || !mounted) return null;
    final arguments = call.arguments;
    String? path;
    int percent = 0;
    if (arguments is Map) {
      path = arguments['path']?.toString();
      percent = (arguments['percent'] as num?)?.toInt() ?? 0;
    } else if (arguments is num) {
      percent = arguments.toInt();
    }
    if (path == null) return null;
    final job = _jobs[path];
    if (job == null) return null;
    setState(() => job.progress = percent);
    return null;
  }

  Future<void> _load() async {
    final prefs = await SharedPreferences.getInstance();
    _hidden
      ..clear()
      ..addAll(prefs.getStringList(_hiddenKey) ?? const <String>[]);
    final raw = prefs.getString(_tracksKey);
    if (raw != null && raw.isNotEmpty) {
      try {
        final list = jsonDecode(raw) as List<dynamic>;
        for (final item in list) {
          if (item is! Map) continue;
          final path = item['path']?.toString() ?? '';
          if (path.isEmpty || _hidden.contains(path)) continue;
          _tracks.add(
            _Track(
              path: path,
              title: item['title']?.toString() ?? _titleFromPath(path),
              artist: item['artist']?.toString() ?? '',
            ),
          );
        }
      } catch (_) {}
    }
    if (mounted) {
      setState(() => _loaded = true);
    }
    await _scan(auto: true);
  }

  Future<void> _save() async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString(
      _tracksKey,
      jsonEncode(_tracks.map((track) => track.toJson()).toList()),
    );
    await prefs.setStringList(_hiddenKey, _hidden.toList());
  }

  static String _titleFromPath(String path) {
    final name = path.split(RegExp(r'[\\/]')).last;
    return name.replaceAll(RegExp(r'\.[^.]+$'), '');
  }

  /// 扫描系统音乐目录；auto 为 true 时不弹出「没有找到」提示。
  Future<void> _scan({bool auto = false}) async {
    if (_scanning) return;
    setState(() => _scanning = true);
    List<dynamic> found = const <dynamic>[];
    try {
      found = await _channel.invokeMethod<List<dynamic>>('scanMusic') ??
          const <dynamic>[];
    } on PlatformException catch (error) {
      if (!auto && mounted) {
        _toast(error.message ?? '无法扫描本机音乐');
      }
    } catch (_) {}
    var added = 0;
    final known = _tracks.map((track) => track.path).toSet();
    for (final item in found) {
      if (item is! Map) continue;
      final path = item['path']?.toString() ?? '';
      if (path.isEmpty || known.contains(path) || _hidden.contains(path)) {
        continue;
      }
      known.add(path);
      _tracks.add(
        _Track(
          path: path,
          title: (item['title']?.toString().trim().isNotEmpty ?? false)
              ? item['title'].toString()
              : _titleFromPath(path),
          artist: item['artist']?.toString() ?? '',
        ),
      );
      added++;
    }
    if (!mounted) return;
    setState(() => _scanning = false);
    if (added > 0) {
      await _save();
      if (!auto) {
        _toast('已添加 $added 首本机音乐');
      }
    } else if (!auto) {
      _toast('没有发现新的音乐文件');
    }
  }

  Future<void> _addFiles() async {
    List<dynamic>? paths;
    try {
      paths = await _channel.invokeMethod<List<dynamic>>('pickAudios');
    } on PlatformException catch (error) {
      _toast(error.message ?? '无法读取所选文件');
      return;
    } catch (_) {
      _toast('当前平台暂不支持添加本机音乐');
      return;
    }
    if (paths == null || paths.isEmpty) return;
    final known = _tracks.map((track) => track.path).toSet();
    var added = 0;
    for (final item in paths) {
      final path = item.toString();
      if (path.isEmpty || known.contains(path)) continue;
      known.add(path);
      _hidden.remove(path);
      _tracks.add(_Track(path: path, title: _titleFromPath(path)));
      added++;
    }
    if (!mounted) return;
    setState(() {});
    if (added > 0) {
      await _save();
      _toast('已添加 $added 首音乐');
    }
  }

  Future<void> _remove(_Track track) async {
    if (_currentPath == track.path) {
      await _player.stop();
      _currentPath = null;
      _playing = false;
    }
    _tracks.remove(track);
    _hidden.add(track.path);
    _jobs.remove(track.path);
    if (mounted) setState(() {});
    await _save();
  }

  Future<void> _play(_Track track) async {
    if (_currentPath == track.path) {
      if (_playing) {
        await _player.pause();
      } else {
        unawaited(_player.play());
      }
      return;
    }
    try {
      // 与网页音乐互斥，避免两路声音同时输出。
      await musicHandler?.pause();
      await _player.setFilePath(track.path);
      _currentPath = track.path;
      _position = Duration.zero;
      if (mounted) setState(() {});
      unawaited(_player.play());
    } catch (error) {
      _toast('无法播放这首歌：$error');
    }
  }

  void _playNext() {
    if (_tracks.isEmpty) return;
    final index = _tracks.indexWhere((track) => track.path == _currentPath);
    final next = index < 0 ? 0 : (index + 1) % _tracks.length;
    unawaited(_play(_tracks[next]));
  }

  /// 后台分轨：不打断当前播放，完成后可在本页直接试听。
  Future<void> _separate(_Track track) async {
    final existing = _jobs[track.path];
    if (existing != null && existing.running) return;
    final job = _StemJob()..running = true;
    _jobs[track.path] = job;
    setState(() {});
    try {
      final result = await _channel.invokeMapMethod<String, dynamic>(
        'separate',
        <String, dynamic>{'path': track.path},
      );
      final vocals = result?['vocals']?.toString();
      final inst = result?['instrumental']?.toString();
      if (vocals == null || inst == null) {
        throw StateError('分轨结果为空');
      }
      job
        ..vocals = vocals
        ..instrumental = inst
        ..cached = result?['cached'] == true
        ..progress = 100;
    } on PlatformException catch (error) {
      job.error = error.message ?? '分轨失败';
    } catch (error) {
      job.error = '分轨失败：$error';
    } finally {
      job.running = false;
      if (mounted) setState(() {});
    }
  }

  Future<void> _openStem(_Track track) async {
    final job = _jobs[track.path];
    await Navigator.of(context).push(
      MaterialPageRoute<void>(
        builder: (_) => StemPage(
          title: track.title,
          localPath: track.path,
          vocalsPath: job?.vocals,
          instrumentalPath: job?.instrumental,
        ),
      ),
    );
    if (mounted) setState(() {});
  }

  void _toast(String text) {
    if (!mounted) return;
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(text)));
  }

  String _format(Duration duration) {
    final total = duration.inSeconds;
    final minutes = (total ~/ 60).toString().padLeft(2, '0');
    final seconds = (total % 60).toString().padLeft(2, '0');
    return '$minutes:$seconds';
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(
        title: const Text('本地音乐'),
        actions: [
          IconButton(
            onPressed: _scanning ? null : () => _scan(),
            icon: const Icon(Icons.refresh),
            tooltip: '重新扫描本机音乐',
          ),
          IconButton(
            onPressed: _addFiles,
            icon: const Icon(Icons.add),
            tooltip: '添加音乐文件',
          ),
        ],
      ),
      body: SafeArea(
        child: Column(
          children: [
            Expanded(
              child: !_loaded
                  ? const Center(child: CircularProgressIndicator())
                  : _tracks.isEmpty
                      ? _buildEmpty(context)
                      : ListView.separated(
                          padding: const EdgeInsets.fromLTRB(12, 8, 12, 16),
                          itemCount: _tracks.length,
                          separatorBuilder: (_, __) => const SizedBox(height: 2),
                          itemBuilder: (context, index) =>
                              _buildTrack(context, _tracks[index]),
                        ),
            ),
            if (_currentPath != null) _buildTransport(context),
          ],
        ),
      ),
      floatingActionButton: FloatingActionButton.extended(
        onPressed: _addFiles,
        icon: const Icon(Icons.library_add),
        label: const Text('添加音乐'),
      ),
    );
  }

  Widget _buildEmpty(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    return Center(
      child: Padding(
        padding: const EdgeInsets.all(28),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(Icons.library_music_outlined, size: 52, color: colors.outline),
            const SizedBox(height: 12),
            Text('本机还没有音乐', style: Theme.of(context).textTheme.titleMedium),
            const SizedBox(height: 6),
            Text(
              '点右上角扫描系统音乐目录，或手动添加音频文件。分轨在本机完成，音频不会上传。',
              textAlign: TextAlign.center,
              style: TextStyle(fontSize: 12, color: colors.onSurfaceVariant),
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildTrack(BuildContext context, _Track track) {
    final colors = Theme.of(context).colorScheme;
    final job = _jobs[track.path];
    final current = _currentPath == track.path;
    String subtitle = track.artist.isNotEmpty
        ? track.artist
        : _trackFolder(track.path);
    if (job != null) {
      if (job.running) {
        subtitle = '后台分轨中 ${job.progress}%';
      } else if (job.done) {
        subtitle = job.cached ? '已分轨（本地缓存）可试听' : '分轨完成，可试听';
      } else if (job.error != null) {
        subtitle = job.error!;
      }
    }
    return Material(
      color: current ? colors.primaryContainer.withValues(alpha: 0.45) : Colors.transparent,
      borderRadius: BorderRadius.circular(14),
      child: ListTile(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(14)),
        leading: CircleAvatar(
          backgroundColor: current ? colors.primary : colors.surfaceContainerHighest,
          child: Icon(
            current && _playing ? Icons.graphic_eq : Icons.music_note,
            size: 18,
            color: current ? colors.onPrimary : colors.onSurfaceVariant,
          ),
        ),
        title: Text(
          track.title,
          maxLines: 1,
          overflow: TextOverflow.ellipsis,
          style: TextStyle(
            fontWeight: current ? FontWeight.w700 : FontWeight.w500,
            color: job?.error != null ? colors.error : null,
          ),
        ),
        subtitle: Text(
          subtitle,
          maxLines: 1,
          overflow: TextOverflow.ellipsis,
          style: TextStyle(fontSize: 11, color: colors.onSurfaceVariant),
        ),
        trailing: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (job != null && job.running)
              const SizedBox(
                width: 20,
                height: 20,
                child: CircularProgressIndicator(strokeWidth: 2),
              )
            else if (job != null && job.done)
              TextButton(
                onPressed: () => _openStem(track),
                child: const Text('试听'),
              )
            else
              IconButton(
                onPressed: () => _separate(track),
                icon: const Icon(Icons.graphic_eq),
                tooltip: 'AI 分轨（后台进行，不打断播放）',
              ),
            IconButton(
              onPressed: () => _remove(track),
              icon: const Icon(Icons.close),
              tooltip: '从列表移除',
            ),
          ],
        ),
        onTap: () => _play(track),
      ),
    );
  }

  String _trackFolder(String path) {
    final parts = path.split(RegExp(r'[\\/]'));
    return parts.length > 1 ? parts[parts.length - 2] : '本机文件';
  }

  Widget _buildTransport(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    final track = _tracks.firstWhere(
      (item) => item.path == _currentPath,
      orElse: () => _Track(path: _currentPath ?? '', title: ''),
    );
    final max = _duration.inMilliseconds.toDouble();
    return Container(
      padding: const EdgeInsets.fromLTRB(14, 8, 14, 12),
      decoration: BoxDecoration(
        color: colors.surfaceContainerHighest.withValues(alpha: 0.6),
        border: Border(top: BorderSide(color: colors.outlineVariant)),
      ),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Row(
            children: [
              IconButton(
                onPressed: _playing ? () => _player.pause() : () => _player.play(),
                icon: Icon(_playing ? Icons.pause_circle : Icons.play_circle),
                iconSize: 34,
                color: colors.primary,
              ),
              const SizedBox(width: 4),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      track.title,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: const TextStyle(
                        fontSize: 13,
                        fontWeight: FontWeight.w600,
                      ),
                    ),
                    Text(
                      '${_format(_position)} / ${_format(_duration)}',
                      style: TextStyle(fontSize: 11, color: colors.onSurfaceVariant),
                    ),
                  ],
                ),
              ),
              IconButton(
                onPressed: () => _openStem(track),
                icon: const Icon(Icons.graphic_eq),
                tooltip: 'AI 分轨',
              ),
            ],
          ),
          Slider(
            value: max <= 0
                ? 0
                : _position.inMilliseconds.clamp(0, _duration.inMilliseconds).toDouble(),
            max: max <= 0 ? 1 : max,
            onChanged: max <= 0
                ? null
                : (value) => _player.seek(Duration(milliseconds: value.round())),
          ),
        ],
      ),
    );
  }
}

class _Track {
  _Track({required this.path, required this.title, this.artist = ''});

  final String path;
  final String title;
  final String artist;

  Map<String, dynamic> toJson() => <String, dynamic>{
        'path': path,
        'title': title,
        'artist': artist,
      };
}

class _StemJob {
  bool running = false;
  int progress = 0;
  bool cached = false;
  String? vocals;
  String? instrumental;
  String? error;

  bool get done => vocals != null && instrumental != null;
}
