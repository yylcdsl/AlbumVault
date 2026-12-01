#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""本地漫画下载 Web 服务（只用标准库，不上第三方框架）。

功能
====
* 粘贴一个或多个漫画主页地址，逐个排队下载；
* 每个任务实时显示章节级进度：23/124（总共 124 章，已完成 23 章），
  以及当前章节内的页进度；
* 「下载」= 完整下载；「测试」= 只下前 N 章（默认 3 章）用来验证站点可用；
* 任务完成后一键打开发送/保存文件夹；
* 保存路径、代理、并发线程、并行任务数都能在页面上改，存到
  tools/comic_web_settings.json。

下载逻辑本身复用 tools/crawl_fast.py（并发入口），不重复实现解析与索引格式。

启动：tools/start_comic_web.bat（推荐）或
      python tools/comic_web.py --port 8765
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import threading
import time
import uuid
import webbrowser
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Dict, List, Optional
from urllib.parse import parse_qs, quote, urlparse

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import crawl_fast  # noqa: E402

SETTINGS_PATH = HERE / "comic_web_settings.json"
HTML_PATH = HERE / "comic_web.html"
VIEW_PATH = HERE / "comic_view.html"
IMG_MAX_BYTES = 40 * 1024 * 1024  # 单页图片上限，防止误读大文件

DEFAULT_SETTINGS: Dict[str, Any] = {
    "save_dir": str(HERE.parent / "comic-library" / "comic"),
    "site_config": str(HERE / "site.rouman5.json"),
    "workers": 6,
    "pages_delay": 0.05,
    "max_parallel": 2,
    "test_chapters": 3,
    "timeout": 30,
    "port": 8765,
    "auto_open_browser": True,
}

SETTINGS_LOCK = threading.Lock()


def load_settings() -> Dict[str, Any]:
    settings = dict(DEFAULT_SETTINGS)
    if SETTINGS_PATH.exists():
        try:
            saved = json.loads(SETTINGS_PATH.read_text(encoding="utf-8"))
            if isinstance(saved, dict):
                settings.update({k: v for k, v in saved.items() if k in DEFAULT_SETTINGS})
        except (OSError, json.JSONDecodeError):
            pass
    return settings


def save_settings(patch: Dict[str, Any]) -> Dict[str, Any]:
    with SETTINGS_LOCK:
        settings = load_settings()
        for key in DEFAULT_SETTINGS:
            if key not in patch:
                continue
            value = patch[key]
            if key in ("workers", "max_parallel", "test_chapters", "timeout", "port"):
                try:
                    value = max(1, int(value))
                except (TypeError, ValueError):
                    continue
            elif key == "pages_delay":
                try:
                    value = max(0.0, float(value))
                except (TypeError, ValueError):
                    continue
            elif key == "auto_open_browser":
                value = bool(value)
            elif isinstance(value, str):
                value = value.strip()
            settings[key] = value
        SETTINGS_PATH.write_text(
            json.dumps(settings, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
    return settings


class TaskManager:
    """任务队列 + 进度记录。下载线程数由 crawl_fast 内部线程池控制，
    这里只用信号量限制“同时进行几部漫画”。"""

    MAX_LOG_LINES = 200

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.tasks: List[Dict[str, Any]] = []
        self.executor = ThreadPoolExecutor(max_workers=6, thread_name_prefix="comic-task")
        settings = load_settings()
        self.slots = threading.BoundedSemaphore(max(1, int(settings["max_parallel"])), )
        self.max_parallel = max(1, int(settings["max_parallel"]))

    # ---------- 设置 ----------
    def set_max_parallel(self, value: int) -> None:
        value = max(1, int(value))
        with self.lock:
            if value == self.max_parallel:
                return
            self.slots = threading.BoundedSemaphore(value)
            self.max_parallel = value

    # ---------- 任务 ----------
    def snapshot(self) -> List[Dict[str, Any]]:
        with self.lock:
            return [self._public(t) for t in self.tasks]

    def _public(self, task: Dict[str, Any]) -> Dict[str, Any]:
        elapsed = 0.0
        if task["started_at"]:
            end = task["finished_at"] or time.time()
            elapsed = round(end - task["started_at"], 1)
        return {
            "id": task["id"],
            "url": task["url"],
            "mode": task["mode"],
            "status": task["status"],
            "title": task["title"],
            "total": task["total"],
            "done": task["done"],
            "current": task["current"],
            "pages": task["pages"],
            "cur_page_done": task["cur_page_done"],
            "cur_page_total": task["cur_page_total"],
            "failures": task["failures"],
            "error": task["error"],
            "elapsed": elapsed,
            "comic_dir": task["comic_dir"],
            "save_dir": task["save_dir"],
            "log": task["log"][-30:],
        }

    def add_tasks(self, urls: List[str], mode: str) -> List[Dict[str, Any]]:
        settings = load_settings()
        created = []
        for url in urls:
            url = url.strip()
            if not url.startswith(("http://", "https://")):
                continue
            task = {
                "id": uuid.uuid4().hex[:8],
                "url": url,
                "mode": mode,
                "status": "queued",
                "title": "",
                "total": 0,
                "done": 0,
                "current": "",
                "pages": 0,
                "cur_page_done": 0,
                "cur_page_total": 0,
                "failures": 0,
                "error": "",
                "comic_dir": "",
                "save_dir": settings["save_dir"],
                "log": [],
                "cancel": False,
                "created_at": time.time(),
                "started_at": None,
                "finished_at": None,
                "_settings": dict(settings),
            }
            with self.lock:
                self.tasks.append(task)
            created.append(task)
            self.executor.submit(self._run, task)
        return [self._public(t) for t in created]

    def cancel(self, task_id: str) -> bool:
        with self.lock:
            for task in self.tasks:
                if task["id"] != task_id:
                    continue
                if task["status"] in ("done", "failed", "cancelled"):
                    return False
                task["cancel"] = True
                if task["status"] == "queued":
                    task["status"] = "cancelled"
                    task["finished_at"] = time.time()
                return True
        return False

    def remove(self, task_id: str) -> bool:
        with self.lock:
            for index, task in enumerate(self.tasks):
                if task["id"] != task_id:
                    continue
                if task["status"] == "running":
                    return False
                del self.tasks[index]
                return True
        return False

    def clear_finished(self) -> int:
        with self.lock:
            keep = [
                t for t in self.tasks
                if t["status"] in ("queued", "running")
            ]
            removed = len(self.tasks) - len(keep)
            self.tasks = keep
        return removed

    # ---------- 执行 ----------
    def _run(self, task: Dict[str, Any]) -> None:
        if task["cancel"]:
            return
        settings = task["_settings"]
        self.slots.acquire()
        try:
            if task["cancel"]:
                return
            with self.lock:
                if task["status"] == "cancelled":
                    return
                task["status"] = "running"
                task["started_at"] = time.time()

            limit = int(settings["test_chapters"]) if task["mode"] == "test" else 0
            result = crawl_fast.download_comic(
                url=task["url"],
                config_path=str(settings["site_config"]),
                out=str(settings["save_dir"]),
                timeout=int(settings["timeout"]),
                delay=float(settings["pages_delay"]),
                workers=int(settings["workers"]),
                limit=limit,
                log=lambda msg, err=False: self._log(task, msg),
                on_progress=lambda event: self._progress(task, event),
            )
            with self.lock:
                task["finished_at"] = time.time()
                if task["cancel"]:
                    task["status"] = "cancelled"
                elif result.get("ok"):
                    task["status"] = "done"
                    task["title"] = result.get("title") or task["title"]
                    task["total"] = result.get("chapters", task["total"])
                    task["done"] = result.get("chapters", task["done"])
                    task["pages"] = result.get("pages", task["pages"])
                    task["failures"] = result.get("failures", task["failures"])
                    task["comic_dir"] = result.get("comic_dir", "")
                    task["current"] = ""
                    task["cur_page_done"] = task["cur_page_total"] = 0
                else:
                    task["status"] = "failed"
                    task["error"] = str(result.get("error") or "下载失败")
        except crawl_fast.TaskCancelled:
            with self.lock:
                task["status"] = "cancelled"
                task["finished_at"] = time.time()
        except Exception as exc:  # noqa: BLE001
            with self.lock:
                task["status"] = "failed"
                task["error"] = str(exc)
                task["finished_at"] = time.time()
                task["log"].append("错误: " + str(exc))
                task["log"] = task["log"][-self.MAX_LOG_LINES:]
        finally:
            self.slots.release()
            if task.get("status") == "done":
                # 下载完成后把「导入列表」里的书名链接补齐
                sync_import_links_async()

    def _log(self, task: Dict[str, Any], msg: str) -> None:
        with self.lock:
            task["log"].append(msg)
            if len(task["log"]) > self.MAX_LOG_LINES:
                del task["log"][: len(task["log"]) - self.MAX_LOG_LINES]

    def _progress(self, task: Dict[str, Any], event: Dict[str, Any]) -> None:
        if task["cancel"]:
            raise crawl_fast.TaskCancelled()
        kind = event.get("type")
        with self.lock:
            if kind == "ready":
                task["total"] = int(event.get("total") or 0)
                task["title"] = event.get("title") or task["title"]
                task["current"] = "开始下载"
            elif kind == "chapter":
                task["done"] = int(event.get("done") or 0)
                task["total"] = int(event.get("total") or task["total"])
                task["current"] = event.get("current") or ""
                task["pages"] = int(event.get("pages") or 0)
                task["failures"] = int(event.get("failures") or 0)
                task["cur_page_done"] = task["cur_page_total"] = 0
            elif kind == "pages":
                task["cur_page_done"] = int(event.get("done") or 0)
                task["cur_page_total"] = int(event.get("total") or 0)
                task["pages"] = int(event.get("pages") or task["pages"])
                task["failures"] = int(event.get("failures") or task["failures"])
            elif kind == "chapter_done":
                task["done"] = int(event.get("done") or task["done"])
                task["total"] = int(event.get("total") or task["total"])
                task["pages"] = int(event.get("pages") or task["pages"])
                task["failures"] = int(event.get("failures") or task["failures"])
            elif kind == "error":
                task["error"] = event.get("message") or "下载失败"


MANAGER = TaskManager()


# ---------- 漫画目录读取（给阅读页用） ----------
def _chapter_index_in(comic_dir: Path) -> Optional[Path]:
    for path in comic_dir.glob("*.chapterindex.private"):
        return path
    return None


def _read_json(path: Path) -> Optional[Dict[str, Any]]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    return data if isinstance(data, dict) else None


def _comic_title(comic_dir: Path) -> str:
    """从同目录的总索引里查书名；查不到就用目录名兜底。"""
    for index in comic_dir.parent.glob("*.comicindex.private"):
        data = _read_json(index)
        if not data:
            continue
        for item in data.get("comics") or []:
            if isinstance(item, dict) and item.get("dir") == comic_dir.name:
                title = str(item.get("title") or "").strip()
                if title:
                    return title
    return "漫画 " + comic_dir.name[:8]


def _chapters_of(comic_dir: Path) -> Optional[List[Dict[str, Any]]]:
    index = _chapter_index_in(comic_dir)
    if index is None:
        return None
    data = _read_json(index)
    if not data:
        return None
    chapters = []
    for item in data.get("chapters") or []:
        if not isinstance(item, dict) or not item.get("dir"):
            continue
        chapters.append(item)
    return chapters


NOTICE_HINTS = ("公告", "休刊", "通知", "notice")


def _is_notice(chapter: Dict[str, Any], page_count: int) -> bool:
    """单页、且标题带公告字样的条目视为站点公告，不算正章。"""
    if page_count > 1:
        return False
    text = (str(chapter.get("label") or "") + " " + str(chapter.get("name") or "")).lower()
    return any(hint in text for hint in NOTICE_HINTS)


def comic_payload(dir_path: str) -> Dict[str, Any]:
    comic_dir = Path(dir_path)
    if not comic_dir.is_dir():
        return {"error": "目录不存在：" + dir_path}
    chapters = _chapters_of(comic_dir)
    if chapters is None:
        return {"error": "这个目录里没有可用的章节索引"}
    items = []
    for position, chapter in enumerate(chapters):
        number = chapter.get("number")
        label = str(chapter.get("label") or "").strip() or f"第{number}章"
        count = len(chapter.get("pages") or [])
        items.append({
            "index": position,
            "label": label,
            "name": str(chapter.get("name") or "").strip(),
            "dir": str(chapter["dir"]),
            "count": count,
            "notice": _is_notice(chapter, count),
        })
    notice_total = sum(1 for item in items if item["notice"])
    return {
        "title": _comic_title(comic_dir),
        "dir": str(comic_dir),
        "chapters": items,
        "notices": notice_total,
        "real_chapters": len(items) - notice_total,
    }


def chapter_payload(comic_dir_path: str, chapter_dir_name: str) -> Dict[str, Any]:
    comic_dir = Path(comic_dir_path)
    if not comic_dir.is_dir():
        return {"error": "目录不存在：" + comic_dir_path}
    # 章节目录名必须是单段，避免传 ../../ 之类的路径
    if not chapter_dir_name or any(ch in chapter_dir_name for ch in ("/", "\\", "..")):
        return {"error": "章节参数无效"}
    chapter_dir = comic_dir / chapter_dir_name
    if not chapter_dir.is_dir():
        return {"error": "章节目录不存在"}

    chapters = _chapters_of(comic_dir) or []
    target = next((c for c in chapters if str(c.get("dir")) == chapter_dir_name), None)
    if target is None:
        return {"error": "章节索引里找不到这一章"}
    pages = [str(p) for p in (target.get("pages") or []) if p]
    images = [
        "/api/img?p=" + quote(str((chapter_dir / page).resolve()), safe="")
        for page in pages
    ]
    return {
        "label": str(target.get("label") or "").strip(),
        "name": str(target.get("name") or "").strip(),
        "images": images,
    }


def _comic_cover(comic_dir: Path, chapters: List[Dict[str, Any]]) -> Optional[Path]:
    """找封面图：优先总索引里的 cover，其次第一章第一页，最后扫任意一页。"""
    for index in comic_dir.parent.glob("*.comicindex.private"):
        data = _read_json(index)
        if not data:
            continue
        for item in data.get("comics") or []:
            if not isinstance(item, dict) or item.get("dir") != comic_dir.name:
                continue
            raw = str(item.get("cover") or "").strip().replace("\\", "/")
            if not raw.lower().endswith(".image.private"):
                break
            direct = Path(raw)
            if direct.is_absolute() and direct.is_file():
                return direct
            named = comic_dir / direct.name
            if named.is_file():
                return named
            break
    if chapters:
        first = chapters[0]
        pages = [str(p) for p in (first.get("pages") or []) if p]
        if pages:
            candidate = comic_dir / str(first["dir"]) / pages[0]
            if candidate.is_file():
                return candidate
    for chapter in chapters:
        folder = comic_dir / str(chapter.get("dir") or "")
        if folder.is_dir():
            for img in folder.glob("*.image.private"):
                return img
    return None


def library_payload(root_path: str) -> Dict[str, Any]:
    """列出保存目录下所有已下载的漫画，用于不依赖任务列表的浏览入口。"""
    root = Path(root_path) if root_path else Path(str(load_settings()["save_dir"]))
    if not root.is_dir():
        return {"error": "目录不存在：" + str(root), "comics": []}
    comics = []
    for sub in sorted(root.iterdir(), key=lambda p: p.name.lower()):
        if not sub.is_dir() or _chapter_index_in(sub) is None:
            continue
        chapters = _chapters_of(sub) or []
        cover = _comic_cover(sub, chapters)
        notice_total = sum(
            1 for c in chapters
            if _is_notice(c, len(c.get("pages") or []))
        )
        comics.append({
            "name": sub.name,
            "dir": str(sub),
            "title": _comic_title(sub),
            "chapters": len(chapters),
            "real_chapters": len(chapters) - notice_total,
            "notices": notice_total,
            "pages": sum(len(c.get("pages") or []) for c in chapters),
            "cover": ("/api/img?p=" + quote(str(cover.resolve()), safe="")) if cover else "",
        })
    return {"root": str(root), "comics": comics}


def _prune_root_index(root: Path, names: List[str]) -> List[str]:
    """从总索引里移除被删掉的漫画条目，避免留下幽灵记录。"""
    errors: List[str] = []
    gone = set(names)
    for index in root.glob("*.comicindex.private"):
        data = _read_json(index)
        if not data:
            continue
        before = [c for c in (data.get("comics") or []) if isinstance(c, dict)]
        after = [c for c in before if c.get("dir") not in gone]
        if len(after) == len(before):
            continue
        data["comics"] = after
        temp = Path(str(index) + ".tmp")
        try:
            temp.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            os.replace(temp, index)
        except OSError as exc:
            errors.append(f"更新总索引失败：{exc}")
    return errors


class LibraryDeleter:
    """后台删除已下载的漫画，逐文件计数以便前端显示进度。"""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._state: Dict[str, Any] = {
            "running": False, "finished": True, "stage": "idle",
            "done": 0, "total": 0, "current": "",
            "removed": [], "errors": [], "message": "",
        }

    def snapshot(self) -> Dict[str, Any]:
        with self._lock:
            data = dict(self._state)
            data["removed"] = list(self._state["removed"])
            data["errors"] = list(self._state["errors"])
            return data

    def _update(self, **fields: Any) -> None:
        with self._lock:
            self._state.update(fields)

    def start(self, names: List[str]) -> Dict[str, Any]:
        root = Path(str(load_settings()["save_dir"]))
        if not root.is_dir():
            return {"ok": False, "error": "保存目录不存在：" + str(root)}
        targets: List[Path] = []
        for name in names:
            name = str(name or "").strip()
            if not name or name in (".", "..") or any(ch in name for ch in ("/", "\\")):
                continue
            folder = root / name
            if folder.is_dir() and _chapter_index_in(folder) is not None:
                targets.append(folder)
        if not targets:
            return {"ok": False, "error": "没有可删除的漫画（目录已不存在或不是漫画目录）"}
        with self._lock:
            if self._state["running"]:
                return {"ok": False, "error": "上一次删除还没结束，请稍等"}
            self._state = {
                "running": True, "finished": False, "stage": "counting",
                "done": 0, "total": 0, "current": targets[0].name,
                "removed": [], "errors": [], "message": "正在统计文件…",
            }
        threading.Thread(target=self._run, args=(root, targets), daemon=True).start()
        return {"ok": True, "count": len(targets)}

    def _run(self, root: Path, targets: List[Path]) -> None:
        names = [f.name for f in targets]
        total = 0
        for folder in targets:
            for _, _, files in os.walk(folder):
                total += len(files)
        self._update(stage="deleting", total=total, done=0, message="正在删除…")

        done = 0
        removed: List[str] = []
        errors: List[str] = []
        for folder in targets:
            self._update(current=folder.name)
            for base, dirs, files in os.walk(folder, topdown=False):
                for name in files:
                    path = os.path.join(base, name)
                    try:
                        os.remove(path)
                        done += 1
                    except OSError as exc:
                        errors.append(f"{name}: {exc}")
                    if done % 200 == 0:
                        with self._lock:
                            self._state["done"] = done
                for name in dirs:
                    try:
                        os.rmdir(os.path.join(base, name))
                    except OSError:
                        pass
            try:
                os.rmdir(folder)
                removed.append(folder.name)
            except OSError as exc:
                errors.append(f"{folder.name}: 目录未能删除（{exc}）")

        errors.extend(_prune_root_index(root, names))
        fine = [n for n in names if n in removed]
        message = "已删除 %d 部漫画" % len(fine)
        if errors:
            message += "，%d 项失败" % len(errors)
        self._update(
            running=False, finished=True, stage="done",
            done=done, total=total, removed=removed, errors=errors, message=message,
        )
        # 删掉的漫画，导入列表里的书名链接也要跟着消失
        sync_import_links_async()


LIBRARY_DELETER = LibraryDeleter()


# ---------- 导入列表（书名目录联接） ----------
LINKS_MANIFEST = ".comic-links.json"
ILLEGAL_NAME_CHARS = '\\/:*?"<>|'
LINK_SYNC_LOCK = threading.Lock()


def _safe_link_name(text: str, fallback: str) -> str:
    name = str(text or "").strip()
    for ch in ILLEGAL_NAME_CHARS:
        name = name.replace(ch, "_")
    return name.strip(" .") or fallback


def _links_root(root: Path) -> Path:
    explicit = str(load_settings().get("import_links_dir") or "").strip()
    if explicit:
        return Path(explicit)
    return root.parent / "导入列表"


def _is_junction(path: Path) -> bool:
    try:
        return bool(os.lstat(path).st_file_attributes & 0x400)  # FILE_ATTRIBUTE_REPARSE_POINT
    except (OSError, AttributeError):
        return False


def _junction_target(path: Path) -> str:
    try:
        raw = os.readlink(path)
    except OSError:
        return ""
    if raw.startswith("\\\\?\\") or raw.startswith("\\??\\"):
        raw = raw[4:]
    try:
        return os.path.normcase(os.path.abspath(raw))
    except OSError:
        return ""


def _remove_junction(path: Path) -> bool:
    """删除目录联接本身；os.rmdir 对 junction 只移除链接，不会动目标里的文件。"""
    if not _is_junction(path):
        return False
    try:
        os.rmdir(path)
        return True
    except OSError:
        return False


def _create_junction(link: Path, target: Path) -> bool:
    if link.exists():
        return False
    try:
        subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(target)],
                       capture_output=True, check=False)
    except OSError:
        return False
    return link.exists()


def sync_import_links() -> Dict[str, Any]:
    """把保存目录下的漫画同步成「书名」目录联接，供私有相册导入时辨认。

    已存在的同名链接原样保留，只补新建、清理漫画已删除的链接。
    """
    if os.name != "nt":
        return {"ok": False, "error": "导入列表链接只支持 Windows"}
    if not LINK_SYNC_LOCK.acquire(timeout=30):
        return {"ok": False, "error": "上一次同步还没结束"}
    try:
        root = Path(str(load_settings()["save_dir"]))
        if not root.is_dir():
            return {"ok": False, "error": "保存目录不存在：" + str(root)}
        links_root = _links_root(root)
        try:
            links_root.mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            return {"ok": False, "error": "无法创建导入列表目录：" + str(exc)}

        manifest_path = links_root / LINKS_MANIFEST
        manifest: Dict[str, str] = {}
        if manifest_path.is_file():
            try:
                data = json.loads(manifest_path.read_text(encoding="utf-8"))
                links = data.get("links") if isinstance(data, dict) else None
                if isinstance(links, dict):
                    manifest = {str(k): str(v) for k, v in links.items()}
            except (OSError, json.JSONDecodeError):
                manifest = {}

        comics = []
        for sub in sorted(root.iterdir(), key=lambda p: p.name.lower()):
            if not sub.is_dir():
                continue
            chapters = _chapters_of(sub)
            if chapters is None:
                continue
            comics.append({
                "name": sub.name,
                "target": str(sub),
                "real": os.path.normcase(os.path.abspath(str(sub))),
                "title": _comic_title(sub),
                "chapters": len(chapters),
            })

        existings: Dict[str, str] = {}
        for entry in links_root.iterdir():
            if entry.is_dir() and _is_junction(entry):
                real = _junction_target(entry)
                if real and real not in existings:
                    existings[real] = entry.name
        used = set(existings.values())

        created: List[str] = []
        kept: List[str] = []
        removed: List[str] = []
        errors: List[str] = []

        # 漫画已经不在了，对应链接一并清掉
        alive = {c["name"] for c in comics}
        for dirname, linkname in list(manifest.items()):
            if dirname in alive:
                continue
            if _remove_junction(links_root / linkname):
                removed.append(linkname)
                used.discard(linkname)
            manifest.pop(dirname, None)

        bases = {c["name"]: _safe_link_name(c["title"], "漫画 " + c["name"][:8]) for c in comics}
        counts: Dict[str, int] = {}
        for base in bases.values():
            counts[base] = counts.get(base, 0) + 1

        for comic in comics:
            real = comic["real"]
            if real in existings:
                name = existings[real]
                kept.append(name)
                manifest[comic["name"]] = name
                continue
            base = bases[comic["name"]]
            name = base + ("（%d话）" % comic["chapters"] if counts.get(base, 0) > 1 else "")
            final, seq = name, 2
            while final in used:
                final = "%s（%d）" % (name, seq)
                seq += 1
            if _create_junction(links_root / final, Path(comic["target"])):
                created.append(final)
                used.add(final)
                manifest[comic["name"]] = final
            else:
                errors.append("创建链接失败：" + final)

        manifest_path.write_text(
            json.dumps({"links": manifest}, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8")
        return {
            "ok": True,
            "dir": str(links_root),
            "count": len(comics),
            "created": created,
            "kept": len(kept),
            "removed": removed,
            "errors": errors,
        }
    finally:
        LINK_SYNC_LOCK.release()


def sync_import_links_async() -> None:
    threading.Thread(target=sync_import_links, daemon=True).start()


# ---------- 保存目录迁移 ----------

def probe_library(root: str) -> Dict[str, Any]:
    """快速看一下目录里有多少部漫画，用于判断改路径前是否需要迁移。

    只数一级子目录，不递归统计文件——6 万个文件递归 stat 会被杀毒拖到分钟级，
    那时候用户只是在改个路径，不该卡这么久。
    """
    path = Path(root)
    if not path.is_dir():
        return {"exists": False, "comics": 0}
    comics = 0
    for sub in path.iterdir():
        try:
            if sub.is_dir() and _chapters_of(sub) is not None:
                comics += 1
        except OSError:
            continue
    return {"exists": True, "comics": comics}


class LibraryMover:
    """把旧保存目录里的漫画整体搬到新保存目录。

    同一块盘走目录 rename（瞬时完成）；跨盘逐文件搬，边搬边报进度。
    搬完自动把「导入列表」的书名联接重指到新目录，再写入新的 save_dir。
    """

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self._state: Dict[str, Any] = {
            "running": False,
            "stage": "idle",          # idle | move | links | save | sync | done | error
            "from": "",
            "to": "",
            "total_files": 0,
            "done_files": 0,
            "total_bytes": 0,
            "done_bytes": 0,
            "current": "",
            "ok": False,
            "error": "",
            "warnings": [],
            "started_at": 0.0,
            "finished_at": 0.0,
        }

    def snapshot(self) -> Dict[str, Any]:
        with self.lock:
            data = dict(self._state)
            data["warnings"] = list(self._state["warnings"])
            return data

    def _update(self, **fields: Any) -> None:
        with self.lock:
            self._state.update(fields)

    def start(self, to_dir: str) -> Dict[str, Any]:
        old = str(load_settings()["save_dir"]).strip()
        new = str(to_dir or "").strip().strip('"')
        error = self._validate(old, new)
        if error:
            return {"ok": False, "error": error}
        with self.lock:
            if self._state["running"]:
                return {"ok": False, "error": "上一次迁移还没结束"}
            self._state.update({
                "running": True, "stage": "move", "from": old, "to": new,
                "total_files": 0, "done_files": 0, "total_bytes": 0, "done_bytes": 0,
                "current": "", "ok": False, "error": "", "warnings": [],
                "started_at": time.time(), "finished_at": 0.0,
            })
        threading.Thread(target=self._run, args=(Path(old), Path(new)), daemon=True).start()
        return {"ok": True, "started": True, "from": old, "to": new}

    @staticmethod
    def _validate(old: str, new: str) -> str:
        if not new:
            return "新的保存路径不能为空"
        old_p = Path(old)
        new_p = Path(new)
        try:
            old_abs = old_p.resolve()
            new_abs = new_p.resolve()
        except OSError:
            return "路径不合法"
        if os.path.normcase(str(old_abs)) == os.path.normcase(str(new_abs)):
            return "新旧保存路径相同"
        if _path_inside(new_abs, old_abs) or _path_inside(old_abs, new_abs):
            return "新旧目录不能互相嵌套，换一个同层级目录或另一个盘的位置"
        if new_abs.exists():
            if not new_abs.is_dir():
                return "目标路径已存在同名文件，换个目录"
            try:
                if any(new_abs.iterdir()):
                    return "目标目录不是空的，请选一个空目录或新的目录"
            except OSError as exc:
                return "读不了目标目录：" + str(exc)
        return ""

    def _run(self, old: Path, new: Path) -> None:
        warnings: List[str] = []
        try:
            # 先试整目录 rename：同盘是瞬时的，6 万个文件也不用逐个碰
            renamed = False
            try:
                new.parent.mkdir(parents=True, exist_ok=True)
                if new.exists():
                    os.rmdir(str(new))          # 前面已校验过，这里只可能是空目录
                os.rename(str(old), str(new))
                renamed = True
            except OSError:
                renamed = False

            if not renamed:
                # 跨盘才会走这里：逐个文件复制，边搬边累加，不预先统计
                self._update(stage="move", total_files=0, done_files=0,
                             total_bytes=0, done_bytes=0)
                new.mkdir(parents=True, exist_ok=True)
                done_files = 0
                done_bytes = 0
                for base, _dirs, names in os.walk(old):
                    rel = os.path.relpath(base, old)
                    dst_dir = new if rel == "." else new / rel
                    try:
                        dst_dir.mkdir(parents=True, exist_ok=True)
                    except OSError as exc:
                        warnings.append("建目录失败 %s：%s" % (rel, exc))
                        continue
                    for name in names:
                        src = Path(base) / name
                        dst = dst_dir / name
                        try:
                            size = src.stat().st_size
                        except OSError:
                            size = 0
                        try:
                            if not dst.exists():
                                shutil.move(str(src), str(dst))
                            done_files += 1
                            done_bytes += size
                        except OSError as exc:
                            warnings.append("搬运失败 %s：%s" % (name, exc))
                        self._update(done_files=done_files, done_bytes=done_bytes,
                                     current=name)
                for base, _dirs, _names in os.walk(old, topdown=False):
                    try:
                        os.rmdir(base)
                    except OSError:
                        pass

            self._update(stage="links", current="")
            self._relink(old, new, warnings)

            self._update(stage="save")
            save_settings({"save_dir": str(new)})

            self._update(stage="sync")
            try:
                result = sync_import_links()
                if not result.get("ok"):
                    warnings.append("同步导入列表：" + str(result.get("error") or "未知错误"))
            except Exception as exc:  # noqa: BLE001
                warnings.append("同步导入列表失败：" + str(exc))

            self._update(stage="done", running=False, ok=True,
                         warnings=warnings, current="", finished_at=time.time())
        except Exception as exc:  # noqa: BLE001
            self._update(stage="error", running=False, ok=False,
                         error=str(exc), warnings=warnings, finished_at=time.time())

    def _relink(self, old_root: Path, new_root: Path, warnings: List[str]) -> None:
        """重指「导入列表」里的书名联接，尽量沿用原来的书名。"""
        old_links = _links_root(old_root)
        new_links = _links_root(new_root)
        same_place = os.path.normcase(str(old_links)) == os.path.normcase(str(new_links))

        merged: Dict[str, str] = {}
        for root in (old_links, new_links):
            manifest_path = root / LINKS_MANIFEST
            if not manifest_path.is_file():
                continue
            data = _read_json(manifest_path) or {}
            links = data.get("links") if isinstance(data, dict) else None
            if not isinstance(links, dict):
                continue
            for key, value in links.items():
                key, value = str(key), str(value or "").strip()
                if key in merged or not value:
                    continue
                merged[key] = value

        # 清单里没记到的，从现有联接本身反推（目录名 → 链接名）
        for root in (new_links, old_links):
            if not root.is_dir():
                continue
            for entry in root.iterdir():
                if not entry.is_dir() or not _is_junction(entry):
                    continue
                target_name = Path(_junction_target(entry)).name
                if target_name and target_name not in merged:
                    merged[target_name] = entry.name

        # 旧联接全部指向旧绝对路径，搬完就是死链，统一清掉后按清单重建
        for root in {old_links, new_links}:
            if not root.is_dir():
                continue
            for entry in root.iterdir():
                if entry.is_dir() and _is_junction(entry):
                    _remove_junction(entry)

        try:
            new_links.mkdir(parents=True, exist_ok=True)
            (new_links / LINKS_MANIFEST).write_text(
                json.dumps({"links": merged}, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8")
        except OSError as exc:
            warnings.append("写导入列表清单失败：" + str(exc))
            return

        created = 0
        for dirname, linkname in merged.items():
            target = new_root / dirname
            if not target.is_dir():
                continue
            if _create_junction(new_links / linkname, target):
                created += 1
            else:
                warnings.append("重指书名联接失败：" + linkname)
        if created:
            pass

        if not same_place and old_links.is_dir():
            try:
                (old_links / LINKS_MANIFEST).unlink(missing_ok=True)
                if not any(old_links.iterdir()):
                    os.rmdir(str(old_links))
            except OSError:
                pass


def _path_inside(child: Path, parent: Path) -> bool:
    try:
        child.relative_to(parent)
        return True
    except ValueError:
        return False


LIBRARY_MOVER = LibraryMover()


def image_type(data: bytes) -> str:
    if data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return "image/webp"
    if data[:3] == b"\xff\xd8\xff":
        return "image/jpeg"
    if data[:4] == b"\x89PNG":
        return "image/png"
    if data[:6] in (b"GIF87a", b"GIF89a"):
        return "image/gif"
    return "application/octet-stream"


class Handler(BaseHTTPRequestHandler):
    server_version = "ComicWeb/1.0"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt: str, *args: Any) -> None:  # 不刷控制台
        return

    # ---------- 基础 ----------
    def _send(self, code: int, body: bytes, content_type: str,
              cache: str = "no-store") -> None:
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", cache)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, data: Any, code: int = 200) -> None:
        self._send(
            code,
            json.dumps(data, ensure_ascii=False).encode("utf-8"),
            "application/json; charset=utf-8",
        )

    def _read_json(self) -> Dict[str, Any]:
        length = int(self.headers.get("Content-Length") or 0)
        if length <= 0:
            return {}
        try:
            return json.loads(self.rfile.read(length).decode("utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError):
            return {}

    # ---------- GET ----------
    def do_GET(self) -> None:  # noqa: N802
        parsed = urlparse(self.path)
        path = parsed.path
        if path in ("/", "/index.html"):
            if not HTML_PATH.exists():
                self._send(500, "缺少 comic_web.html".encode("utf-8"), "text/plain; charset=utf-8")
                return
            self._send(200, HTML_PATH.read_bytes(), "text/html; charset=utf-8")
            return
        if path == "/api/tasks":
            self._json({"tasks": MANAGER.snapshot()})
            return
        if path == "/view":
            if not VIEW_PATH.exists():
                self._send(500, "缺少 comic_view.html".encode("utf-8"),
                           "text/plain; charset=utf-8")
                return
            self._send(200, VIEW_PATH.read_bytes(), "text/html; charset=utf-8")
            return
        if path == "/api/comic":
            target = (parse_qs(parsed.query).get("dir") or [""])[0]
            self._json(comic_payload(target) if target else {"error": "缺少 dir 参数"})
            return
        if path == "/api/library":
            target = (parse_qs(parsed.query).get("root") or [""])[0]
            self._json(library_payload(target))
            return
        if path == "/api/library/delete/status":
            self._json(LIBRARY_DELETER.snapshot())
            return
        if path == "/api/library/move/status":
            self._json(LIBRARY_MOVER.snapshot())
            return
        if path == "/api/chapter":
            query = parse_qs(parsed.query)
            target = (query.get("dir") or [""])[0]
            chapter = (query.get("ch") or [""])[0]
            if not target or not chapter:
                self._json({"error": "缺少 dir 或 ch 参数"})
                return
            self._json(chapter_payload(target, chapter))
            return
        if path == "/api/img":
            raw = (parse_qs(parsed.query).get("p") or [""])[0]
            if not raw:
                self._send(404, b"missing p", "text/plain")
                return
            image = Path(raw)
            # 注意 Path.suffix 只会给出 ".private"，这里必须按完整后缀判断
            if not image.name.lower().endswith(".image.private") or not image.is_file():
                self._send(404, b"not found", "text/plain")
                return
            try:
                size = image.stat().st_size
                if size <= 0 or size > IMG_MAX_BYTES:
                    self._send(404, b"bad size", "text/plain")
                    return
                data = image.read_bytes()
            except OSError:
                self._send(404, b"read error", "text/plain")
                return
            # 文件名是按图片 URL 定的 uuid，内容不会变，可以长时间缓存
            self._send(200, data, image_type(data),
                       cache="public, max-age=31536000, immutable")
            return
        if path == "/api/settings":
            self._json({"settings": load_settings()})
            return
        if path == "/api/reveal":
            target = (parse_qs(parsed.query).get("path") or [""])[0]
            self._json({"ok": self._reveal(target)} if target else {"ok": False, "error": "缺少路径"})
            return
        self._json({"error": "not found"}, 404)

    # ---------- POST ----------
    def do_POST(self) -> None:  # noqa: N802
        path = urlparse(self.path).path
        payload = self._read_json()

        if path == "/api/tasks":
            if LIBRARY_MOVER.snapshot()["running"]:
                self._json({"added": 0, "tasks": [],
                            "error": "正在迁移漫画目录，稍后再开始下载"})
                return
            urls = payload.get("urls") or []
            if isinstance(urls, str):
                urls = [line for line in urls.splitlines() if line.strip()]
            mode = "test" if payload.get("mode") == "test" else "download"
            created = MANAGER.add_tasks([str(u) for u in urls], mode)
            self._json({"added": len(created), "tasks": created})
            return

        if path == "/api/library/delete":
            names = payload.get("dirs") or []
            if isinstance(names, str):
                names = [names]
            self._json(LIBRARY_DELETER.start([str(n) for n in names]))
            return

        if path == "/api/tasks/cancel":
            self._json({"ok": MANAGER.cancel(str(payload.get("id") or ""))})
            return

        if path == "/api/tasks/remove":
            self._json({"ok": MANAGER.remove(str(payload.get("id") or ""))})
            return

        if path == "/api/tasks/clear":
            self._json({"removed": MANAGER.clear_finished()})
            return

        if path == "/api/settings":
            patch = payload.get("settings") or {}
            new_dir = str(patch.get("save_dir") or "").strip().strip('"')
            old_dir = str(load_settings()["save_dir"]).strip()
            # 改了保存路径、旧目录里还有漫画：先让前端确认要不要一起搬过去
            if (new_dir and not payload.get("skip_migrate")
                    and os.path.normcase(os.path.abspath(new_dir))
                    != os.path.normcase(os.path.abspath(old_dir))):
                info = probe_library(old_dir)
                if info["comics"] > 0:
                    self._json({
                        "need_migrate": True,
                        "from": old_dir,
                        "to": new_dir,
                        "comics": info["comics"],
                        "links_from": str(_links_root(Path(old_dir))),
                        "links_to": str(_links_root(Path(new_dir))),
                    })
                    return
            settings = save_settings(patch)
            if "max_parallel" in patch:
                MANAGER.set_max_parallel(int(settings["max_parallel"]))
            self._json({"settings": settings})
            return

        if path == "/api/library/move":
            to_dir = str(payload.get("to") or payload.get("save_dir") or "")
            self._json(LIBRARY_MOVER.start(to_dir))
            return

        if path == "/api/open":
            target = str(payload.get("path") or "").strip()
            if not target:
                target = str(load_settings()["save_dir"])
            ok, error = self._reveal(target), ""
            if not ok:
                error = "路径不存在"
            self._json({"ok": ok, "error": error, "path": target})
            return

        self._json({"error": "not found"}, 404)

    @staticmethod
    def _reveal(target: str) -> bool:
        path = Path(target)
        if not path.exists():
            return False
        try:
            if path.is_dir():
                subprocess.Popen(["explorer", str(path)], close_fds=True)
            else:
                subprocess.Popen(["explorer", f"/select,{path}"], close_fds=True)
            return True
        except Exception:  # noqa: BLE001
            try:
                os.startfile(str(path))  # type: ignore[attr-defined]
                return True
            except Exception:  # noqa: BLE001
                return False


def pick_port(preferred: int) -> int:
    import socket

    for port in range(preferred, preferred + 30):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                sock.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    raise SystemExit("找不到可用端口")


def main() -> int:
    settings = load_settings()
    if "--sync-links" in sys.argv:
        result = sync_import_links()
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0 if result.get("ok") else 1
    port_arg = "--port" in sys.argv
    if port_arg:
        try:
            settings["port"] = int(sys.argv[sys.argv.index("--port") + 1])
        except (IndexError, ValueError):
            pass
    port = pick_port(int(settings["port"]))
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    url = f"http://127.0.0.1:{port}/"
    print(f"漫画下载页面: {url}")
    print(f"保存目录:     {settings['save_dir']}")
    try:
        links = sync_import_links()
        if links.get("ok"):
            print(f"导入列表:     {links['dir']}（{links['count']} 部，新建 {len(links['created'])} 个）")
        else:
            print(f"导入列表:     同步失败 - {links.get('error')}")
    except Exception as exc:  # noqa: BLE001
        print(f"导入列表:     同步失败 - {exc}")
    print("关闭这个窗口即停止服务（正在下载的任务会中断，重开后会跳过已下好的页）")
    if settings.get("auto_open_browser") and "--no-browser" not in sys.argv:
        threading.Timer(1.0, lambda: webbrowser.open(url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        MANAGER.executor.shutdown(wait=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
