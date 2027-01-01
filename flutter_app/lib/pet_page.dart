import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'pet_bridge.dart';

const _sproutHtml = r'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
html,body,svg{margin:0;width:100%;height:100%;overflow:hidden;background:transparent;user-select:none}
.bud{transform-origin:100px 76px;animation:sway 2.4s ease-in-out infinite alternate}
.puff{animation:float 2.4s ease-in-out infinite alternate}
.eyes{transform-origin:100px 115px;animation:blink 4s infinite}
.shade{transform-origin:100px 178px;animation:fade 2.4s ease-in-out infinite alternate}
@keyframes float{to{transform:translateY(-12px)}}
@keyframes sway{from{transform:rotate(-9deg)}to{transform:rotate(12deg)}}
@keyframes blink{0%,92%,98%,100%{transform:scaleY(1)}95%{transform:scaleY(.08)}}
@keyframes fade{to{transform:scaleX(.68);opacity:.35}}
@media(prefers-reduced-motion:reduce){g,ellipse{animation:none!important}}
</style></head><body>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 200" aria-label="芽团">
<defs><linearGradient id="mint" x2="0" y2="1"><stop stop-color="#fffef0"/><stop offset="1" stop-color="#a2efcd"/></linearGradient></defs>
<ellipse class="shade" cx="100" cy="178" rx="52" ry="7" fill="#164f5138"/>
<g class="puff" stroke="#214c48" stroke-width="4" stroke-linecap="round" stroke-linejoin="round">
<g class="bud"><path fill="#74d68c" d="M100 75Q103 31 62 35Q63 64 99 60Q102 25 143 25Q141 60 101 59Z"/></g>
<path fill="url(#mint)" d="M39 107C46 49 148 43 160 102C183 119 174 142 155 136C142 169 117 168 100 155C79 169 55 165 45 136C23 143 18 120 39 107Z"/>
<g stroke="none" fill="#ff9e94"><ellipse cx="61" cy="127" rx="11" ry="6"/><ellipse cx="139" cy="127" rx="11" ry="6"/></g>
<g class="eyes" fill="#214c48"><ellipse cx="74" cy="115" rx="4" ry="6"/><ellipse cx="126" cy="115" rx="4" ry="6"/></g>
<path fill="none" d="M91 122Q100 134 109 122"/><path stroke="white" d="M60 91Q65 84 74 82"/>
</g></svg></body></html>''';

class PetPage extends StatefulWidget {
  const PetPage({super.key});

  @override
  State<PetPage> createState() => _PetPageState();
}

class _PetPageState extends State<PetPage> with WidgetsBindingObserver {
  bool? _granted;
  bool _busy = false;
  String? _error;
  List<Map> _windows = [];
  List<String> _models = [];

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    _refresh();
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) _refresh();
  }

  Future<void> _refresh() => _run();

  Future<void> _run([Future<void> Function()? action]) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await action?.call();
    } on PlatformException catch (e) {
      if (mounted) _error = e.message ?? '桌宠操作失败';
    } catch (_) {
      if (mounted) _error = '操作未完成，请检查悬浮窗权限后重试。';
    }
    try {
      if (!mounted) return;
      final granted = await PetBridge.call('overlay.status') as bool;
      if (!mounted) return;
      _granted = granted;
      final caps = await PetBridge.call('live2d.available');
      if (!mounted) return;
      _models = (caps['models'] as List).cast<String>();
      final items = await PetBridge.call('window.list') as List;
      if (!mounted) return;
      _windows = items.whereType<Map>().where((item) {
        final id = item['id'];
        return id is String && id.isNotEmpty;
      }).toList();
    } catch (_) {
      if (mounted) _error ??= '无法刷新权限或窗口列表，请稍后重试。';
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  void _create({required bool fromImage}) {
    _run(() async {
      String? path;
      if (fromImage) {
        final result = await PetBridge.call('assets.pickImages', {'multiple': false});
        if (!mounted || result == null) return;
        final files = result['files'] as List;
        if (files.isEmpty) return;
        path = files.first['path'] as String;
        if (path.isEmpty) throw const FormatException();
      }
      final kind = fromImage ? 'image' : 'sprout';
      await PetBridge.call('pet.create', {
        'id': 'pet_${kind}_${DateTime.now().microsecondsSinceEpoch}',
        'title': fromImage ? '图片桌宠' : '芽团',
        'mode': fromImage ? 'sprite' : 'html',
        if (fromImage) 'image': path else 'html': _sproutHtml,
        'width': (144 * MediaQuery.devicePixelRatioOf(context)).round(),
        'height': (144 * MediaQuery.devicePixelRatioOf(context)).round(),
        'transparent': true,
        'draggable': true,
        'clickThrough': false,
      });
    });
  }

  void _summon(String model) {
    final density = MediaQuery.devicePixelRatioOf(context);
    _run(() async {
      await PetBridge.call('live2d.create', {
        'model': model,
        'width': (210 * density).round(),
        'height': (280 * density).round(),
      });
    });
  }

  Future<void> _remove(String model) async {
    final ok = await showDialog<bool>(context: context, builder: (ctx) => AlertDialog(
      title: const Text('删除本地模型？'),
      content: Text('将删除 $model 的导入副本，原 ZIP 文件不受影响。'),
      actions: [
        TextButton(onPressed: () => Navigator.pop(ctx, false), child: const Text('取消')),
        FilledButton(onPressed: () => Navigator.pop(ctx, true), child: const Text('删除')),
      ],
    ));
    if (mounted && ok == true) {
      await _run(() async { await PetBridge.call('live2d.removeModel', {'name': model}); });
    }
  }

  Widget _window(Map item) {
    final id = item['id'] as String;
    final live = item['mode'] == 'live2d';
    final sprite = item['mode'] == 'sprite' || id.startsWith('pet_image_');
    final title = id.startsWith('pet_sprout_') ? '芽团' :
        id.startsWith('pet_image_') ? '图片桌宠' : item['title'] ?? id;
    final visible = item['visible'] != false;
    final through = item['clickThrough'] == true;
    final width = (item['width'] as num?)?.round() ?? 160;
    final height = (item['height'] as num?)?.round() ?? 160;

    void send(String method, [Map<String, dynamic> params = const {}]) {
      _run(() async {
        await PetBridge.call(method, {'id': id, ...params});
      });
    }

    void resize(double factor) => send('window.update', {
      'width': (width * factor).round().clamp(16, 2000),
      'height': (height * factor).round().clamp(16, 2000),
    });

    return Card(
      key: ValueKey(id),
      child: Column(children: [
        ListTile(
          leading: Icon(live ? Icons.face_outlined : sprite ? Icons.image_outlined : Icons.eco_outlined),
          title: Text('$title', maxLines: 1, overflow: TextOverflow.ellipsis),
          subtitle: Text('${visible ? "显示中" : "已隐藏"} · $width × $height'),
          trailing: TextButton(
            onPressed: _busy ? null : () => send('window.close'),
            style: TextButton.styleFrom(foregroundColor: Theme.of(context).colorScheme.error),
            child: const Text('关闭'),
          ),
        ),
        SwitchListTile(
          title: const Text('触摸穿透'),
          subtitle: const Text('开启后可点按下方内容，但不能拖动桌宠'),
          value: through,
          onChanged: _busy ? null : (v) => send('window.update', {'clickThrough': v}),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(12, 0, 12, 12),
          child: Wrap(spacing: 6, children: [
            TextButton(
              onPressed: _busy ? null : () => send('window.update', {'visible': !visible}),
              child: Text(visible ? '隐藏' : '显示'),
            ),
            IconButton(tooltip: '缩小', icon: const Icon(Icons.zoom_out),
              onPressed: _busy ? null : () => resize(.8)),
            IconButton(tooltip: '放大', icon: const Icon(Icons.zoom_in),
              onPressed: _busy ? null : () => resize(1.25)),
            TextButton(
              onPressed: _busy ? null : () => send('window.update', {
                'x': 32, 'y': 120, 'width': 160, 'height': 160,
                'visible': true, 'clickThrough': false,
              }),
              child: const Text('复位'),
            ),
            if (visible) ...[
              if (live) ...[
                TextButton(onPressed: _busy ? null : () => send('live2d.playMotion'), child: const Text('动作')),
                TextButton(onPressed: _busy ? null : () => send('live2d.expression', {'random': true}), child: const Text('换表情')),
                TextButton(onPressed: _busy ? null : () => send('live2d.reset'), child: const Text('重置姿态')),
              ],
              TextButton(onPressed: _busy ? null : () => send('pet.jump'), child: const Text('跳跃')),
              TextButton(onPressed: _busy ? null : () => send('pet.shake'), child: const Text('摇摆')),
            ],
          ]),
        ),
      ]),
    );
  }

  @override
  Widget build(BuildContext context) {
    final ready = _granted == true && !_busy;
    final theme = Theme.of(context);
    return Scaffold(
      appBar: AppBar(title: const Text('桌宠管理'), actions: [
        IconButton(tooltip: '刷新', onPressed: _busy ? null : _refresh, icon: const Icon(Icons.refresh)),
      ]),
      body: SafeArea(child: RefreshIndicator(
        onRefresh: _refresh,
        child: ListView(
          physics: const AlwaysScrollableScrollPhysics(),
          padding: const EdgeInsets.all(16),
          children: [
            SizedBox(height: 3, child: _busy ? const LinearProgressIndicator() : null),
            if (_error != null) ListTile(
              title: Text(_error!, style: TextStyle(color: theme.colorScheme.error)),
              trailing: TextButton(onPressed: _busy ? null : _refresh, child: const Text('刷新')),
            ),
            Card(
              color: theme.colorScheme.secondaryContainer,
              child: ListTile(
                leading: Icon(_granted == true ? Icons.verified_outlined : Icons.layers_outlined),
                title: const Text('悬浮窗权限'),
                subtitle: Text(switch (_granted) {
                  true => '已授权，可在其他应用上方显示桌宠',
                  false => '请在系统设置中允许悬浮显示',
                  null => _busy ? '正在检查权限…' : '权限状态未知',
                }),
                trailing: _granted == true ? null : FilledButton(
                  onPressed: _busy ? null : () => _run(() async {
                    await PetBridge.call('overlay.request');
                  }),
                  child: const Text('去授权'),
                ),
              ),
            ),
            const SizedBox(height: 20),
            Text('添加桌宠', style: theme.textTheme.titleMedium),
            Card(child: Column(children: [
              ListTile(
                leading: const Icon(Icons.eco_outlined),
                title: const Text('芽团'),
                subtitle: const Text('会眨眼、随风轻晃的薄荷小团子'),
                trailing: const Icon(Icons.add_circle_outline),
                enabled: ready,
                onTap: ready ? () => _create(fromImage: false) : null,
              ),
              const Divider(height: 1, indent: 56),
              ListTile(
                leading: const Icon(Icons.add_photo_alternate_outlined),
                title: const Text('导入图片'),
                subtitle: const Text('从本机选择一张图片作为桌宠'),
                trailing: const Icon(Icons.chevron_right),
                enabled: ready,
                onTap: ready ? () => _create(fromImage: true) : null,
              ),
            ])),
            const SizedBox(height: 20),
            Text('Live2D 模型', style: theme.textTheme.titleMedium),
            Card(child: Column(children: [
              for (final name in _models)
                ListTile(
                  leading: const Icon(Icons.face_outlined),
                  title: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
                  subtitle: Text(name == 'Haru' ? '内置模型 · 离线可用' : '本地模型'),
                  trailing: Row(mainAxisSize: MainAxisSize.min, children: [
                    if (name != 'Haru') IconButton(tooltip: '删除模型', icon: const Icon(Icons.delete_outline),
                        onPressed: _busy ? null : () => _remove(name)),
                    TextButton(onPressed: ready ? () => _summon(name) : null, child: const Text('召唤')),
                  ]),
                ),
              ListTile(
                leading: const Icon(Icons.folder_zip_outlined),
                title: Text(_models.isEmpty ? 'Live2D 资源未就绪' : '导入模型 ZIP'),
                subtitle: const Text('包含 model3.json、moc3 和纹理，最大 64 MB'),
                enabled: !_busy && _models.isNotEmpty,
                onTap: () => _run(() async { await PetBridge.call('live2d.pickModel'); }),
              ),
            ])),
            const SizedBox(height: 20),
            Text('运行中的窗口 · ${_windows.length}', style: theme.textTheme.titleMedium),
            if (_windows.isEmpty && !_busy && _error == null)
              const Padding(padding: EdgeInsets.all(24), child: Center(child: Text('还没有运行中的桌宠'))),
            ..._windows.map(_window),
          ],
        ),
      )),
    );
  }
}
