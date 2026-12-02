import 'dart:async';
import 'dart:convert';

import 'package:audio_service/audio_service.dart';
import 'package:just_audio/just_audio.dart';

/// 当前的原生音乐播放器。仅在 Android 初始化，其他平台为 null。
JsMusicHandler? musicHandler;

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
    _player.currentIndexStream.listen((index) {
      final current = index;
      if (current == null || current < 0 || current >= _tracks.length) {
        return;
      }
      _currentItem = _mediaItem(_tracks[current]);
      mediaItem.add(_currentItem);
      _broadcast();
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

  final AudioPlayer _player = AudioPlayer();
  List<MusicTrack> _tracks = const <MusicTrack>[];
  String _signature = '';
  PlaybackState _state = PlaybackState();
  MediaItem? _currentItem;

  /// 网页里点击播放时调用，payload 为 {list:[{url,title,artist}], index}。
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
      return;
    }
    if (tracks.isEmpty) {
      return;
    }

    final safeIndex = index < 0 || index >= tracks.length ? 0 : index;
    final signature = tracks.map((track) => track.url).join('|');

    // 同一列表重复点击播放时直接续播，避免重新从头加载。
    if (signature == _signature &&
        _tracks.isNotEmpty &&
        _player.audioSource != null) {
      if (_player.currentIndex == safeIndex) {
        await _player.play();
        return;
      }
      await _player.seek(Duration.zero, index: safeIndex);
      await _player.play();
      return;
    }

    _tracks = tracks;
    _signature = signature;
    await queue.addAll(tracks.map(_mediaItem));
    await _player.setAudioSource(
      ConcatenatingAudioSource(
        useLazyPreparation: true,
        children: [
          for (final track in tracks) AudioSource.uri(Uri.parse(track.url)),
        ],
      ),
      initialIndex: safeIndex,
      initialPosition: Duration.zero,
    );
    await _player.play();
  }

  @override
  Future<void> play() => _player.play();

  @override
  Future<void> pause() => _player.pause();

  @override
  Future<void> seek(Duration position) => _player.seek(position);

  @override
  Future<void> skipToNext() async {
    if (_tracks.length < 2) {
      return;
    }
    final next = ((_player.currentIndex ?? 0) + 1) % _tracks.length;
    await _player.seek(Duration.zero, index: next);
    await _player.play();
  }

  @override
  Future<void> skipToPrevious() async {
    if (_tracks.length < 2) {
      return;
    }
    final current = _player.currentIndex ?? 0;
    final previous = (current - 1 + _tracks.length) % _tracks.length;
    await _player.seek(Duration.zero, index: previous);
    await _player.play();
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
      ProcessingState.idle => MediaProcessingState.idle,
      ProcessingState.loading => MediaProcessingState.loading,
      ProcessingState.buffering => MediaProcessingState.buffering,
      ProcessingState.ready => MediaProcessingState.ready,
      ProcessingState.completed => MediaProcessingState.completed,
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
      queueIndex: _player.currentIndex ?? 0,
    );
    playbackState.add(_state);
  }
}
