# 跑步手记（运动世界校园小程序）

纯静态小程序，运行在静水客户端的小程序沙箱内；运动世界登录、验证码、请求签名、记录生成与提交通过宿主 `window.jsspaceMini.sport` 通道完成。

## 功能链

1. **账号登录**
   - `/api/v65/security/checkGeeUse` 判断是否需要滑块
   - GeeTest v4：`load` → 下载滑块图片 → 自动缺口识别（可切换手动滑块）→ PoW/加密 `w` → `verify`
   - `/api/v70270/security/geevalidate` 提交滑块凭证
   - `/api/v70100/login` 登录并保存 uid/token/unid
2. **请求签名**
   - 设备指纹请求头、`headerSign` 信封、请求体信封、响应 RSA 验签 + 两层 AES 解密
   - 提交记录字段签名 `signature` / `originalSign` 与 `sw-control` 基准一致
3. **策略读取**
   - `/api/v70103/runModePolicy` 读取最低距离、配速、步频、时长和步数限制
4. **生成运动记录**
   - 本地生成闭环轨迹（配速、步频、步幅、海拔、每 10 秒窗口）
   - 构造 `/api/v70260/runnings/save/record` 请求体
5. **提交**
   - 运动世界记录提交接口，成功返回 rrid 并记录到本地台账

## 依赖宿主能力

- `window.jsspaceMini.sport.http`：由客户端原生桥 `MiniAppSportBridge` 提供，仅允许运动世界和 GeeTest 的 HTTPS 域名
- `window.jsspaceMini.sport.capabilities / pickGpx / weather`：原工具页保留
- 宿主设置 `MiniApps:SportAppId` 指向对应开发者小程序（路由为 `/MiniApps/Run/dev-...`）时启用运动原生桥

## 打包

```powershell
powershell -ExecutionPolicy Bypass -File .\package.ps1
```

输出：`dist/run-journal.zip`
