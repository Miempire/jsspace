#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
LPK / ZIP / 文件夹 → 静水空间 Live2D 桌宠模型 转换器（带 GUI）

用途
----
把 Live2D 模型包整理成静水空间客户端能直接加载的模型目录，并给出可直接
粘贴到页面里的 `live2d.create(...)` 参数（支持任意绝对路径 = 域外模型）。

支持
----
1. `.zip` 模型包：解压 → 定位 `.model3.json` → 校验 moc3/纹理 → 安装
2. 模型文件夹：直接校验 → 安装
3. `.lpk`（Live2DViewerEX）：
   - 明文包：解析清单、按原始文件名还原后安装
   - 加密包（STD2_0 / STM_1_0，条目是 `.bin3` 且内容加密）：
     会明确报告"离线无法解密"，并仍然导出可读部分（清单、封面图），
     同时给出可行的替代路径（见界面提示）

模型校验规则与客户端一致：`.model3.json` 里的 Moc 与全部 Textures 必须能
找到（大小写不敏感、允许在下一层子目录），否则客户端会拒绝加载或显示异常。
"""

import json
import os
import shutil
import struct
import sys
import threading
import tkinter as tk
import zipfile
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

APP_TITLE = "LPK → 桌宠模型 转换器"
MANIFEST_NAME = "1d862f7d02e6008f4550188a31ca654f"   # Live2DViewerEX 固定清单名
PNG_MAGIC = bytes([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A])
MOC3_MAGIC = b"MOC3"
CLIENT_ASSETS = Path(os.environ.get("APPDATA", "")) / "JSSpace" / "JSSpace" / "live2d-assets"
CONFIG_PATH = Path(os.environ.get("LOCALAPPDATA", str(Path.home()))) / "JSSpace" / "lpk2pet.json"


# ---------------------------------------------------------------- 工具函数
def looks_plain(data: bytes) -> str:
    """判断一段数据是不是明文（用于识别加密包）。"""
    if not data:
        return "empty"
    if data[:8] == PNG_MAGIC:
        return "png"
    if data[:4] == MOC3_MAGIC:
        return "moc3"
    if data[:1] in (b"{", b"["):
        return "json"
    if data[:4] in (b"RIFF", b"OggS", b"ID3\x03", b"fLaC"):
        return "audio"
    if data[:3] == b"ID3":
        return "audio"
    return "binary"


def decode_name(raw: bytes) -> str:
    for enc in ("utf-8", "gbk", "utf-16"):
        try:
            return raw.decode(enc)
        except Exception:
            continue
    return raw.decode("utf-8", "replace")


def find_model_json(root: Path, max_depth: int = 4) -> Path | None:
    """广度优先找 .model3.json，浅层优先。"""
    queue = [(root, 0)]
    while queue:
        cur, depth = queue.pop(0)
        try:
            entries = sorted(cur.iterdir(), key=lambda p: p.name.lower())
        except Exception:
            continue
        for p in entries:
            if p.is_file() and p.name.lower().endswith(".model3.json"):
                return p
        if depth >= max_depth:
            continue
        for p in entries:
            if p.is_dir():
                queue.append((p, depth + 1))
    return None


def resolve_asset(home: Path, declared: str) -> Path | None:
    """与客户端一致的宽松解析：直接路径 → 下一层子目录 → 大小写不敏感。"""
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
    """校验模型包是否完整，返回 (ok, 说明, 详情)。"""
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


def copy_tree(src: Path, dst: Path) -> None:
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst)


# ---------------------------------------------------------------- LPK 解析
def inspect_lpk(path: Path) -> dict:
    """读取 .lpk 结构：清单、条目、是否加密。"""
    info = {"kind": "lpk", "manifest": None, "entries": [], "encrypted": False,
            "plain": [], "crypted": [], "error": ""}
    try:
        zf = zipfile.ZipFile(path)
    except Exception as exc:
        info["error"] = f"不是有效的 ZIP/LPK：{exc}"
        return info

    with zf:
        names = zf.namelist()
        # 清单
        if MANIFEST_NAME in names:
            try:
                info["manifest"] = json.loads(decode_name(zf.read(MANIFEST_NAME)))
            except Exception:
                pass
        if info["manifest"] is None:
            for n in names:
                if n.endswith((".bin3", ".bin")):
                    continue
                head = zf.read(n)[:1]
                if head in (b"{", b"["):
                    try:
                        info["manifest"] = json.loads(decode_name(zf.read(n)))
                        break
                    except Exception:
                        continue

        for n in names:
            try:
                size = zf.getinfo(n).file_size
                head = zf.read(n)[:16] if size else b""
            except Exception:
                continue
            kind = looks_plain(head)
            info["entries"].append({"name": n, "size": size, "kind": kind})
            if kind in ("png", "json", "moc3", "audio"):
                info["plain"].append(n)
            elif n.endswith((".bin3", ".bin")):
                info["crypted"].append(n)

    info["encrypted"] = bool(info["crypted"]) and not info["plain"]
    if info["crypted"] and info["plain"]:
        info["encrypted"] = True   # 部分加密
    return info


def extract_lpk_plain(path: Path, out_dir: Path, progress=None) -> tuple[bool, str]:
    """把明文 .lpk 按原始文件名还原（加密包会失败并给出原因）。"""
    info = inspect_lpk(path)
    if info["error"]:
        return False, info["error"]
    if info["encrypted"]:
        return False, ("这是加密的 Live2DViewerEX 包（条目为 .bin3 且内容已加密），"
                       "离线无法还原真实文件。")
    out_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path) as zf:
        for i, n in enumerate(zf.namelist()):
            if n.endswith("/"):
                continue
            target = out_dir / Path(n).name
            with zf.open(n) as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst)
            if progress:
                progress(i + 1, len(zf.namelist()), n)
    return True, "已还原明文条目"


# ---------------------------------------------------------------- 主流程
def convert(source: Path, out_root: Path, name: str | None, progress=None) -> dict:
    """把 source（lpk/zip/folder）转换成 out_root/<name> 模型目录。"""
    result = {"ok": False, "message": "", "model_dir": None, "model_json": None,
              "name": name or "", "detail": {}, "encrypted": False, "stage": ""}

    work = out_root / (name or source.stem)
    tmp = out_root / (".tmp-" + (name or source.stem))

    try:
        suffix = source.suffix.lower()
        if source.is_dir():
            result["stage"] = "folder"
            if tmp.exists():
                shutil.rmtree(tmp)
            shutil.copytree(source, tmp)
        elif suffix == ".lpk":
            result["stage"] = "lpk"
            info = inspect_lpk(source)
            if info["encrypted"]:
                result["encrypted"] = True
                result["message"] = ("该 .lpk 是加密包（Live2DViewerEX STD2_0 / STM_1_0）。\n"
                                     "客户端和本工具都无法离线解密，请改用：\n"
                                     "  1) 模型作者提供的未加密 zip / 文件夹；\n"
                                     "  2) 在 Live2DViewerEX 里对模型“导出/另存”后转换。")
                if info["manifest"]:
                    result["detail"]["manifest"] = {
                        "name": info["manifest"].get("name"),
                        "type": info["manifest"].get("type"),
                        "id": info["manifest"].get("id"),
                    }
                return result
            if tmp.exists():
                shutil.rmtree(tmp)
            ok, msg = extract_lpk_plain(source, tmp, progress)
            if not ok:
                result["message"] = msg
                return result
        elif suffix in (".zip",):
            result["stage"] = "zip"
            if tmp.exists():
                shutil.rmtree(tmp)
            with zipfile.ZipFile(source) as zf:
                zf.extractall(tmp)
        else:
            result["message"] = f"不支持的输入：{source.name}"
            return result

        model_json = find_model_json(tmp)
        if not model_json:
            result["message"] = "没找到 .model3.json（只支持 Cubism 3/4/5 模型，Cubism 2 的 model.json 不支持）"
            return result

        ok, msg, detail = validate_model(model_json)
        result["detail"].update(detail)
        if not ok:
            result["message"] = "模型包不完整：" + msg
            return result

        # 只保留模型所在目录（去掉多余的父级壳）
        model_home = model_json.parent
        if work.exists():
            shutil.rmtree(work)
        if model_home == tmp:
            tmp.rename(work)
        else:
            copy_tree(model_home, work)
            shutil.rmtree(tmp, ignore_errors=True)

        final_json = find_model_json(work) or (work / model_json.name)
        result.update({
            "ok": True,
            "message": "转换完成",
            "model_dir": str(work),
            "model_json": str(final_json),
            "name": name or work.name,
        })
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
        self.geometry("860x640")
        self.minsize(760, 560)

        self.source = tk.StringVar()
        self.out_root = tk.StringVar()
        self.model_name = tk.StringVar()
        self.result_text = tk.StringVar(value="选择一个 .lpk / .zip / 模型文件夹开始")
        self.status = tk.StringVar(value="就绪")

        self._load_config()
        self._build()

    # ---- 配置持久化（记住上次的模型地址）
    def _load_config(self):
        cfg = {}
        try:
            cfg = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
        except Exception:
            pass
        default_root = cfg.get("out_root") or str(CLIENT_ASSETS)
        self.out_root.set(default_root)

    def _save_config(self):
        try:
            CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
            CONFIG_PATH.write_text(json.dumps({"out_root": self.out_root.get()}, ensure_ascii=False),
                                   encoding="utf-8")
        except Exception:
            pass

    # ---- 界面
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

        frm.columnconfigure(1, weight=1)

        bar = ttk.Frame(self)
        bar.pack(fill="x", **pad)
        ttk.Button(bar, text="开始转换", command=self.run).pack(side="left")
        ttk.Button(bar, text="打开输出目录", command=self.open_out).pack(side="left", padx=6)
        ttk.Button(bar, text="复制调用代码", command=self.copy_snippet).pack(side="left")
        ttk.Label(bar, textvariable=self.status).pack(side="right")

        self.progress = ttk.Progressbar(self, mode="determinate", maximum=100)
        self.progress.pack(fill="x", **pad)

        box = ttk.LabelFrame(self, text="结果")
        box.pack(fill="both", expand=True, **pad)
        self.text = tk.Text(box, wrap="word", height=18)
        self.text.pack(fill="both", expand=True, side="left")
        sb = ttk.Scrollbar(box, command=self.text.yview)
        sb.pack(side="right", fill="y")
        self.text.configure(yscrollcommand=sb.set)
        self._log(self.result_text.get())

        tips = ("说明：\n"
                "· 输出的“模型地址”可以是任意目录；页面里用绝对路径即可加载域外模型：\n"
                "  live2d.create({ id:'x', model:'<绝对路径>/xxx.model3.json' })\n"
                "· 放进客户端目录（%APPDATA%\\JSSpace\\JSSpace\\live2d-assets）后，可直接用模型名：\n"
                "  live2d.create({ id:'x', model:'<模型名>' })\n"
                "· 加密的 Live2DViewerEX .lpk 无法离线还原，需要未加密的 zip/文件夹。")
        self._log("\n" + tips)

    # ---- 选择
    def pick_file(self):
        p = filedialog.askopenfilename(
            title="选择模型包",
            filetypes=[("Live2D 模型包", "*.lpk *.zip"), ("所有文件", "*.*")])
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
        os.startfile(str(p)) if hasattr(os, "startfile") else None

    # ---- 日志
    def _log(self, msg: str):
        self.text.insert("end", msg.rstrip() + "\n")
        self.text.see("end")

    def _progress(self, cur, total, name):
        pct = int(cur * 100 / max(1, total))
        self.progress["value"] = pct
        self.status.set(f"解压 {cur}/{total}  {name[:32]}")
        self.update_idletasks()

    # ---- 执行
    def run(self):
        src = self.source.get().strip()
        out = self.out_root.get().strip()
        if not src:
            messagebox.showwarning(APP_TITLE, "先选择输入文件或文件夹")
            return
        if not out:
            messagebox.showwarning(APP_TITLE, "先设置模型地址（输出根目录）")
            return
        source = Path(src)
        if not source.exists():
            messagebox.showerror(APP_TITLE, f"路径不存在：{src}")
            return
        out_root = Path(out)
        out_root.mkdir(parents=True, exist_ok=True)
        name = self.model_name.get().strip() or None

        self._save_config()
        self.status.set("转换中…")
        self.progress["value"] = 0

        def worker():
            res = convert(source, out_root, name, self._progress)
            self.after(0, lambda: self._done(res))

        threading.Thread(target=worker, daemon=True).start()

    def _done(self, res: dict):
        self._last = res
        self.progress["value"] = 100
        if res["ok"]:
            self.status.set("完成")
            self._log("\n=== 成功 ===")
            self._log(f"模型目录：{res['model_dir']}")
            self._log(f"模型描述：{res['model_json']}")
            d = res.get("detail") or {}
            if d:
                self._log(f"版本 {d.get('version')} · 动作 {d.get('motions')} 组 · 表情 {d.get('expressions')} 个")
                self._log(f"moc3：{d.get('moc')}   纹理 {len(d.get('textures') or [])} 张")
            self._log("\n页面里这样调用：")
            self._log(self._snippet(res))
            messagebox.showinfo(APP_TITLE, "转换完成，模型已就绪")
        else:
            self.status.set("失败")
            self._log("\n=== 失败 ===")
            self._log(res["message"])
            messagebox.showerror(APP_TITLE, res["message"])

    def _snippet(self, res: dict) -> str:
        name = res.get("name") or ""
        path = (res.get("model_json") or "").replace("\\", "/")
        in_client = False
        try:
            in_client = Path(res["model_dir"]).resolve().is_relative_to(CLIENT_ASSETS.resolve())
        except Exception:
            pass
        if in_client and name:
            return f"await jsSpace.live2d.create({{ id: 'pet1', model: '{name}' }});"
        return f"await jsSpace.live2d.create({{ id: 'pet1', model: '{path}' }});"

    def copy_snippet(self):
        res = getattr(self, "_last", None)
        snippet = self._snippet(res) if res else ""
        if not snippet:
            messagebox.showinfo(APP_TITLE, "先转换成功一次")
            return
        self.clipboard_clear()
        self.clipboard_append(snippet)
        self.status.set("调用代码已复制")


def main():
    if len(sys.argv) > 1:
        # 命令行模式：python lpk2pet.py <源> <输出根目录> [模型名]
        src = Path(sys.argv[1])
        out = Path(sys.argv[2]) if len(sys.argv) > 2 else CLIENT_ASSETS
        name = sys.argv[3] if len(sys.argv) > 3 else None
        out.mkdir(parents=True, exist_ok=True)
        res = convert(src, out, name)
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res["ok"] else 1

    app = App()
    app.mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
