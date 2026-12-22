# 静水空间小程序框架 · 首版接入与验收

## 本轮范围

在现有 Qt6/CEF 与 Flutter/InAppWebView 加载器上增加 HTML5 小程序和在线轻游戏运行层，复用服务端网页项目包审核体系。
这是一套可扩展首版：发现、目录、运行宿主、隔离 SDK、本地应用数据与生命周期已落地；不是微信 WXML 兼容层，也不包含支付、联机房间、云存档、离线包更新或应用独立账号授权。

## 组件

| 层 | 入口 | 职责 |
| --- | --- | --- |
| 服务端目录 | `GET /api/miniapps`、`GET /api/miniapps/{id}` | 内置应用与审核发布包的版本元数据 |
| Web 应用中心 | `/MiniApps` | 搜索、分类、收藏、最近使用 |
| 可信运行宿主 | `/MiniApps/Run/{id}` | 宿主工具栏、应用 iframe、消息白名单与本地存储 |
| 不可信应用资源 | `/api/miniapps/{id}/assets/*` | 重新检查发布状态并施加 CSP |
| 开发者 SDK | `/miniapps/sdk.js` | `window.jsspaceMini` Promise 接口 |
| Flutter | `flutter_app/lib/miniapps_page.dart`、`miniapp_runner.dart` | 原生发现、收藏、最近使用和独立运行 WebView |
| Windows | `windows_qt/src/miniapp_dialog.cpp` | 独立 CEF 应用中心窗口 |

目录契约：

```json
{
  "schemaVersion": 1,
  "apps": [{
    "id": "memory-match",
    "name": "翻牌记忆",
    "description": "找出相同图案",
    "category": "game",
    "version": "1.0.0",
    "icon": "/miniapps/art/memory-match.svg",
    "cover": "/miniapps/art/memory-match.svg",
    "entryUrl": "/api/miniapps/memory-match/assets/index.html",
    "launchUrl": "/MiniApps/Run/memory-match",
    "orientation": "auto",
    "source": "builtin",
    "scriptsEnabled": true
  }]
}
```

Flutter 只使用严格同源且与应用 ID 一致的 `launchUrl` 启动，绝不将 `entryUrl` 提升至有原生业务权限的主 WebView。
Windows 在侧栏增加“小程序 · 游戏”，同一时间复用一个独立应用中心窗口；已有站点主视图与原功能保持独立。

## 内置应用

- `memory-match`：翻牌记忆小游戏，保存最佳成绩。
- `focus-timer`：专注计时，页面进入后台时暂停。
- `quick-notes`：本地便笺，以小程序 ID 独立存储。

插画使用项目内自有 SVG，无外部图床依赖。

## 发布已有网页包

继续使用站点既有的网页项目包上传与审核流程。
仅同时满足已发布、审核状态 Published、存在 PackageId、没有内联 Html，且可解析 `index.html` 的项目会加入目录。
目录 ID 为 `page-{page.Id}`，首版发布包默认归为“工具”，版本取更新时间。
脚本还需站点 `AllowPageScripts` 和页面 `AllowScripts` 同时开启。
下架后目录、元数据和资源请求都会重新检查发布状态。

`index.html` 可引用同包相对路径资源，若需宿主存储等能力，主动引入 SDK：

```html
<script src="/miniapps/sdk.js"></script>
<script src="./app.js"></script>
```

```js
(async function () {
  const mini = window.jsspaceMini;
  await mini.ready();
  const previous = await mini.getStorage('progress');
  await mini.setStorage('progress', { level: (previous?.level || 0) + 1 });
  await mini.showToast('进度已保存');
  const unsubscribe = mini.onLifecycle(({ state }) => {
    // hidden 时暂停动画/音频/计时；visible 时恢复。
  });
  // 离开时：unsubscribe(); await mini.close();
})();
```

SDK：`ready`、`getSystemInfo`、`getStorage`、`setStorage`、`removeStorage`、`clearStorage`、`getLifecycle`、`showToast`、`close` 返回 Promise。
`onLifecycle(callback)` 返回取消订阅函数。
生命周期状态是 `visible` / `hidden`。
每个应用最多 64 个存储键、总值约 65536 字符；数据在当前设备和 WebView 存储内，不是跨设备云存档。
Flutter 原生列表的收藏/最近使用与网页商店的收藏/最近使用分别保存，首版不做双向同步。

## 隔离边界与首版兼容范围

- 应用运行于仅授予 `allow-scripts` 的 opaque-origin iframe，不授予 `allow-same-origin`、顶层跳转、弹窗、表单或设备权限。
- 宿主核对 iframe `source`、opaque `origin` 和当前会话标识；只支持 SDK 白名单方法，不转发主站账号令牌、Cookie 或原生开放接口。
- CSP 限制应用资源来自自己的资产命名空间；包内 JSON 修复版允许 fetch/XHR 读取本应用 `/api/miniapps/{id}/assets/` 下的静态资源，并以无凭据 CORS 支持 opaque-origin iframe；主站业务 API、外网、worker、嵌套 frame 和表单提交仍受限制。
- Flutter runner 不注册站点通知/下载/音乐等原生 JavaScript handler，限制顶层导航，拒绝设备权限及新窗口。
- Windows MiniAppMode 在 CEF 消息接收处关闭业务桥接、弹窗与下载，并限制顶层同源应用中心路由；所有 CEF 子框架均不接受原生桥接消息。
- 普通主视图直接打开小程序路径也会排除原生桥接信任，避免绕过独立容器。
- 首版针对普通 HTML/CSS/classic JavaScript 应用；修复后支持本包相对路径 JSON fetch，但不等于已兼容所有游戏引擎。ES modules、跨域 API、联网游戏、Worker、第三方 CDN 和完整微信 API 不是本轮兼容目标，需后续设计应用 manifest、网络白名单和能力授权。

## 部署顺序

1. 先部署 `D:\service` 的服务端改动，保留原有 `App_Data` 与主密钥，不覆盖线上数据。
2. 必须同时部署新 `Endpoints/MiniAppApi.cs` 编译产物和完整 `wwwroot/miniapps` 目录；在 `Program.cs` 已增加 `app.MapMiniAppApi()`。
3. 检查 `/api/miniapps` 返回 schemaVersion 1，`/MiniApps` 和三个内置应用可打开。
4. 再发布 Android / Windows 客户端，服务端地址沿用原有构建参数。
5. Qt 与 Android 原生窗口、物理返回键、横竖屏、后台恢复需在对应平台最终构建后验收。

## 测试入口

```powershell
# 服务端（不使用生产 App_Data 运行测试）
dotnet build D:\service\BlogCommunity.csproj -c Release
node --test D:\service\miniapps-validation\sdk-tests.cjs
# HTTP 与真实 Edge 浏览器测试运行步骤见服务端 miniapps-validation 说明

# Flutter（需 Flutter SDK）
cd flutter_app
flutter pub get
flutter test test/miniapp_model_test.dart
flutter analyze

# Windows 导航策略（只需 Qt Core，不需 CEF SDK）
cmake -S windows_qt/tests -B build-miniapp-tests -DCMAKE_PREFIX_PATH=<Qt安装目录>
cmake --build build-miniapp-tests
ctest --test-dir build-miniapp-tests --output-on-failure
```

客户端 CI 已加入 Flutter 小程序模型/导航策略测试和 Windows Qt 导航策略测试。
## 本轮实际验证结果

- 主代理复跑服务端 Release build：0 警告、0 错误。
- 主代理复跑 `node --test D:\service\miniapps-validation\sdk-tests.cjs`：5/5 通过。
- 主代理在 Flutter 目录复跑 `python test/validate_dart_syntax.py`：17 个 Dart 文件语法解析通过。此步骤不是类型检查。
- 服务端代理在隔离临时 contentRoot 中验证 HTTP 目录/搜索/分类/资源状态、发布包准入和脚本双开关，并通过真实 Edge 验证 SDK、应用存储、toast、生命周期和翻牌游戏交互。
- 集成审查发现并修正 macOS 未实现原生 pause/resume 时会阻断 SDK 恢复可见状态的问题：现将原生暂停与 JS 生命周期通知独立处理。
- `git diff --check` 通过。
- 本地 Qt CMake 配置实际尝试后因缺少 Qt6Config.cmake 结束；仓库也未包含 CEF SDK。
- 当前环境未安装 Flutter/Dart SDK，`flutter analyze`、Flutter 单测与 APK 编译尚未执行；Windows EXE 也未构建。
- 新增客户端测试已接入原有 CI；此会话未推送远端或触发 CI，未生成新 APK/EXE，未部署或重启生产服务。

长期复现说明见 [服务端验证说明](<D:/service/miniapps-validation/README.md>)；真实浏览器截图见 [应用中心](<D:/service/miniapps-validation/store-browser.png>)、[便笺运行](<D:/service/miniapps-validation/host-browser.png>)、[翻牌游戏](<D:/service/miniapps-validation/game-browser.png>)。
安卓源码与验证说明见 [Flutter 验证交接](<flutter_app/MINIAPPS_VALIDATION.md>)。

