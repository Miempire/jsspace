# LPK → 桌宠模型 转换器（LPK2Pet）

把 Live2D 模型包（含 **加密的 `.lpk`**）还原成**静水空间客户端能直接加载**的模型目录，
并生成**可直接上传的外链 zip**，同时提供外链自检。

- 脚本：`tools/lpk2pet.py`（Python 3.10+，仅标准库）
- 打包版：`tools/dist/LPK2Pet.exe`（PyInstaller 单文件，双击即用）
- 重新打包：双击 `tools/build-tool.bat`

## 支持的输入

| 输入 | 处理 |
| --- | --- |
| `.lpk`（STD_1_0 / STD2_0） | **解密还原**，按内容识别扩展名，改写 model3.json 内部引用 |
| `.lpk`（STM_1_0，Steam 创意工坊） | 需要同目录的 `config.json`（工坊包里自带；字段是驼峰 `fileId` / `metaData`） |
| `.lpk`（`encrypt:"false"`，未加密） | 直接解出 |
| `.zip` 模型包 | 解压 → 找 `.model3.json` → 校验 → 整理 |
| 模型文件夹 | 直接校验 → 整理 |

### 解密算法（来自 `live2d-master` / `lpk-core`）

```
key = make_key(包id [+ workshop.file_id] + 条目名 [+ workshop.meta_data])
make_key(s): ret=0; for c in s: ret = (ret*31 + ord(c)) & 0xFFFFFFFF; 若 bit31 置位则视为负数
数据按 1024 字节分片，每片用同一 key 起始，逐字节：
    k = ((2531011 + 214013*k) >> 16) & 0xFFFF
    out = (k & 0xFF) ^ byte
```

解密后条目没有名字信息，工具按**内容魔数**判断真实类型
（`MOC3` / PNG / JPEG / WAV / OGG / MP3 / motion3.json / exp3.json / physics3.json / pose3.json），
再把 `model3.json` 里指向哈希名的引用改写成新文件名。

## 用法

### A. 本地 / 域外模型

1. 输入：选 `.lpk` / `.zip` / 文件夹
2. **模型地址**：
   - 「用客户端目录」→ `%APPDATA%\JSSpace\JSSpace\live2d-assets`（页面用模型名即可）
   - 「浏览…」→ 任意目录（域外模型，页面传 `model3.json` 的绝对路径）
3. 开始转换

### B. 发布用外链

转换时同时生成 `<模型名>.zip`（默认勾选「同时打包成 zip」）：

1. 把 `输出根目录\<模型名>.zip` 上传到**能直链访问**的地方
   （对象存储 / 自己的服务器 / GitHub Release 资产 / CDN）
2. 复制**文件直链**，填到「外链自检」点「检测」——会读前几个字节确认是 zip
3. 页面里这样加载：

```js
const m = await jsSpace.live2d.downloadModel({
  url: 'https://你的域名/models/wendi.zip',
  name: 'wendi'
});
await jsSpace.live2d.create({ id: 'pet1', model: m.name });
```

> 必须是**文件直链**：点开就返回字节。分享页、网盘预览页、需要登录的链接都不行。
> 外链检测会明确告诉你拿到的是 zip / HTML / JSON。

## 校验规则（与客户端一致）

- `.model3.json` 里的 `FileReferences.Moc` 必须存在
- `FileReferences.Textures` 里每一张纹理都必须存在
- 解析允许：直接路径 → **下一层子目录** → **大小写不敏感**
- 缺任何一项直接报出缺哪个文件，不会产出半残模型

## 命令行

```bat
python tools\lpk2pet.py <输入> <输出根目录> [模型名]
```

成功打印 JSON 结果（含 `model_json`、`zip_path`）并以 0 退出；失败打印原因并以 1 退出。

## 重新打包

```bat
pip install pyinstaller
python -m PyInstaller --noconfirm --onefile --noconsole --name LPK2Pet tools\lpk2pet.py
```

或双击 `tools/build-tool.bat`。

## 实测

- `温迪.lpk`（STD2_0，19 MB）→ 解密还原成功：moc3 3.8 MB、贴图 4.9 MB、
  5 组动作、5 个表情、物理、5 个语音；模型名 `wendi`；外链 zip 12.6 MB
- 模型文件夹 / `.zip` 转换成功
- Steam 工坊包（STM_1_0）需要其 `config.json` 同目录
