import 'dart:async';
import 'dart:convert';

import 'package:audio_service/audio_service.dart';
import 'package:just_audio/just_audio.dart';

/// 当前的原生音乐播放器。仅在 Android 初始化，其他平台为 null。
JsMusicHandler? musicHandler;

/// 原生播放器初始化失败时的原因，便于在界面上提示排查。
String musicInitError = '';

/// 网页音乐页交给原生播放器的单曲信息。
class MusicTrack {
  const MusicTrack({
    required this.url,
    required this.title,
    required this.artist,
  });

  factory MusicTrack.fromMap(Map<String, dynamic> map) {
    return MusicTrack(
      url: (map['url'] ?? '').toString(),
      title: (map['title'] ?? '').toString(),
      artist: (map['artist'] ?? '').toString(),
    );
  }

  final String url;
  final String title;
  final String artist;
}

/// 接收网页播放请求，用 just_audio 播放并通过通知栏暴露控制。
class JsMusicHandler extends BaseAudioHandler with QueueHandler, SeekHandler {
  JsMusicHandler() {
    _player.playbackEventStream.listen(
      (_) => _broadcast(),
      onError: (Object _, StackTrace __) {},
    );
    _player.processingStateStream.listen((state) {
      if (state != ProcessingState.completed) {
        return;
      }
      final next = _index + 1;
      if (next < _tracks.length) {
        _load(next, autoPlay: true).catchError((_) {});
      } else {
        _broadcast();
      }
    });
    _player.durationStream.listen((duration) {
      final item = _currentItem;
      if (duration == null || item == null || item.duration == duration) {
        return;
      }
      _currentItem = item.copyWith(duration: duration);
      mediaItem.add(_currentItem);
    });
  }

  // just_audio 默认在带 headers 时走本地明文代理（http://127.0.0.1:端口），
  // Android 网络安全策略会拒绝该明文请求，ExoPlayer 会报
  // Cleartext HTTP traffic to 127.0.0.1 not permitted。
  // 改为关闭代理，让 ExoPlayer 直接携带请求头访问媒体地址。
  final AudioPlayer _player = AudioPlayer(useProxyForRequestHeaders: false);
  List<MusicTrack> _tracks = const <MusicTrack>[];
  String _signature = '';
  String _cookieHeader = '';
  int _index = -1;
  PlaybackState _state = PlaybackState();
  MediaItem? _currentItem;

  /// 由 WebView 侧提供，媒体接口需要登录 Cookie 才能访问。
  void setCookieHeader(String value) {
    _cookieHeader = value;
  }

  /// 是否已有原生播放会话（用于判断是否需要向网页回传状态）。
  bool get hasSession => _tracks.isNotEmpty;

  /// 当前原生播放状态快照，由 WebShell 定时推送给网页进度条。
  Map<String, dynamic>? snapshot() {
    if (_tracks.isEmpty) {
      return null;
    }
    final track = _index >= 0 && _index < _tracks.length ? _tracks[_index] : null;
    return <String, dynamic>{
      'playing': _player.playing,
      'position': _player.position.inMilliseconds,
      'duration': _player.duration?.inMilliseconds ?? 0,
      'index': _index,
      'title': track?.title ?? '',
      'artist': track?.artist ?? '',
      'url': track?.url ?? '',
      'state': _player.processingState.name,
    };
  }

  /// 处理网页播放器按钮发来的控制指令。
  Future<void> command(Map<String, dynamic> data) async {
    switch ((data['action'] ?? '').toString()) {
      case 'toggle':
        if (_player.playing) {
          await pause();
        } else {
          await play();
        }
        break;
      case 'play':
        await play();
        break;
      case 'pause':
        await pause();
        break;
      case 'seek':
        final position = (data['position'] as num?)?.toInt() ?? 0;
        await seek(Duration(milliseconds: position));
        break;
      case 'next':
        await skipToNext();
        break;
      case 'previous':
        await skipToPrevious();
        break;
    }
  }

  /// 网页里点击播放时调用，payload 为 {list:[{url,title,artist}], index}。
  ///
  /// 这里只加载当前曲目：单曲加载即使遇到个别格式失败，也不会影响整张列表，
  /// 便于上层捕获错误后回退到网页内播放。
  Future<void> openPlaylist(String payload) async {
    final List<MusicTrack> tracks;
    final int index;
    try {
      final data = jsonDecode(payload) as Map<String, dynamic>;
      final raw = (data['list'] as List?) ?? const <dynamic>[];
      tracks = raw
          .whereType<Map>()
          .map((item) => MusicTrack.fromMap(Map<String, dynamic>.from(item)))
          .where((track) => track.url.isNotEmpty)
          .toList();
      index = (data['index'] as num?)?.toInt() ?? 0;
    } catch (_) {
      throw StateError('音乐播放参数解析失败');
    }
    if (tracks.isEmpty) {
      throw StateError('播放列表为空');
    }

    final safeIndex = index < 0 || index >= tracks.length ? 0 : index;
    final signature = tracks.map((track) => track.url).join('|');

    // 同一列表重复点击播放时直接续播，避免重新从头加载。
    if (signature == _signature && _tracks.isNotEmpty) {
      if (_index == safeIndex) {
        await play();
        return;
      }
      await _load(safeIndex, autoPlay: true);
      return;
    }

    _tracks = tracks;
    _signature = signature;
    queue.add(tracks.map(_mediaItem).toList());
    await _load(safeIndex, autoPlay: true);
  }

  /// 载入指定曲目；加载或解码失败时向外抛出，便于回退到网页播放。
  Future<void> _load(int index, {required bool autoPlay}) async {
    if (_tracks.isEmpty) {
      return;
    }
    final safe = index < 0
        ? 0
        : (index >= _tracks.length ? _tracks.length - 1 : index);
    _index = safe;
    final track = _tracks[safe];
    _currentItem = _mediaItem(track);
    mediaItem.add(_currentItem);
    try {
      // 媒体接口需要登录态，原生播放器不会自动携带 WebView 的 Cookie。
      final headers = <String, String>{};
      if (_cookieHeader.isNotEmpty) {
        headers['Cookie'] = _cookieHeader;
      }
      await _player
          .setAudioSource(
            AudioSource.uri(Uri.parse(track.url), headers: headers),
          )
          .timeout(const Duration(seconds: 20));
    } on TimeoutException {
      await _player.stop();
      rethrow;
    }
    if (autoPlay) {
      // just_audio 的 play() 会在播放结束时才完成，不能阻塞调用方。
      unawaited(_player.play());
    }
  }

  @override
  Future<void> play() async {
    if (_player.processingState == ProcessingState.completed) {
      await _player.seek(Duration.zero);
    }
    unawaited(_player.play());
  }

  @override
  Future<void> pause() => _player.pause();

  @override
  Future<void> seek(Duration position) => _player.seek(position);

  @override
  Future<void> skipToNext() async {
    if (_tracks.length < 2) {
      return;
    }
    try {
      await _load((_index + 1) % _tracks.length, autoPlay: true);
    } catch (_) {}
  }

  @override
  Future<void> skipToPrevious() async {
    if (_tracks.length < 2) {
      return;
    }
    try {
      final previous = (_index - 1 + _tracks.length) % _tracks.length;
      await _load(previous, autoPlay: true);
    } catch (_) {}
  }

  @override
  Future<void> stop() async {
    await _player.stop();
  }

  MediaItem _mediaItem(MusicTrack track) {
    return MediaItem(
      id: track.url,
      title: track.title.isEmpty ? '未命名音频' : track.title,
      artist: track.artist.isEmpty ? '静水空间' : track.artist,
    );
  }

  void _broadcast() {
    final processing = switch (_player.processingState) {
      ProcessingState.idle => AudioProcessingState.idle,
      ProcessingState.loading => AudioProcessingState.loading,
      ProcessingState.buffering => AudioProcessingState.buffering,
      ProcessingState.ready => AudioProcessingState.ready,
      ProcessingState.completed => AudioProcessingState.completed,
    };
    final playing = _player.playing;
    _state = _state.copyWith(
      controls: [
        MediaControl.skipToPrevious,
        playing ? MediaControl.pause : MediaControl.play,
        MediaControl.skipToNext,
      ],
      systemActions: const {MediaAction.seek, MediaAction.stop},
      androidCompactActionIndices: const [0, 1, 2],
      processingState: processing,
      playing: playing,
      updatePosition: _player.position,
      bufferedPosition: _player.bufferedPosition,
      speed: _player.speed,
      queueIndex: _index < 0 ? 0 : _index,
    );
    playbackState.add(_state);
  }
}
