import 'dart:convert';
import 'package:flutter_test/flutter_test.dart';
import 'package:jsspace_client/miniapp_model.dart';

void main() {
  Map<String, dynamic> record({String id = 'memory-match'}) => {
    'id': id, 'name': '记忆翻牌', 'description': '轻松一下', 'category': 'game',
    'version': '1.0', 'icon': '', 'cover': '',
    'entryUrl': '/api/miniapps/$id/assets/index.html',
    'launchUrl': '/MiniApps/Run/$id', 'orientation': 'auto',
  };
  test('schema v1 parses metadata and empty catalogue', () {
    final app = MiniApp.parseCatalogue(jsonDecode(jsonEncode({'schemaVersion': 1, 'apps': [record()]}))).single;
    expect(app.id, 'memory-match');
    expect(app.orientation, 'auto');
    expect(MiniApp.parseCatalogue({'schemaVersion': 1, 'apps': []}), isEmpty);
  });
  test('malformed rows are skipped and duplicates coalesced', () {
    expect(MiniApp.parseCatalogue({'schemaVersion': 1, 'apps': [record(), record(), record(id: '../escape'), null]}), hasLength(1));
  });
  test('unsupported schemas fail explicitly', () {
    expect(() => MiniApp.parseCatalogue({'schemaVersion': 2, 'apps': []}), throwsFormatException);
    expect(() => MiniApp.parseCatalogue('<html>login</html>'), throwsFormatException);
  });
  test('unknown orientation falls back to auto', () {
    expect(MiniApp.fromJson({...record(), 'orientation': 'strange'}).orientation, 'auto');
  });

  final policy = MiniAppUrlPolicy(Uri.parse('https://jsspace.xyz:6443'), 'memory-match');
  test('launch accepts only exact same origin host route', () {
    expect(policy.resolveLaunch('/MiniApps/Run/memory-match')?.host, 'jsspace.xyz');
    expect(policy.resolveLaunch('https://jsspace.xyz:6443/MiniApps/Run/memory-match'), isNotNull);
  });
  test('reject external, credentials, assets, other ids, encoding and schemes', () {
    for (final url in [
      'https://evil.test/MiniApps/Run/memory-match',
      '//evil.test/MiniApps/Run/memory-match',
      'https://jsspace.xyz/MiniApps/Run/memory-match',
      'http://jsspace.xyz:6443/MiniApps/Run/memory-match',
      'https://user@jsspace.xyz:6443/MiniApps/Run/memory-match',
      '/api/miniapps/memory-match/assets/index.html',
      '/MiniApps/Run/quick-notes', '/MiniApps/Run/memory-match/extra',
      '/MiniApps/Run/memory-match?redirect=https://evil.test',
      '/MiniApps/Run/memory-match#fragment',
      '/MiniApps/Run/%6demory-match', '/MiniApps/Run/memory-match%2f..',
      '/MiniApps/Run/other/../memory-match',
      'https://jsspace.xyz:6443/MiniApps/Run/other/../memory-match',
      '/MiniApps/Run/./memory-match',
      '/MiniApps/Run/%2e/memory-match',
      '/MiniApps/Run/memory-match?',
      '/MiniApps/Run/memory-match#',
      r'\evil.test\MiniApps\Run\memory-match',
      'javascript:alert(1)', 'file:///etc/passwd', 'data:text/html,test', '/Login',
    ]) { expect(policy.resolveLaunch(url), isNull, reason: url); }
  });
  test('store is a same origin close target only', () {
    expect(policy.isStore(Uri.parse('https://jsspace.xyz:6443/MiniApps')), isTrue);
    expect(policy.isStore(Uri.parse('https://evil.test/MiniApps')), isFalse);
    expect(policy.isStore(Uri.parse('https://jsspace.xyz:6443/MiniApps?url=x')), isFalse);
    expect(policy.resolveLaunch('/MiniApps'), isNull);
  });
}
