import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'main.dart' show scaffoldMessengerKey;
import 'share_receiver.dart';
import 'share_upload.dart';

/// 其他应用分享进来的内容：确认清单后按类型上传到站点对应位置。
Future<void> showShareSheet(
  BuildContext context,
  SharedPayload payload, {
  required Future<String> Function() readCsrf,
  required void Function(String path) openPath,
}) {
  return showModalBottomSheet<void>(
    context: context,
    isScrollControlled: true,
    showDragHandle: true,
    builder: (_) => _ShareSheet(payload: payload, readCsrf: readCsrf, openPath: openPath),
  );
}

class _ShareSheet extends StatefulWidget {
  const _ShareSheet({required this.payload, required this.readCsrf, required this.openPath});

  final SharedPayload payload;
  final Future<String> Function() readCsrf;
  final void Function(String path) openPath;

  @override
  State<_ShareSheet> createState() => _ShareSheetState();
}

class _ShareSheetState extends State<_ShareSheet> {
  bool _busy = false;
  String _status = '';
  String _error = '';
  double _progress = 0;

  List<SharedFile> get _media => widget.payload.files.where((f) => f.isMedia).toList();
  List<SharedFile> get _audio => widget.payload.files.where((f) => f.isAudio).toList();
  List<SharedFile> get _others =>
      widget.payload.files.where((f) => !f.isMedia && !f.isAudio).toList();

  static String _formatSize(int bytes) {
    if (bytes <= 0) return '';
    if (bytes < 1024) return '$bytes B';
    if (bytes < 1024 * 1024) return '${(bytes / 1024).toStringAsFixed(1)} KB';
    if (bytes < 1024 * 1024 * 1024) return '${(bytes / 1024 / 1024).toStringAsFixed(1)} MB';
    return '${(bytes / 1024 / 1024 / 1024).toStringAsFixed(2)} GB';
  }

  static void _deleteQuietly(SharedFile file) {
    try {
      final target = File(file.path);
      if (target.existsSync()) target.deleteSync();
    } catch (_) {}
  }

  void _openLink(String url) {
    Navigator.of(context).pop();
    widget.openPath(url);
  }

  void _copyText() {
    Clipboard.setData(ClipboardData(text: widget.payload.text));
    Navigator.of(context).pop();
    scaffoldMessengerKey.currentState?.showSnackBar(
      const SnackBar(content: Text('已复制分享的文本')),
    );
  }

  Future<void> _upload(List<SharedFile> files, String kind) async {
    if (_busy || files.isEmpty) return;
    setState(() {
      _busy = true;
      _error = '';
      _status = '正在准备上传…';
      _progress = 0;
    });
    final csrf = await widget.readCsrf();
    if (csrf.isEmpty) {
      if (!mounted) return;
      setState(() {
        _busy = false;
        _error = '页面校验信息获取失败，请先打开站点页面后重试';
      });
      return;
    }
    var done = 0;
    try {
      for (final file in files) {
        if (!mounted) return;
        setState(() {
          _status = '正在上传 ${done + 1}/${files.length}：${file.name}';
        });
        void onProgress(int percent) {
          if (!mounted) return;
          setState(() {
            final value = (done + percent / 100) / files.length;
            _progress = value.clamp(0.0, 1.0).toDouble();
          });
        }

        if (kind == 'media') {
          await ShareUploader.uploadMedia(file, csrf, onProgress: onProgress);
        } else if (kind == 'music') {
          await ShareUploader.uploadMusic(file, csrf, onProgress: onProgress);
        } else {
          await ShareUploader.uploadFile(file, csrf);
        }
        done += 1;
        _deleteQuietly(file);
      }
      if (!mounted) return;
      final path = kind == 'media' ? '/Library' : (kind == 'music' ? '/Music' : '/Resources');
      Navigator.of(context).pop();
      widget.openPath(path);
      scaffoldMessengerKey.currentState?.showSnackBar(
        SnackBar(content: Text('已上传 $done 个文件')),
      );
    } catch (err) {
      if (!mounted) return;
      setState(() {
        _busy = false;
        _error = err.toString().replaceFirst('Exception: ', '');
      });
    }
  }

  Widget _fileIcon(SharedFile file) {
    final colors = Theme.of(context).colorScheme;
    if (file.isImage) return Icon(Icons.image_outlined, color: colors.primary);
    if (file.isVideo) return Icon(Icons.videocam_outlined, color: colors.primary);
    if (file.isAudio) return Icon(Icons.audiotrack_outlined, color: colors.primary);
    return Icon(Icons.insert_drive_file_outlined, color: colors.onSurfaceVariant);
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    final payload = widget.payload;
    final media = _media;
    final audio = _audio;
    final others = _others;
    final url = payload.firstUrl;

    return SafeArea(
      child: Padding(
        padding: EdgeInsets.fromLTRB(20, 4, 20, 16 + MediaQuery.of(context).viewInsets.bottom),
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Row(
                children: [
                  Icon(Icons.share_outlined, size: 20, color: colors.primary),
                  const SizedBox(width: 8),
                  Text('来自其他应用的分享', style: theme.textTheme.titleMedium?.copyWith(fontWeight: FontWeight.w700)),
                ],
              ),
              if (payload.text.isNotEmpty) ...[
                const SizedBox(height: 12),
                Container(
                  padding: const EdgeInsets.all(12),
                  decoration: BoxDecoration(
                    color: colors.surfaceContainerHigh,
                    borderRadius: BorderRadius.circular(14),
                    border: Border.all(color: colors.outlineVariant),
                  ),
                  child: Text(
                    payload.text,
                    maxLines: 4,
                    overflow: TextOverflow.ellipsis,
                    style: TextStyle(color: colors.onSurface, fontSize: 13.5, height: 1.5),
                  ),
                ),
                const SizedBox(height: 8),
                Align(
                  alignment: Alignment.centerLeft,
                  child: url != null
                      ? FilledButton.tonalIcon(
                          onPressed: _busy ? null : () => _openLink(url),
                          icon: const Icon(Icons.open_in_new, size: 18),
                          label: const Text('打开链接'),
                        )
                      : OutlinedButton.icon(
                          onPressed: _busy ? null : _copyText,
                          icon: const Icon(Icons.copy_rounded, size: 16),
                          label: const Text('复制文本'),
                        ),
                ),
              ],
              if (payload.files.isNotEmpty) ...[
                const SizedBox(height: 12),
                ConstrainedBox(
                  constraints: const BoxConstraints(maxHeight: 220),
                  child: ListView.separated(
                    shrinkWrap: true,
                    itemCount: payload.files.length,
                    separatorBuilder: (_, __) => const SizedBox(height: 6),
                    itemBuilder: (_, index) {
                      final file = payload.files[index];
                      return Row(
                        children: [
                          _fileIcon(file),
                          const SizedBox(width: 10),
                          Expanded(
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text(file.name, maxLines: 1, overflow: TextOverflow.ellipsis, style: const TextStyle(fontSize: 13.5)),
                                if (file.size > 0)
                                  Text(_formatSize(file.size), style: TextStyle(fontSize: 11.5, color: colors.onSurfaceVariant)),
                              ],
                            ),
                          ),
                        ],
                      );
                    },
                  ),
                ),
                const SizedBox(height: 14),
                if (media.isNotEmpty)
                  _actionButton(
                    icon: Icons.video_library_outlined,
                    label: '上传到素材库（${media.length}）',
                    primary: true,
                    onTap: () => _upload(media, 'media'),
                  ),
                if (audio.isNotEmpty) ...[
                  if (media.isNotEmpty) const SizedBox(height: 8),
                  _actionButton(
                    icon: Icons.music_note_outlined,
                    label: '上传到音乐（${audio.length}）',
                    primary: media.isEmpty,
                    onTap: () => _upload(audio, 'music'),
                  ),
                ],
                if (others.isNotEmpty) ...[
                  if (media.isNotEmpty || audio.isNotEmpty) const SizedBox(height: 8),
                  _actionButton(
                    icon: Icons.folder_outlined,
                    label: '上传到文件页（${others.length}）',
                    primary: media.isEmpty && audio.isEmpty,
                    onTap: () => _upload(others, 'files'),
                  ),
                ],
              ],
              if (_busy) ...[
                const SizedBox(height: 14),
                LinearProgressIndicator(value: _progress > 0 ? _progress : null),
                const SizedBox(height: 8),
                Text(_status, style: TextStyle(fontSize: 12.5, color: colors.onSurfaceVariant)),
              ],
              if (_error.isNotEmpty) ...[
                const SizedBox(height: 12),
                Text(_error, style: TextStyle(fontSize: 13, color: colors.error)),
              ],
            ],
          ),
        ),
      ),
    );
  }

  Widget _actionButton({
    required IconData icon,
    required String label,
    required bool primary,
    required VoidCallback onTap,
  }) {
    final child = Row(
      mainAxisAlignment: MainAxisAlignment.center,
      children: [
        Icon(icon, size: 18),
        const SizedBox(width: 8),
        Flexible(child: Text(label, overflow: TextOverflow.ellipsis)),
      ],
    );
    final onPressed = _busy ? null : onTap;
    return SizedBox(
      height: 46,
      child: primary
          ? FilledButton(onPressed: onPressed, child: child)
          : OutlinedButton(onPressed: onPressed, child: child),
    );
  }
}
