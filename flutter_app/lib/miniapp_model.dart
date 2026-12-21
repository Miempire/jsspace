/// Pure Dart catalogue contract and launch policy, also used by unit tests.
class MiniApp {
  const MiniApp({required this.id, required this.name, required this.description,
    required this.category, required this.version, required this.icon,
    required this.cover, required this.entryUrl, required this.launchUrl,
    required this.orientation});
  final String id, name, description, category, version, icon, cover,
      entryUrl, launchUrl, orientation;

  factory MiniApp.fromJson(Map<String, dynamic> json) {
    String text(String key) => (json[key] is String ? json[key] as String : '').trim();
    final id = text('id');
    final category = text('category');
    if (!RegExp(r'^[a-zA-Z0-9_-]{1,128}$').hasMatch(id) ||
        text('name').isEmpty || !['game', 'tool'].contains(category)) {
      throw const FormatException('Invalid miniapp metadata');
    }
    return MiniApp(id: id, name: text('name'), description: text('description'),
      category: category, version: text('version'), icon: text('icon'),
      cover: text('cover'), entryUrl: text('entryUrl'), launchUrl: text('launchUrl'),
      orientation: ['portrait', 'landscape', 'auto'].contains(text('orientation'))
          ? text('orientation') : 'auto');
  }

  static List<MiniApp> parseCatalogue(dynamic value) {
    if (value is! Map || value['schemaVersion'] != 1 || value['apps'] is! List) {
      throw const FormatException('Unsupported miniapp catalogue');
    }
    final apps = <MiniApp>[];
    final seen = <String>{};
    for (final item in value['apps'] as List) {
      if (item is! Map<String, dynamic>) continue;
      try {
        final app = MiniApp.fromJson(item);
        if (seen.add(app.id)) apps.add(app);
      } on FormatException { /* A malformed record must not hide healthy apps. */ }
    }
    return apps;
  }
}

class MiniAppUrlPolicy {
  MiniAppUrlPolicy(this.server, this.id);
  final Uri server;
  final String id;
  bool sameOrigin(Uri uri) =>
      ['https', 'http'].contains(uri.scheme) && uri.scheme == server.scheme &&
      uri.host == server.host && uri.port == server.port && uri.userInfo.isEmpty;

  Uri? resolveLaunch(String raw) {
    // Uri parsing/resolution can normalize dot segments (and percent escapes).
    // Check the original spelling first, before that evidence is lost.
    final path = '/MiniApps/Run/$id';
    final absolute = Uri(
      scheme: server.scheme,
      host: server.host,
      port: server.hasPort ? server.port : null,
      path: path,
    ).toString();
    if (raw != path && raw != absolute) return null;
    final uri = Uri.tryParse(raw);
    if (uri == null) return null;
    final target = server.resolveUri(uri);
    return allows(target) ? target : null;
  }

  bool allows(Uri uri) => RegExp(r'^[a-zA-Z0-9_-]{1,128}$').hasMatch(id) &&
      sameOrigin(uri) && uri.path == '/MiniApps/Run/$id' &&
      uri.query.isEmpty && uri.fragment.isEmpty &&
      !uri.toString().contains('%') && !uri.toString().contains('\\');

  bool isStore(Uri uri) => sameOrigin(uri) &&
      (uri.path == '/MiniApps' || uri.path == '/MiniApps/') &&
      uri.query.isEmpty && uri.fragment.isEmpty;
}
