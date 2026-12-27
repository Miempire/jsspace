import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';

import 'config.dart';

/// 站点外观预设对应的安卓端固定深色配色。
///
/// 安卓端为了省电不做颜色动画：动态主题直接取其基准色，浅色主题取配对的深色系，
/// 其余深色主题取网页探测到的实际色值（含站长在后台自定义的覆盖色）。
class SitePalette {
  const SitePalette({
    required this.key,
    required this.bg,
    required this.surface,
    required this.surface2,
    required this.surface3,
    required this.border,
    required this.text,
    required this.muted,
    required this.accent,
    required this.accentDim,
    required this.accentInk,
    required this.blue,
    required this.danger,
  });

  final String key;
  final Color bg;
  final Color surface;
  final Color surface2;
  final Color surface3;
  final Color border;
  final Color text;
  final Color muted;
  final Color accent;
  final Color accentDim;
  final Color accentInk;
  final Color blue;
  final Color danger;

  static const SitePalette classic = SitePalette(
    key: 'classic',
    bg: Color(0xFF0A0F14),
    surface: Color(0xFF111821),
    surface2: Color(0xFF16202B),
    surface3: Color(0xFF1C2836),
    border: Color(0xFF233241),
    text: Color(0xFFE7EEF5),
    muted: Color(0xFF90A4B5),
    accent: Color(0xFF5EEAD4),
    accentDim: Color(0xFF2DD4BF),
    accentInk: Color(0xFF04211C),
    blue: Color(0xFF8BA7FF),
    danger: Color(0xFFF87171),
  );

  static const SitePalette aurora = SitePalette(
    key: 'aurora',
    bg: Color(0xFF0B0A18),
    surface: Color(0xFF131126),
    surface2: Color(0xFF1A1730),
    surface3: Color(0xFF221E3D),
    border: Color(0xFF2C2750),
    text: Color(0xFFECEAFF),
    muted: Color(0xFFA3A0C4),
    accent: Color(0xFFC4B5FD),
    accentDim: Color(0xFFA78BFA),
    accentInk: Color(0xFF1B1235),
    blue: Color(0xFF7DD3FC),
    danger: Color(0xFFFB7185),
  );

  static const SitePalette sunset = SitePalette(
    key: 'sunset',
    bg: Color(0xFF140D0B),
    surface: Color(0xFF1D1411),
    surface2: Color(0xFF261A16),
    surface3: Color(0xFF31211B),
    border: Color(0xFF3D2A22),
    text: Color(0xFFF6EBE4),
    muted: Color(0xFFBFA698),
    accent: Color(0xFFFB923C),
    accentDim: Color(0xFFF97316),
    accentInk: Color(0xFF2A1204),
    blue: Color(0xFFFCD34D),
    danger: Color(0xFFF87171),
  );

  static const SitePalette forest = SitePalette(
    key: 'forest',
    bg: Color(0xFF0A120E),
    surface: Color(0xFF111C16),
    surface2: Color(0xFF17261E),
    surface3: Color(0xFF1E3228),
    border: Color(0xFF274233),
    text: Color(0xFFEBF5EF),
    muted: Color(0xFF9BB5A6),
    accent: Color(0xFF86EFAC),
    accentDim: Color(0xFF4ADE80),
    accentInk: Color(0xFF052E16),
    blue: Color(0xFF7DD3FC),
    danger: Color(0xFFF87171),
  );

  static const SitePalette midnight = SitePalette(
    key: 'midnight',
    bg: Color(0xFF070B12),
    surface: Color(0xFF0D1420),
    surface2: Color(0xFF121B2B),
    surface3: Color(0xFF182336),
    border: Color(0xFF223047),
    text: Color(0xFFE6EDF7),
    muted: Color(0xFF8EA0B8),
    accent: Color(0xFF7DD3FC),
    accentDim: Color(0xFF38BDF8),
    accentInk: Color(0xFF082F49),
    blue: Color(0xFFA5B4FC),
    danger: Color(0xFFFB7185),
  );

  static const SitePalette emerald = SitePalette(
    key: 'emerald-flow',
    bg: Color(0xFF06120F),
    surface: Color(0xFF0B1A16),
    surface2: Color(0xFF112520),
    surface3: Color(0xFF18332C),
    border: Color(0xFF21463C),
    text: Color(0xFFE8F7F1),
    muted: Color(0xFF93B8AA),
    accent: Color(0xFF34D399),
    accentDim: Color(0xFF10B981),
    accentInk: Color(0xFF04251A),
    blue: Color(0xFF22D3EE),
    danger: Color(0xFFFB7185),
  );

  static const SitePalette neon = SitePalette(
    key: 'neon-wave',
    bg: Color(0xFF12061A),
    surface: Color(0xFF1A0C26),
    surface2: Color(0xFF231233),
    surface3: Color(0xFF2E1A42),
    border: Color(0xFF3B2454),
    text: Color(0xFFF2EBFF),
    muted: Color(0xFFB3A2CF),
    accent: Color(0xFFF472B6),
    accentDim: Color(0xFFEC4899),
    accentInk: Color(0xFF2B0A1D),
    blue: Color(0xFF818CF8),
    danger: Color(0xFFFB7185),
  );

  /// 预设 key → 固定深色配色：浅色与动态预设映射到配对的深色系。
  static SitePalette byKey(String key) {
    switch (key) {
      case 'aurora':
      case 'aurora-flow':
        return aurora;
      case 'sunset':
      case 'sunset-flow':
        return sunset;
      case 'forest':
        return forest;
      case 'midnight':
        return midnight;
      case 'emerald-flow':
        return emerald;
      case 'neon-wave':
      case 'dawn-flow':
        return neon;
      case 'paper':
      case 'classic':
      default:
        return classic;
    }
  }

  static Color? _parseColor(Object? raw) {
    final text = (raw ?? '').toString().trim().toLowerCase();
    if (text.isEmpty) {
      return null;
    }
    if (text.startsWith('#')) {
      var hex = text.substring(1);
      if (hex.length == 3) {
        hex = hex.split('').map((c) => '$c$c').join();
      }
      if (hex.length == 8) {
        hex = hex.substring(0, 6);
      }
      if (hex.length == 6 && RegExp(r'^[0-9a-f]{6}$').hasMatch(hex)) {
        return Color(int.parse(hex, radix: 16) | 0xFF000000);
      }
      return null;
    }
    // 兼容浏览器计算样式里的 rgb(r, g, b) / rgba(r, g, b, a) 写法。
    final match =
        RegExp(r'^rgba?\(\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})').firstMatch(text);
    if (match != null) {
      int channel(String? value) => (int.tryParse(value ?? '') ?? 0).clamp(0, 255);
      return Color.fromARGB(255, channel(match.group(1)), channel(match.group(2)),
          channel(match.group(3)));
    }
    return null;
  }

  /// 用网页探测到的色值覆盖（站长自定义配色时生效）。
  SitePalette overrideColors(Map? colors) {
    if (colors == null) {
      return this;
    }
    Color pick(String name, Color fallback) {
      final parsed = _parseColor(colors[name]);
      return parsed ?? fallback;
    }

    return SitePalette(
      key: key,
      bg: pick('bg', bg),
      surface: pick('surface', surface),
      surface2: pick('surface2', surface2),
      surface3: pick('surface3', surface3),
      border: pick('border', border),
      text: pick('text', text),
      muted: pick('muted', muted),
      accent: pick('accent', accent),
      accentDim: pick('accentDim', accentDim),
      accentInk: pick('accentInk', accentInk),
      blue: pick('blue', blue),
      danger: pick('danger', danger),
    );
  }

  Map<String, dynamic> toJson() => <String, dynamic>{
        'key': key,
        'bg': bg.toARGB32(),
        'surface': surface.toARGB32(),
        'surface2': surface2.toARGB32(),
        'surface3': surface3.toARGB32(),
        'border': border.toARGB32(),
        'text': text.toARGB32(),
        'muted': muted.toARGB32(),
        'accent': accent.toARGB32(),
        'accentDim': accentDim.toARGB32(),
        'accentInk': accentInk.toARGB32(),
        'blue': blue.toARGB32(),
        'danger': danger.toARGB32(),
      };

  static SitePalette? fromJson(Object? raw) {
    if (raw is! Map) {
      return null;
    }
    final key = (raw['key'] ?? '').toString();
    if (key.isEmpty) {
      return null;
    }
    int read(String name, Color fallback) {
      final value = raw[name];
      return value is int ? value : fallback.toARGB32();
    }

    final base = byKey(key);
    return SitePalette(
      key: key,
      bg: Color(read('bg', base.bg)),
      surface: Color(read('surface', base.surface)),
      surface2: Color(read('surface2', base.surface2)),
      surface3: Color(read('surface3', base.surface3)),
      border: Color(read('border', base.border)),
      text: Color(read('text', base.text)),
      muted: Color(read('muted', base.muted)),
      accent: Color(read('accent', base.accent)),
      accentDim: Color(read('accentDim', base.accentDim)),
      accentInk: Color(read('accentInk', base.accentInk)),
      blue: Color(read('blue', base.blue)),
      danger: Color(read('danger', base.danger)),
    );
  }

  bool sameAs(SitePalette other) =>
      key == other.key &&
      bg == other.bg &&
      surface == other.surface &&
      surface2 == other.surface2 &&
      surface3 == other.surface3 &&
      border == other.border &&
      text == other.text &&
      muted == other.muted &&
      accent == other.accent &&
      accentDim == other.accentDim &&
      accentInk == other.accentInk &&
      blue == other.blue &&
      danger == other.danger;
}

/// 全局当前配色，MaterialApp 监听它重建主题。
final ValueNotifier<SitePalette> sitePalette =
    ValueNotifier<SitePalette>(SitePalette.classic);

/// 站点外观的读取、缓存与更新。
class SiteTheme {
  static const String _prefsKey = 'sitePalette.v1';

  /// 启动时读取上次缓存的外观，首帧就使用正确的固定深色配色。
  static Future<void> load() async {
    try {
      final prefs = await SharedPreferences.getInstance();
      final raw = prefs.getString(_prefsKey);
      if (raw == null || raw.isEmpty) {
        return;
      }
      final palette = SitePalette.fromJson(jsonDecode(raw));
      if (palette != null) {
        sitePalette.value = palette;
      }
    } catch (_) {}
  }

  /// 启动时直接向站点拉一次当前外观，网页还没加载完原生界面就能用上正确配色。
  static bool _refreshing = false;

  static Future<void> refreshFromServer() async {
    if (_refreshing) {
      return;
    }
    _refreshing = true;
    try {
      final res = await http.get(
        Uri.parse('$kServerUrl/api/site/theme'),
        headers: const {'Accept': 'application/json'},
      ).timeout(const Duration(seconds: 6));
      if (res.statusCode == 200 && res.body.isNotEmpty) {
        await applyProbe(res.body);
      }
    } catch (_) {
    } finally {
      _refreshing = false;
    }
  }

  /// 网页探测脚本回传的当前外观。
  ///
  /// 动态主题（theme-flow）与浅色主题一律换成配对的固定深色系，省电且避免频闪；
  /// 其余深色主题直接使用页面实际色值，保留站长自定义配色。
  static Future<void> applyProbe(String payload) async {
    try {
      final decoded = jsonDecode(payload);
      if (decoded is! Map) {
        return;
      }
      final data = Map<String, dynamic>.from(decoded);
      final key = (data['key'] ?? '').toString().trim().toLowerCase();
      final animated = data['animated'] == true;
      final light = data['light'] == true;
      final rawColors = data['colors'];
      final colors = rawColors is Map ? rawColors : null;
      if (key.isEmpty && (colors == null || colors.isEmpty)) {
        return;
      }
      final base = SitePalette.byKey(key);
      final next = (animated || light) ? base : base.overrideColors(colors);
      if (next.sameAs(sitePalette.value)) {
        return;
      }
      sitePalette.value = next;
      final prefs = await SharedPreferences.getInstance();
      await prefs.setString(_prefsKey, jsonEncode(next.toJson()));
    } catch (_) {}
  }
}
