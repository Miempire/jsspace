import 'dart:convert';
import 'dart:math';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_inappwebview/flutter_inappwebview.dart';

class PetBridge {
  static const _channel = MethodChannel('jsspace/pet');
  static Future<dynamic> call(String method, [Map<String, dynamic> params = const {}]) =>
      _channel.invokeMethod(method, params);

  String? _token;
  bool _approved = false;
  bool _asking = false;

  void reset() {
    _token = null;
    _approved = false;
  }

  void dispose() {
    reset();
    _channel.setMethodCallHandler(null);
  }

  void attach(BuildContext context, InAppWebViewController controller, Future<bool> Function() trusted) {
    controller.addJavaScriptHandler(handlerName: 'jsSpacePet', callback: (args) async {
      final token = _token;
      try {
        if (token == null || args.length != 3 || args.first != token || !await trusted()) {
          throw StateError('页面无权访问桌宠');
        }
        final method = args[1] as String;
        final params = Map<String, dynamic>.from(args[2] as Map);
        if (!RegExp(r'^(pet|assets|window|live2d)\.[a-zA-Z]+$').hasMatch(method)) {
          throw UnsupportedError(method);
        }
        if (method == 'pet.followCursor') throw UnsupportedError('安卓不支持全局鼠标跟随');
        if (method == 'live2d.available' && !_approved) {
          final caps = await call(method);
          return {'value': {'available': caps['available'], 'models': caps['available'] == true ? ['Haru'] : []}};
        }
        if (!_approved) {
          if (_asking || !context.mounted || token != _token || ModalRoute.of(context)?.isCurrent != true) {
            throw StateError('请返回页面再试');
          }
          _asking = true;
          try {
            final yes = await showDialog<bool>(context: context, builder: (ctx) => AlertDialog(
              title: const Text('允许此页面使用桌宠？'),
              content: const Text('此页面可在其他应用上方显示桌宠、控制已有桌宠，以及管理桌宠素材库。仅本次页面有效。'),
              actions: [
                TextButton(onPressed: () => Navigator.pop(ctx, false), child: const Text('拒绝')),
                FilledButton(onPressed: () => Navigator.pop(ctx, true), child: const Text('允许')),
              ],
            ));
            if (yes != true || token != _token) throw StateError('未授权');
            _approved = true;
          } finally {
            _asking = false;
          }
        }
        if (token != _token) throw StateError('页面已切换');
        return {'value': await call(method, params)};
      } catch (e) {
        return {'error': e is PlatformException ? e.message ?? e.code : e.toString()};
      }
    });
    _channel.setMethodCallHandler((event) async {
      if (event.method != 'event' || !_approved || !await trusted() || !_approved) return;
      final data = jsonEncode(event.arguments);
      await controller.evaluateJavascript(source: "document.dispatchEvent(new CustomEvent('jsspace-pet-event',{detail:$data}))");
    });
  }

  Future<void> inject(InAppWebViewController controller, String origin) async {
    final random = Random.secure();
    _token = base64UrlEncode(List.generate(24, (_) => random.nextInt(256)));
    _approved = false;
    await controller.evaluateJavascript(source: _script
        .replaceFirst('__ORIGIN__', jsonEncode(origin))
        .replaceFirst('__TOKEN__', jsonEncode(_token)));
  }

  static const _script = r'''
(() => {
  if (top !== window || location.origin !== __ORIGIN__) return;
  const api = window.jsSpace || (window.jsSpace = {});
  const invoke = async (method, params = {}) => {
    const response = await window.flutter_inappwebview.callHandler('jsSpacePet', __TOKEN__, method, params);
    if (!response || response.error) throw Error(response?.error || '桌宠接口不可用');
    return response.value;
  };
  const group = (prefix, names) => Object.fromEntries(names.split(' ').map(name =>
    [name, params => invoke(prefix + '.' + name, params)]));
  const pet = api.pet = group('pet', 'create play defineAnimation animate moveTo moveBy jump shake scale opacity bubble sound followCursor patrol hitbox setClickThrough');
  for (const name of ['stop', 'stopSound', 'state']) pet[name] = id => invoke('pet.' + name, {id});
  pet.say = p => pet.bubble(typeof p === 'string' ? {text:p} : p);
  api.window = Object.assign(group('window','create update list'), {
    close: id => invoke('window.close',{id}),
    moveBy: (id,dx,dy) => invoke('window.moveBy',{id,dx,dy}),
    setClickThrough: (id,on) => invoke('window.update',{id,clickThrough:!!on})
  });
  pet.close = api.window.close;
  api.asset = api.assets = Object.assign(group('assets','pickImages pickAudio download dir'), {
    list: type => invoke('assets.list',{type:type || ''}),
    remove: name => invoke('assets.remove',{name})
  });
  const live = api.live2d = group('live2d','available create pickModel playMotion expression lookAt parameter mouth');
  for (const name of ['state','info','reset']) live[name] = id => invoke('live2d.' + name,{id});
  live.removeModel = name => invoke('live2d.removeModel',{name});
  for (const name of ['close','moveTo','moveBy','jump','scale','opacity','bubble','sound','stopSound']) live[name] = pet[name];
  const listeners = new Set();
  pet.on = (type,fn) => {
    if (typeof type === 'function') {fn=type;type='';}
    const item = {type,fn}; listeners.add(item);
    return () => listeners.delete(item);
  };
  pet.off = (type,fn) => {
    if (typeof type === 'function') {fn=type;type='';}
    for(const l of listeners) if((!type || type===l.type) && (!fn || fn===l.fn)) listeners.delete(l);
  };
  document.addEventListener('jsspace-pet-event', ({detail:{type,id,data}}) => {
    for(const l of listeners) if(!l.type || l.type===type) {
      try { l.fn(data,id,type); } catch (_) {}
    }
  });
  document.dispatchEvent(new Event('jsspace-ready'));
})();
''';
}
