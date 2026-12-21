# Flutter 小程序接入与验证记录

## 实现
- `lib/config.dart` 独立提供既有 `kServerUrl`；后台推送改为直接引用配置，避免从 shell 循环导入。
- `lib/miniapp_model.dart` 解析 schemaVersion=1、跳过畸形行/重复 ID，精确校验同源 `/MiniApps/Run/{id}`。
- `lib/miniapps_page.dart` 原生发现页：分类、搜索、收藏、最近20条、下拉刷新、加载/失败/空目录/登录提示。收藏最近使用 shared_preferences；全部插画/图标本地绘制，不请求目录提供的外网图片。
- API 请求带 WebView 当前 Cookie，禁止自动跟随重定向，302/401/403 和 HTML 登录响应均转为登录提示；目录最大2 MiB。
- `lib/miniapp_runner.dart` 独立 route/WebView，无 shell 注入脚本、通知/音乐/下载等自定义 JS handler；顶层仅允许精确启动 URL，商店 URL 退出。禁止新窗口、原生权限、地理位置、文件访问、混合内容，提供进度、30秒超时、刷新、HTTP/网络错误、系统返回和关闭。
- 生命周期向可信宿主 `window.jsspaceMiniHost?.setActive(bool)` 同步；后台暂停/前台恢复，退出恢复自动屏幕方向。宿主 iframe sandbox 与隔离 SDK 由服务端实现。
- shell 加入「小程序」第五项导航并保留文章/视频/音乐/我的；我的页增加快捷卡，统一 M3 明暗主题、输入框/卡片/导航/加载屏。
- 主 shell 在导航、通知链接、个人页链接处阻止小程序地址复用高权 WebView；所有现有 JS handler 执行前验证顶层同源且不是 `/miniapps/*` 或 `/api/miniapps*`；下载同样校验。

## 本机验证（2026-12-21）
本机 `Get-Command flutter,dart` 无输出；C:/D:/E: 常见 SDK 路径、ADMIN 用户树均未发现 Flutter。完整磁盘查找触及 Windows 保护目录时返回访问拒绝，未修改其 ACL。遵循时限未下载整套 Flutter SDK。

执行：
```
python test/validate_dart_syntax.py
git diff --check -- .
```
输出：
```
PASS lib\android_keepalive.dart
PASS lib\config.dart
PASS lib\downloads.dart
PASS lib\http_download.dart
PASS lib\local_music.dart
PASS lib\main.dart
PASS lib\miniapp_model.dart
PASS lib\miniapp_runner.dart
PASS lib\miniapps_page.dart
PASS lib\music_player.dart
PASS lib\notification_settings.dart
PASS lib\notifications.dart
PASS lib\offline_cache.dart
PASS lib\push_background.dart
PASS lib\stem_page.dart
PASS lib\web_shell.dart
PASS test\miniapp_model_test.dart
17 Dart files parsed; syntax errors: False
```
`git diff --check -- .` 退出0，仅有 main.dart 的 CRLF 提示，没有 whitespace error。
轻量语法检查使用现有 Python/tree-sitter 与安装到 `.validation/packages` 的 tree-sitter-dart（128KB），此目录已忽略。该检查只证明语法树无 ERROR，**不代表 Dart 类型分析、Flutter 编译或单元测试通过**。

已对照 flutter_inappwebview v6.1.5 官方源码确认 controller.pause/resume、stopLoading、evaluateJavascript 的方法签名。

## 配置 SDK 后执行
```
flutter pub get
flutter analyze
flutter test test/miniapp_model_test.dart
```
7组单测覆盖：完整/空目录、畸形行/去重、错误 schema、orientation 回退、合法启动 URL、外源/端口/凭证/协议/编码/路径穿越/额外 query/fragment/其他 ID/原始资源 URL 拒绝、商店退出路径。

## 仍需真实 Android/CI 验证
- 本机未执行 flutter analyze、flutter test 或 APK 编译，没有伪造测试通过记录。
- Android WebView 首次运行、系统返回/进后台、横屏切换、离线重试、Cookie 登录过期与实际服务端小程序 SDK 交互需要设备回归。
- 原生发现页刻意使用本地图标渐变，不展示不可信 cover/icon URL；元数据仍解析保留以便后续受控图片策略。
- 收藏/最近只在当前设备保存，退出站点账号不会清除，不做云同步。
