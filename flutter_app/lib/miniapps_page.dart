import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'package:flutter/material.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'config.dart';
import 'miniapp_model.dart';
import 'miniapp_runner.dart';

class MiniAppsPage extends StatefulWidget {
  const MiniAppsPage({super.key, required this.onLogin});
  final VoidCallback onLogin;
  @override
  State<MiniAppsPage> createState() => _MiniAppsPageState();
}

class _MiniAppsPageState extends State<MiniAppsPage> {
  List<MiniApp> _apps = [];
  Set<String> _favorites = {};
  List<String> _recent = [];
  String _query = '', _filter = '全部';
  String? _error;
  bool _busy = true, _auth = false;
  static const _favoriteKey = 'miniapps.favorites.v1';
  static const _recentKey = 'miniapps.recent.v1';

  @override
  void initState() { super.initState(); _load(); }

  Future<void> _load() async {
    if (_busy && _apps.isNotEmpty) return;
    setState(() { _busy = true; _error = null; _auth = false; });
    final client = HttpClient()..connectionTimeout = const Duration(seconds: 12);
    try {
      final prefs = await SharedPreferences.getInstance();
      final favorites = (prefs.getStringList(_favoriteKey) ?? []).toSet();
      final recent = prefs.getStringList(_recentKey) ?? [];
      if (mounted) setState(() { _favorites = favorites; _recent = recent; });
      final uri = Uri.parse(kServerUrl).resolve('/api/miniapps');
      final cookies = await CookieManager.instance().getCookies(url: WebUri(uri.toString()));
      final request = await client.getUrl(uri).timeout(const Duration(seconds: 15));
      request.followRedirects = false;
      request.headers.set(HttpHeaders.acceptHeader, 'application/json');
      if (cookies.isNotEmpty) request.headers.set(HttpHeaders.cookieHeader,
        cookies.map((cookie) => '${cookie.name}=${cookie.value}').join('; '));
      final response = await request.close().timeout(const Duration(seconds: 15));
      if (response.statusCode == 401 || response.statusCode == 403 ||
          (response.statusCode >= 300 && response.statusCode < 400)) {
        if (mounted) setState(() { _auth = true; _error = '登录后，继续探索你的小程序'; });
        return;
      }
      if (response.statusCode != 200) throw HttpException('HTTP ${response.statusCode}');
      // Bound the catalogue, rather than accumulating an unbounded response.
      final bytes = <int>[];
      await for (final chunk in response.timeout(const Duration(seconds: 15))) {
        bytes.addAll(chunk);
        if (bytes.length > 2 * 1024 * 1024) throw const FormatException('Catalogue too large');
      }
      final text = utf8.decode(bytes);
      if (text.trimLeft().startsWith('<')) {
        if (mounted) setState(() { _auth = true; _error = '请重新登录后刷新目录'; });
        return;
      }
      final apps = MiniApp.parseCatalogue(jsonDecode(text));
      if (mounted) setState(() => _apps = apps);
    } catch (_) {
      if (mounted) setState(() => _error = '目录暂时连接不上，检查网络后再试一次');
    } finally {
      client.close(force: true);
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _favorite(MiniApp app) async {
    setState(() {
      if (!_favorites.remove(app.id)) _favorites.add(app.id);
    });
    final prefs = await SharedPreferences.getInstance();
    await prefs.setStringList(_favoriteKey, _favorites.toList());
  }

  Future<void> _launch(MiniApp app) async {
    if (MiniAppUrlPolicy(Uri.parse(kServerUrl), app.id).resolveLaunch(app.launchUrl) == null) {
      ScaffoldMessenger.of(context).showSnackBar(const SnackBar(content: Text('启动地址校验失败，请刷新目录')));
      return;
    }
    setState(() => _recent = [app.id, ..._recent.where((id) => id != app.id)].take(20).toList());
    final prefs = await SharedPreferences.getInstance();
    await prefs.setStringList(_recentKey, _recent);
    if (!mounted) return;
    await Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => MiniAppRunner(app: app)));
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    final filtered = _apps.where((app) {
      final match = '${app.name} ${app.description}'.toLowerCase().contains(_query.toLowerCase());
      return match && switch (_filter) {
        '游戏' => app.category == 'game', '工具' => app.category == 'tool',
        '收藏' => _favorites.contains(app.id), '最近' => _recent.contains(app.id), _ => true,
      };
    }).toList();
    if (_filter == '最近') filtered.sort((a, b) => _recent.indexOf(a.id).compareTo(_recent.indexOf(b.id)));
    return RefreshIndicator(onRefresh: _load, child: CustomScrollView(
      physics: const AlwaysScrollableScrollPhysics(), slivers: [
        SliverPadding(padding: const EdgeInsets.fromLTRB(20, 20, 20, 0), sliver: SliverToBoxAdapter(
          child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
            Row(children: [
              Expanded(child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                Text('J S S P A C E  /  EXPLORE', style: TextStyle(fontSize: 10, fontWeight: FontWeight.w800, letterSpacing: 2, color: colors.primary)),
                const SizedBox(height: 8),
                Text('发现小程序', style: theme.textTheme.headlineMedium?.copyWith(fontWeight: FontWeight.w800)),
              ])),
              IconButton.filledTonal(onPressed: _busy ? null : _load, tooltip: '刷新目录', icon: const Icon(Icons.refresh_rounded)),
            ]),
            const SizedBox(height: 22),
            Container(width: double.infinity, padding: const EdgeInsets.all(24),
              decoration: BoxDecoration(borderRadius: BorderRadius.circular(28), gradient: const LinearGradient(
                colors: [Color(0xFF103F42), Color(0xFF147D73)], begin: Alignment.topLeft, end: Alignment.bottomRight)),
              child: Stack(children: [
                const Positioned(right: -8, top: -10, child: Icon(Icons.widgets_rounded, size: 110, color: Color(0x224AEBBF))),
                Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                  const Text('小而美，随手打开', style: TextStyle(color: Colors.white, fontSize: 24, fontWeight: FontWeight.w800)),
                  const SizedBox(height: 10),
                  const Text('片刻放松，或让日常更高效。\n轻游戏与实用工具，在这里相遇。', style: TextStyle(color: Color(0xFFD1F3E9), height: 1.7)),
                  const SizedBox(height: 18),
                  Container(padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 7),
                    decoration: BoxDecoration(color: Colors.white.withValues(alpha: .12), borderRadius: BorderRadius.circular(24)),
                    child: Text('${_apps.length} 个应用  ·  即点即用  ·  隔离运行', style: const TextStyle(color: Colors.white, fontSize: 11))),
                ]),
              ])),
            const SizedBox(height: 20),
            TextField(onChanged: (value) => setState(() => _query = value.trim()),
              decoration: const InputDecoration(hintText: '搜索名称或灵感关键词', prefixIcon: Icon(Icons.search_rounded))),
            const SizedBox(height: 14),
            SingleChildScrollView(scrollDirection: Axis.horizontal, child: Row(children: [
              for (final filter in ['全部', '游戏', '工具', '收藏', '最近']) Padding(
                padding: const EdgeInsets.only(right: 8), child: ChoiceChip(label: Text(filter),
                  selected: _filter == filter, onSelected: (_) => setState(() => _filter = filter))),
            ])),
            const SizedBox(height: 20),
            Row(children: [Text(_filter == '全部' ? '为你精选' : '$_filter小程序', style: theme.textTheme.titleLarge?.copyWith(fontWeight: FontWeight.w800)),
              const Spacer(), Text('${filtered.length} 个', style: TextStyle(color: colors.onSurfaceVariant))]),
            const SizedBox(height: 12),
          ]))),
        if (_busy) SliverToBoxAdapter(child: Padding(padding: const EdgeInsets.all(48), child: Column(children: [
          const CircularProgressIndicator(), const SizedBox(height: 16), Text('正在寻找有趣的小世界', style: TextStyle(color: colors.onSurfaceVariant))]))),
        if (!_busy && _error != null) SliverToBoxAdapter(child: _empty(
          _auth ? Icons.lock_person_outlined : Icons.cloud_off_rounded,
          _auth ? '登录，让探索继续' : '暂时失去连接', _error!,
          action: FilledButton.icon(onPressed: _auth ? widget.onLogin : _load,
            icon: Icon(_auth ? Icons.login : Icons.refresh), label: Text(_auth ? '前往登录' : '重新加载')))),
        if (!_busy && _error == null && filtered.isEmpty) SliverToBoxAdapter(child: _empty(
          _query.isNotEmpty ? Icons.search_off_rounded : Icons.auto_awesome_outlined,
          _query.isNotEmpty ? '换个关键词试试' : _filter == '收藏' ? '把喜欢的留在这里' : _filter == '最近' ? '从第一次打开开始' : '好玩的小程序正在路上',
          _filter == '收藏' ? '点击应用右侧的爱心，即可加入收藏。' : _filter == '最近' ? '最近打开的小程序会自动记录在这里。' : '下拉刷新，或切换分类继续探索。')),
        if (!_busy && _error == null) SliverPadding(padding: const EdgeInsets.symmetric(horizontal: 20),
          sliver: SliverList.builder(itemCount: filtered.length, itemBuilder: (context, index) => _appCard(filtered[index]))),
        const SliverToBoxAdapter(child: SizedBox(height: 30)),
      ],
    ));
  }

  Widget _empty(IconData icon, String title, String description, {Widget? action}) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 30, vertical: 36), child: Column(children: [
      Icon(icon, size: 48, color: Theme.of(context).colorScheme.primary), const SizedBox(height: 16),
      Text(title, style: Theme.of(context).textTheme.titleMedium), const SizedBox(height: 8),
      Text(description, textAlign: TextAlign.center, style: TextStyle(color: Theme.of(context).colorScheme.onSurfaceVariant)),
      if (action != null) ...[const SizedBox(height: 20), action],
    ]));

  Widget _appCard(MiniApp app) {
    final colors = Theme.of(context).colorScheme;
    final game = app.category == 'game';
    final tint = game ? colors.tertiary : colors.primary;
    return Card(margin: const EdgeInsets.only(bottom: 12), clipBehavior: Clip.antiAlias, child: InkWell(
      onTap: () => _launch(app), child: Padding(padding: const EdgeInsets.all(16), child: Row(children: [
        Container(width: 64, height: 72, decoration: BoxDecoration(borderRadius: BorderRadius.circular(20),
          gradient: LinearGradient(colors: [tint.withValues(alpha: .2), tint.withValues(alpha: .06)], begin: Alignment.topLeft, end: Alignment.bottomRight)),
          child: Icon(game ? Icons.sports_esports_rounded : Icons.bolt_rounded, size: 34, color: tint)),
        const SizedBox(width: 14),
        Expanded(child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
          Text(app.name, maxLines: 1, overflow: TextOverflow.ellipsis, style: const TextStyle(fontWeight: FontWeight.w800, fontSize: 16)),
          const SizedBox(height: 6), Text(app.description.isEmpty ? '打开，探索属于你的小世界' : app.description,
            maxLines: 2, overflow: TextOverflow.ellipsis, style: TextStyle(color: colors.onSurfaceVariant, fontSize: 12, height: 1.5)),
          const SizedBox(height: 8), Text('${game ? '轻游戏' : '实用工具'}  ·  ${app.version.isEmpty ? '即点即用' : 'v${app.version}'}', style: TextStyle(fontSize: 10, color: tint)),
        ])),
        IconButton(onPressed: () => _favorite(app), tooltip: _favorites.contains(app.id) ? '取消收藏' : '收藏',
          icon: Icon(_favorites.contains(app.id) ? Icons.favorite_rounded : Icons.favorite_border_rounded,
            color: _favorites.contains(app.id) ? colors.primary : colors.outline)),
      ])))) ;
  }
}
