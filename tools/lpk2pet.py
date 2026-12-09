#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
LPK / ZIP / 文件夹 → 静水空间 Live2D 桌宠模型（GUI）

能力
----
1. `.lpk`（Live2DViewerEX）**解密并还原**：STD_1_0 / STD2_0 / STM_1_0
   解密算法（移植自 live2d-master / lpk-core）：
     key  = make_key(包id [+ workshop.file_id] + 条目名 [+ workshop.meta_data])
     数据按 1024 字节分片，每片用 LCG 生成密钥流逐字节异或
2. `.zip` 模型包、模型文件夹：直接整理
3. 统一校验：`.model3.json` 里的 Moc 与全部 Textures 必须存在
   （大小写不敏感、允许下一层子目录，规则与客户端一致）
4. **生成外链用的 zip**：模型目录打包成可直接上传的 zip，
   页面用 `live2d.downloadModel({ url, name })` 加载
5. **外链检测**：填一个 URL，检查它是不是可下载的 zip（发布前自检）

模型目录可以放在任意位置（域外模型），也可以一键放进客户端模型目录。
"""

import hashlib
import io
import json
import os
import shutil
import sys
import threading
import tkinter as tk
import urllib.request
import zipfile
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

APP_TITLE = "LPK → 桌宠模型 转换器"
MANIFEST_NAME = "1d862f7d02e6008f4550188a31ca654f"
PNG_MAGIC = bytes([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A])
CLIENT_ASSETS = Path(os.environ.get("APPDATA", "")) / "JSSpace" / "JSSpace" / "live2d-assets"
CONFIG_PATH = Path(os.environ.get("LOCALAPPDATA", str(Path.home()))) / "JSSpace" / "lpk2pet.json"


# ---------------------------------------------------------------- LPK 解密
def make_key(text: str) -> int:
    """移植自 live2d-master/lpk-core/src/helpers.rs::make_key"""
    ret = 0
    for ch in text:
        ret = (ret * 31 + ord(ch)) & 0xFFFFFFFF
    if ret & 0x80000000:
        ret -= 0x100000000
    return ret


def lpk_decrypt(key: int, data: bytes) -> bytes:
    """移植自 helpers.rs::decrypt —— 1024 字节分片 + LCG 密钥流异或。"""
    out = bytearray(len(data))
    for start in range(0, len(data), 1024):
        chunk = data[start:start + 1024]
        k = key
        for i, b in enumerate(chunk):
            k = ((2531011 + 214013 * k) >> 16) & 0xFFFF
            out[start + i] = (k & 0xFF) ^ b
    return bytes(out)


def sniff_ext(data: bytes) -> str:
    """按内容判断真实扩展名（LPK 解密后没有名字信息）。"""
    if len(data) < 4:
        return ""
    if data[:4] == b"MOC3":
        return ".moc3"
    if data[:8] == PNG_MAGIC:
        return ".png"
    if data[:3] == b"\xff\xd8\xff":
        return ".jpg"
    if data[:4] == b"RIFF":
        return ".wav"
    if data[:4] == b"OggS":
        return ".ogg"
    if data[:3] == b"ID3":
        return ".mp3"
    if data[:1] in (b"{", b"["):
        try:
            obj = json.loads(data.decode("utf-8-sig"))
        except Exception:
            return ".json"
        if isinstance(obj, dict):
            if "FileReferences" in obj:
                refs = obj.get("FileReferences") or {}
                # 包里还有控制器/物理配置也带 FileReferences（且为空），
                # 只有 Moc 非空才是真正的模型描述文件。
                if isinstance(refs, dict) and refs.get("Moc"):
                    return ".model3.json"
                return ".json"
            if "Curves" in obj and "Meta" in obj:
                return ".motion3.json"
            if obj.get("Type") == "Live2D Expression":
                return ".exp3.json"
            if "Parameters" in obj and "Meta" in obj:
                return ".exp3.json"
            if "PhysicsSettings" in obj:
                return ".physics3.json"
            if "Transforms" in obj:
                return ".pose3.json"
            if "Version" in obj and "Parameters" in obj:
                return ".cdi3.json"
        return ".json"
    return ""


def read_manifest(zf: zipfile.ZipFile) -> dict | None:
    """读 Live2DViewerEX 清单（固定文件名，也可能是明文 config.mlve）。"""
    for name in (MANIFEST_NAME, "config.mlve"):
        if name in zf.namelist():
            try:
                raw = zf.read(name)
                for enc in ("utf-8-sig", "utf-8", "gbk"):
                    try:
                        return json.loads(raw.decode(enc))
                    except Exception:
                        continue
            except Exception:
                pass
    for name in zf.namelist():
        if name.endswith((".bin3", ".bin")):
            continue
        try:
            head = zf.read(name)[:1]
        except Exception:
            continue
        if head in (b"{", b"["):
            try:
                return json.loads(zf.read(name).decode("utf-8-sig"))
            except Exception:
                continue
    return None


def load_workshop_config(lpk_path: Path) -> dict:
    """STM_1_0 需要同目录的 config.json（Steam 创意工坊）。"""
    for cand in (lpk_path.with_name("config.json"), lpk_path.with_suffix(".json")):
        if cand.exists():
            try:
                return json.loads(cand.read_text(encoding="utf-8-sig", errors="replace"))
            except Exception:
                pass
    return {}


def lpk_extract(lpk_path: Path, out_dir: Path, progress=None) -> tuple[bool, str]:
    """解密并还原整个 .lpk 到 out_dir（文件名按内容重命名）。"""
    try:
        zf = zipfile.ZipFile(lpk_path)
    except Exception as exc:
        return False, f"不是有效的 ZIP/LPK：{exc}"

    with zf:
        manifest = read_manifest(zf)
        if not manifest:
            return False, "读不到 Live2DViewerEX 清单（不是标准 .lpk）"
        lpk_type = str(manifest.get("type") or "")
        pkg_id = str(manifest.get("id") or "")
        encrypt_flag = str(manifest.get("encrypt") or "")

        # 找 model3.json 条目（清单里 costume 的 path）
        model_entries: list[str] = []
        model_name = ""
        for chara in (manifest.get("list") or []):
            char_name = chara.get("character") or "character"
            for i, costume in enumerate(chara.get("costume") or []):
                p = costume.get("path") or ""
                if p:
                    model_entries.append(p)
                    if not model_name:
                        base = str(costume.get("name") or "").strip()
                        model_name = base or f"{char_name}_{i}"
        if not model_name:
            model_name = str(manifest.get("name") or lpk_path.stem)
        # costume 名常写成 "xxx.model3"，去掉多余后缀，避免 xxx.model3.model3.json
        for suffix in (".model3.json", ".model3", ".json"):
            if model_name.lower().endswith(suffix):
                model_name = model_name[: -len(suffix)]
        model_name = model_name.strip() or lpk_path.stem

        # 密钥参数
        ws = load_workshop_config(lpk_path)
        need_ws = lpk_type == "STM_1_0" and encrypt_flag != "false"
        if need_ws and not ws:
            return False, ("这是 Steam 创意工坊的加密包（STM_1_0），需要同目录下的 "
                           "config.json 才能解密。请把 .lpk 和它的 config.json 放在一起。")

        def key_for(entry_name: str) -> int:
            if lpk_type in ("STD_1_0", "STD2_0"):
                return make_key(pkg_id + entry_name)
            if lpk_type == "STM_1_0" and encrypt_flag == "false":
                return 0
            file_id = ws.get("fileId") or ws.get("file_id") or ""
            meta = ws.get("metaData") or ws.get("meta_data") or ""
            return make_key(pkg_id + str(file_id) + entry_name + str(meta))

        out_dir.mkdir(parents=True, exist_ok=True)
        names = [n for n in zf.namelist() if not n.endswith("/")]
        rename_map: dict[str, str] = {}
        model_json_text: dict[str, str] = {}

        for idx, entry in enumerate(names):
            if progress:
                progress(idx + 1, len(names), entry)
            try:
                raw = zf.read(entry)
            except Exception:
                continue
            # 清单 / 明文文件原样写出
            if entry == MANIFEST_NAME:
                continue
            data = lpk_decrypt(key_for(entry), raw) if encrypt_flag != "false" else raw
            ext = sniff_ext(data)
            if entry in model_entries:
                try:
                    model_json_text[entry] = data.decode("utf-8-sig")
                except Exception:
                    model_json_text[entry] = data.decode("utf-8", "replace")
                rename_map[entry] = f"{model_name}.model3.json"
            elif ext:
                stem = Path(entry).stem
                rename_map[entry] = stem + ext
            else:
                rename_map[entry] = entry
            (out_dir / rename_map[entry]).write_bytes(data)

        if not model_json_text:
            return False, "包里没有找到 model3.json 条目"

        # 把 model3.json 内部的哈希引用改写成新文件名
        for entry, text in model_json_text.items():
            for old, new in rename_map.items():
                if old != new:
                    text = text.replace(old, new)
            (out_dir / rename_map[entry]).write_text(text, encoding="utf-8")

    return True, "已解密并还原"


# ---------------------------------------------------------------- 通用工具
def is_real_model_json(path: Path) -> bool:
    """必须是带 FileReferences.Moc 的 model3.json（排除控制器配置）。"""
    try:
        data = json.loads(path.read_text(encoding="utf-8-sig", errors="replace"))
    except Exception:
        return False
    refs = data.get("FileReferences") or {}
    return isinstance(refs, dict) and bool(refs.get("Moc"))


def find_model_json(root: Path, max_depth: int = 4) -> Path | None:
    queue = [(root, 0)]
    while queue:
        cur, depth = queue.pop(0)
        try:
            entries = sorted(cur.iterdir(), key=lambda p: p.name.lower())
        except Exception:
            continue
        for p in entries:
            if p.is_file() and p.name.lower().endswith(".model3.json") and is_real_model_json(p):
                return p
        if depth >= max_depth:
            continue
        for p in entries:
            if p.is_dir():
                queue.append((p, depth + 1))
    return None


def resolve_asset(home: Path, declared: str) -> Path | None:
    if not declared:
        return None
    direct = home / declared
    if direct.exists():
        return direct
    fname = Path(declared).name
    try:
        subs = [p for p in home.iterdir() if p.is_dir()]
    except Exception:
        subs = []
    for sub in subs:
        cand = sub / fname
        if cand.exists():
            return cand
    try:
        for p in home.iterdir():
            if p.is_file() and p.name.lower() == fname.lower():
                return p
    except Exception:
        pass
    for sub in subs:
        try:
            for p in sub.iterdir():
                if p.is_file() and p.name.lower() == fname.lower():
                    return p
        except Exception:
            continue
    return None


def validate_model(model_json: Path) -> tuple[bool, str, dict]:
    try:
        data = json.loads(model_json.read_text(encoding="utf-8-sig", errors="replace"))
    except Exception as exc:
        return False, f"model3.json 解析失败：{exc}", {}
    refs = data.get("FileReferences") or {}
    moc = refs.get("Moc") or ""
    textures = refs.get("Textures") or []
    home = model_json.parent
    detail = {
        "version": data.get("Version"),
        "moc": moc,
        "textures": textures,
        "motions": sum(len(v) for v in (refs.get("Motions") or {}).values() if isinstance(v, list)),
        "expressions": len(refs.get("Expressions") or []),
        "physics": refs.get("Physics") or "",
    }
    if not moc:
        return False, "model3.json 里没有 Moc 字段（不是有效的 Cubism 3/4/5 模型）", detail
    if not resolve_asset(home, moc):
        return False, f"缺少模型文件：{moc}", detail
    if not textures:
        return False, "model3.json 里没有声明任何纹理", detail
    missing = [t for t in textures if not resolve_asset(home, str(t))]
    if missing:
        return False, "缺少纹理：" + "、".join(missing[:4]) + ("…" if len(missing) > 4 else ""), detail
    return True, "模型包完整", detail


def pack_zip(model_dir: Path, zip_path: Path) -> tuple[bool, str]:
    """把模型目录打成 zip（模型文件放在根目录，客户端解压后能直接找到）。"""
    try:
        if zip_path.exists():
            zip_path.unlink()
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for p in sorted(model_dir.rglob("*")):
                if p.is_file():
                    zf.write(p, p.relative_to(model_dir).as_posix())
        return True, f"{zip_path.name}（{zip_path.stat().st_size / 1024 / 1024:.1f} MB）"
    except Exception as exc:
        return False, f"打包失败：{exc}"


def probe_url(url: str, timeout: float = 20.0) -> tuple[bool, str]:
    """检查外链是否是可下载的 zip（只看前几个字节，不整包下载）。"""
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "JSSpace-LPK2Pet/1.0"})
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            head = resp.read(4)
            total = resp.headers.get("Content-Length") or "?"
            ctype = resp.headers.get("Content-Type") or "?"
        if head[:2] == b"PK":
            return True, f"是 zip ✓  HTTP {resp.status}  大小 {total} 字节  类型 {ctype}"
        if head[:1] in (b"{", b"["):
            return False, f"返回的是 JSON，不是 zip（HTTP {resp.status}）"
        if head[:1] == b"<":
            return False, "返回的是网页（HTML），不是 zip —— 需要文件直链"
        return False, f"不是 zip：前 4 字节 {head.hex()}（HTTP {resp.status}，类型 {ctype}）"
    except Exception as exc:
        return False, f"请求失败：{type(exc).__name__}: {exc}"


# ---------------------------------------------------------------- 转换主流程
def convert(source: Path, out_root: Path, name: str | None,
            make_zip: bool = True, progress=None) -> dict:
    result = {"ok": False, "message": "", "model_dir": None, "model_json": None,
              "zip_path": None, "zip_info": "", "name": name or "", "detail": {},
              "stage": ""}
    work_name = name or source.stem
    work = out_root / work_name
    tmp = out_root / (".tmp-" + work_name)
    if tmp.exists():
        shutil.rmtree(tmp, ignore_errors=True)

    try:
        suffix = source.suffix.lower()
        if source.is_dir():
            result["stage"] = "folder"
            shutil.copytree(source, tmp)
        elif suffix == ".lpk":
            result["stage"] = "lpk"
            ok, msg = lpk_extract(source, tmp, progress)
            if not ok:
                result["message"] = msg
                return result
        elif suffix == ".zip":
            result["stage"] = "zip"
            with zipfile.ZipFile(source) as zf:
                zf.extractall(tmp)
        else:
            result["message"] = f"不支持的输入：{source.name}"
            return result

        model_json = find_model_json(tmp)
        if not model_json:
            result["message"] = ("没找到 .model3.json（只支持 Cubism 3/4/5；"
                                 "Cubism 2 的 model.json 不支持）")
            return result

        ok, msg, detail = validate_model(model_json)
        result["detail"].update(detail)
        if not ok:
            result["message"] = "模型包不完整：" + msg
            return result

        model_home = model_json.parent
        if work.exists():
            shutil.rmtree(work)
        if model_home == tmp:
            tmp.rename(work)
        else:
            shutil.copytree(model_home, work)
            shutil.rmtree(tmp, ignore_errors=True)

        final_json = find_model_json(work) or (work / model_json.name)
        result.update({
            "ok": True,
            "message": "转换完成",
            "model_dir": str(work),
            "model_json": str(final_json),
            "name": name or work.name,
        })

        if make_zip:
            zip_path = out_root / f"{result['name']}.zip"
            ok_zip, info = pack_zip(work, zip_path)
            result["zip_info"] = info
            result["zip_path"] = str(zip_path) if ok_zip else None
        return result
    except Exception as exc:
        result["message"] = f"{type(exc).__name__}: {exc}"
        return result
    finally:
        if tmp.exists():
            shutil.rmtree(tmp, ignore_errors=True)


# ---------------------------------------------------------------- GUI
class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title(APP_TITLE)
        self.geometry("900x700")
        self.minsize(800, 620)

        self.source = tk.StringVar()
        self.out_root = tk.StringVar()
        self.model_name = tk.StringVar()
        self.make_zip = tk.BooleanVar(value=True)
        self.test_url = tk.StringVar()
        self.status = tk.StringVar(value="就绪")
        self._last = None

        self._load_config()
        self._build()

    def _load_config(self):
        cfg = {}
        try:
            cfg = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
        except Exception:
            pass
        self.out_root.set(cfg.get("out_root") or str(CLIENT_ASSETS))
        self.test_url.set(cfg.get("last_url") or "")

    def _save_config(self):
        try:
            CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
            CONFIG_PATH.write_text(json.dumps({
                "out_root": self.out_root.get(),
                "last_url": self.test_url.get(),
            }, ensure_ascii=False), encoding="utf-8")
        except Exception:
            pass

    def _build(self):
        pad = {"padx": 10, "pady": 6}
        frm = ttk.Frame(self)
        frm.pack(fill="x", **pad)

        ttk.Label(frm, text="输入（.lpk / .zip / 文件夹）").grid(row=0, column=0, sticky="w")
        ttk.Entry(frm, textvariable=self.source).grid(row=0, column=1, sticky="ew", padx=6)
        ttk.Button(frm, text="选择文件…", command=self.pick_file).grid(row=0, column=2)
        ttk.Button(frm, text="选择文件夹…", command=self.pick_folder).grid(row=0, column=3, padx=4)

        ttk.Label(frm, text="模型地址（输出根目录）").grid(row=1, column=0, sticky="w", pady=6)
        ttk.Entry(frm, textvariable=self.out_root).grid(row=1, column=1, sticky="ew", padx=6)
        ttk.Button(frm, text="浏览…", command=self.pick_out).grid(row=1, column=2)
        ttk.Button(frm, text="用客户端目录", command=self.use_client_dir).grid(row=1, column=3, padx=4)

        ttk.Label(frm, text="模型名（留空取源文件名）").grid(row=2, column=0, sticky="w")
        ttk.Entry(frm, textvariable=self.model_name).grid(row=2, column=1, sticky="ew", padx=6)
        ttk.Checkbutton(frm, text="同时打包成 zip（发布外链用）",
                        variable=self.make_zip).grid(row=3, column=1, sticky="w", padx=6, pady=4)
        frm.columnconfigure(1, weight=1)

        bar = ttk.Frame(self)
        bar.pack(fill="x", **pad)
        ttk.Button(bar, text="开始转换", command=self.run).pack(side="left")
        ttk.Button(bar, text="打开输出目录", command=self.open_out).pack(side="left", padx=6)
        ttk.Button(bar, text="复制调用代码", command=self.copy_snippet).pack(side="left")
        ttk.Label(bar, textvariable=self.status).pack(side="right")

        urlbox = ttk.LabelFrame(self, text="外链自检（发布前确认 zip 能直接下载）")
        urlbox.pack(fill="x", **pad)
        ttk.Entry(urlbox, textvariable=self.test_url).pack(side="left", fill="x", expand=True, padx=6, pady=6)
        ttk.Button(urlbox, text="检测", command=self.run_probe).pack(side="left", padx=4, pady=6)

        self.progress = ttk.Progressbar(self, mode="determinate", maximum=100)
        self.progress.pack(fill="x", **pad)

        box = ttk.LabelFrame(self, text="结果")
        box.pack(fill="both", expand=True, **pad)
        self.text = tk.Text(box, wrap="word", height=16)
        self.text.pack(fill="both", expand=True, side="left")
        sb = ttk.Scrollbar(box, command=self.text.yview)
        sb.pack(side="right", fill="y")
        self.text.configure(yscrollcommand=sb.set)

        self._log("流程：选输入 → 设模型地址 → 开始转换 → 上传 zip → 填外链点检测\n"
                  "· 客户端目录：%APPDATA%\\JSSpace\\JSSpace\\live2d-assets\n"
                  "· 域外模型：页面直接传 model3.json 的绝对路径\n"
                  "· 发布外链：把生成的 zip 传到任意可直链访问的地方（对象存储/自己服务器/GitHub Release），\n"
                  "  页面用 live2d.downloadModel({ url, name }) 加载")

    # ---- 选择
    def pick_file(self):
        p = filedialog.askopenfilename(title="选择模型包",
                                       filetypes=[("模型包", "*.lpk *.zip"), ("所有文件", "*.*")])
        if p:
            self.source.set(p)
            if not self.model_name.get():
                self.model_name.set(Path(p).stem)

    def pick_folder(self):
        p = filedialog.askdirectory(title="选择模型文件夹（含 .model3.json）")
        if p:
            self.source.set(p)
            if not self.model_name.get():
                self.model_name.set(Path(p).name)

    def pick_out(self):
        p = filedialog.askdirectory(title="选择输出根目录")
        if p:
            self.out_root.set(p)
            self._save_config()

    def use_client_dir(self):
        self.out_root.set(str(CLIENT_ASSETS))
        self._save_config()

    def open_out(self):
        p = Path(self.out_root.get())
        p.mkdir(parents=True, exist_ok=True)
        if hasattr(os, "startfile"):
            os.startfile(str(p))

    # ---- 日志
    def _log(self, msg: str):
        self.text.insert("end", msg.rstrip() + "\n")
        self.text.see("end")

    def _progress(self, cur, total, name):
        self.progress["value"] = int(cur * 100 / max(1, total))
        self.status.set(f"处理 {cur}/{total}  {name[:28]}")
        self.update_idletasks()

    # ---- 转换
    def run(self):
        src = self.source.get().strip()
        out = self.out_root.get().strip()
        if not src:
            messagebox.showwarning(APP_TITLE, "先选择输入")
            return
        if not out:
            messagebox.showwarning(APP_TITLE, "先设置模型地址")
            return
        source = Path(src)
        if not source.exists():
            messagebox.showerror(APP_TITLE, f"路径不存在：{src}")
            return
        out_root = Path(out)
        out_root.mkdir(parents=True, exist_ok=True)
        self._save_config()
        self.status.set("转换中…")
        self.progress["value"] = 0
        name = self.model_name.get().strip() or None
        want_zip = bool(self.make_zip.get())

        def worker():
            res = convert(source, out_root, name, want_zip, self._progress)
            self.after(0, lambda: self._done(res))

        threading.Thread(target=worker, daemon=True).start()

    def _done(self, res: dict):
        self._last = res
        self.progress["value"] = 100
        if not res["ok"]:
            self.status.set("失败")
            self._log("\n=== 失败 ===")
            self._log(res["message"])
            messagebox.showerror(APP_TITLE, res["message"])
            return

        self.status.set("完成")
        self._log("\n=== 成功 ===")
        self._log(f"模型目录：{res['model_dir']}")
        self._log(f"模型描述：{res['model_json']}")
        d = res.get("detail") or {}
        if d:
            self._log(f"版本 {d.get('version')} · 动作 {d.get('motions')} 组 · 表情 {d.get('expressions')} 个")
            self._log(f"moc3：{d.get('moc')}   纹理 {len(d.get('textures') or [])} 张")
        if res.get("zip_path"):
            self._log(f"外链用 zip：{res['zip_path']}  {res.get('zip_info')}")
        self._log("\n页面里这样调用：")
        self._log(self._snippet(res))
        messagebox.showinfo(APP_TITLE, "转换完成")

    def _snippet(self, res: dict) -> str:
        if not res:
            return ""
        name = res.get("name") or ""
        path = (res.get("model_json") or "").replace("\\", "/")
        lines = []
        in_client = False
        try:
            in_client = Path(res["model_dir"]).resolve().is_relative_to(CLIENT_ASSETS.resolve())
        except Exception:
            pass
        if in_client and name:
            lines.append(f"// 本地（已放进客户端模型目录）")
            lines.append(f"await jsSpace.live2d.create({{ id: 'pet1', model: '{name}' }});")
        else:
            lines.append("// 本地（域外模型：绝对路径）")
            lines.append(f"await jsSpace.live2d.create({{ id: 'pet1', model: '{path}' }});")
        if res.get("zip_path"):
            lines.append("")
            lines.append("// 外链（把 zip 上传到可直链访问的位置后替换 url）")
            lines.append("const m = await jsSpace.live2d.downloadModel({")
            lines.append(f"  url: 'https://你的域名/models/{name}.zip',")
            lines.append(f"  name: '{name}'")
            lines.append("});")
            lines.append("await jsSpace.live2d.create({ id: 'pet1', model: m.name });")
        return "\n".join(lines)

    def copy_snippet(self):
        snippet = self._snippet(self._last)
        if not snippet:
            messagebox.showinfo(APP_TITLE, "先转换成功一次")
            return
        self.clipboard_clear()
        self.clipboard_append(snippet)
        self.status.set("调用代码已复制")

    # ---- 外链检测
    def run_probe(self):
        url = self.test_url.get().strip()
        if not url.lower().startswith(("http://", "https://")):
            messagebox.showwarning(APP_TITLE, "填一个 http/https 链接")
            return
        self._save_config()
        self.status.set("检测外链…")

        def worker():
            ok, msg = probe_url(url)
            self.after(0, lambda: self._probe_done(ok, msg))

        threading.Thread(target=worker, daemon=True).start()

    def _probe_done(self, ok: bool, msg: str):
        self.status.set("外链可用" if ok else "外链不可用")
        self._log(("\n[外链 ✓] " if ok else "\n[外链 ✗] ") + msg)
        if not ok:
            self._log("提示：需要文件直链（点开就是下载/直接返回字节），"
                      "分享页、网盘预览页都不行。")


def main():
    if len(sys.argv) > 1:
        src = Path(sys.argv[1])
        out = Path(sys.argv[2]) if len(sys.argv) > 2 else CLIENT_ASSETS
        name = sys.argv[3] if len(sys.argv) > 3 else None
        out.mkdir(parents=True, exist_ok=True)
        res = convert(src, out, name, True)
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res["ok"] else 1
    App().mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
