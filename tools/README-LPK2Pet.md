# LPK → 桌宠模型 转换器（LPK2Pet）

把 Live2D 模型包整理成**静水空间客户端能直接加载**的模型目录，并给出可直接粘贴到页面里的调用代码。
支持**任意输出目录**，方便配置"域外模型"（不在客户端数据目录里的模型）。

- 脚本：`tools/lpk2pet.py`（Python 3.10+，只用标准库）
- 打包版：`tools/dist/LPK2Pet.exe`（PyInstaller 单文件，双击即用，无需装 Python）
- 重新打包：双击 `tools/build-tool.bat`

## 支持的输入

| 输入 | 处理 |
| --- | --- |
| `.zip` 模型包 | 解压 → 找 `.model3.json` → 校验 moc3/纹理 → 安装 |
| 模型文件夹 | 直接校验 → 安装 |
| `.lpk`（明文包） | 解析清单 → 按原始文件名还原 → 安装 |
| `.lpk`（**加密包**） | **无法离线还原**（见下），会明确报错并显示包内信息 |

### 关于加密的 `.lpk`

Live2DViewerEX 的 `.lpk`（清单里 `"type":"STD2_0"` / `"STM_1_0"`）把资源改名成
`<32位哈希>.bin3` 并**逐文件加密**（实测：每条目使用独立的 1024 字节密钥流，
与文件名、包 id 都无固定关系，且客户端程序集被混淆器处理过）。

所以工具会：

1. 读出清单，显示模型名 / 类型 / id；
2. 明确告诉你这是加密包；
3. 给出可行替代路径：
   - 找模型作者要**未加密的 zip 或文件夹**；
   - 在 Live2DViewerEX 里对该模型**导出 / 另存**后再转换。

> 这不是"工具做不到"，是这类包的加密在客户端内部完成，离线解需要逆向其混淆后的密钥派生逻辑，性价比极低。

## 用法（三步）

1. **输入**：选 `.lpk` / `.zip` / 模型文件夹
2. **模型地址**：选输出根目录
   - 想装进客户端：点「用客户端目录」→ `%APPDATA%\JSSpace\JSSpace\live2d-assets`
   - 想放别处（域外模型）：点「浏览…」选任意目录
3. **开始转换**

转换成功后窗口里会打印：

```
模型目录：<输出根>\<模型名>
模型描述：<输出根>\<模型名>\xxx.model3.json
版本 3 · 动作 5 组 · 表情 5 个
moc3：xxx.moc3   纹理 1 张

页面里这样调用：
await jsSpace.live2d.create({ id: 'pet1', model: 'xxx' });            // 在客户端目录内
await jsSpace.live2d.create({ id: 'pet1', model: 'D:/models/xxx/xxx.model3.json' });  // 域外
```

点「复制调用代码」可直接拿到上面那行。

## 校验规则（与客户端一致）

工具在转换前会按客户端的规则检查模型包，避免出现"窗口出来了但模型是空的"：

- `.model3.json` 里的 `FileReferences.Moc` 必须存在
- `FileReferences.Textures` 里的每一张纹理都必须存在
- 文件解析允许：直接路径 → **下一层子目录** → **大小写不敏感**匹配

缺任何一项都会直接报出缺哪个文件，不会生成半残模型目录。

## 命令行用法

```bat
python tools\lpk2pet.py <输入> <输出根目录> [模型名]
```

成功时打印 JSON 结果并以 0 退出；失败打印原因并以 1 退出。

## 从源码重新打包

```bat
pip install pyinstaller
python -m PyInstaller --noconfirm --onefile --noconsole --name LPK2Pet tools\lpk2pet.py
```

或直接双击 `tools/build-tool.bat`。
