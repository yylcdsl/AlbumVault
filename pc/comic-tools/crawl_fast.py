#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""并发版下载入口：复用 comic_crawler.py 的解析/索引能力，只把“页下载”改成多线程并发。

原脚本 comic_crawler.py 每页串行下载，且每页固定 sleep(delay=0.4~0.5)，单进程大约
40 页/分钟。这里在不改动 comic_crawler.py 的前提下：

1) 复用 crawl_rouman5.py 的 RSC imagePaths 提取（import 即生效）；
2) 章节解析、图片地址解析、文件命名、索引格式全部沿用原脚本；
3) 每个章节内用线程池并发下载页（默认 8 并发，每线程独立 Session）；
4) 断点续跑：已存在的页直接跳过，章节索引按“已有条目 + 本次条目”合并写回；
5) 输出与原脚本一致的「完成：书名，N 章，xxxx 页，失败 N 项」，便于定时任务识别。

用法：
    python tools/crawl_fast.py \
        --url "https://rouman5.com/books/xxxx" \
        --config tools/site.rouman5.json \
        --out ./comic-test/comic \
        --workers 8 --delay 0.05

也可以作为模块被本地 Web 服务调用：download_comic(url=..., on_progress=回调)。
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import threading
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))

import comic_crawler as cc  # noqa: E402
import crawl_rouman5  # noqa: F401,E402  触发 RSC imagePaths 补丁

ProgressCallback = Optional[Callable[[Dict[str, Any]], None]]
LogCallback = Optional[Callable[[str, bool], None]]


class TaskCancelled(Exception):
    """进度回调抛出的取消信号，冒泡到调用方即可（已下好的章节索引是完整的）。"""


def parse_args(argv: Optional[List[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="并发漫画下载（复用 comic_crawler）")
    parser.add_argument("--url", required=True, help="漫画详情页 URL")
    parser.add_argument("--config", required=True, help="站点配置文件")
    parser.add_argument("--out", required=True, help="输出根目录")
    parser.add_argument("--cookie", default=None, help="可选 Cookie")
    parser.add_argument("--header", action="append", default=[], help="额外请求头 K:V")
    parser.add_argument("--timeout", type=int, default=30, help="单次请求超时秒数")
    parser.add_argument("--delay", type=float, default=0.05, help="页间最小间隔（主线程）")
    parser.add_argument("--workers", type=int, default=8, help="并发下载线程数")
    parser.add_argument("--limit", type=int, default=0, help="只处理前 N 章")
    parser.add_argument("--pages-limit", type=int, default=0, help="每章只处理前 N 页")
    parser.add_argument("--comic-title", default=None, help="覆盖漫画标题")
    parser.add_argument("--overwrite", action="store_true", help="覆盖已存在的页")
    parser.add_argument("--verbose", action="store_true", help="输出更多细节")
    return parser.parse_args(argv)


def load_existing_entries(path: Path) -> Dict[str, Dict[str, Any]]:
    if not path.exists():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError):
        return {}
    out: Dict[str, Dict[str, Any]] = {}
    for item in data.get("chapters") or []:
        if isinstance(item, dict) and item.get("dir"):
            out[str(item["dir"])] = item
    return out


def download_comic(
    url: str,
    config_path: str,
    out: str,
    cookie: Optional[str] = None,
    headers: Optional[List[str]] = None,
    timeout: int = 30,
    delay: float = 0.05,
    workers: int = 8,
    limit: int = 0,
    pages_limit: int = 0,
    comic_title: Optional[str] = None,
    overwrite: bool = False,
    verbose: bool = False,
    log: LogCallback = None,
    on_progress: ProgressCallback = None,
) -> Dict[str, Any]:
    """下载/测试一部漫画，返回结果字典。

    limit > 0 时只下前 limit 章（Web 的“测试”模式用它只下前 3 章）。
    on_progress 接收事件字典，形如：
        {"type": "chapter", "done": 22, "total": 124, "current": "第23話 ...",
         "pages": 5123, "failures": 0}
    """

    def emit(msg: str) -> None:
        if log is not None:
            log(msg, False)
        else:
            print(msg, flush=True)

    def emit_err(msg: str) -> None:
        if log is not None:
            log(msg, True)
        else:
            print(msg, file=sys.stderr, flush=True)

    def progress(event: Dict[str, Any]) -> None:
        if on_progress is not None:
            on_progress(event)

    config: Dict[str, Any] = cc.load_config(config_path)
    session = cc.build_session(config, cookie, headers or [])
    out_root = Path(out).resolve()

    progress({"type": "stage", "stage": "resolving", "message": "解析漫画页面…"})
    emit(f"漫画页面: {url}")
    resp = cc.fetch(session, url, timeout)
    soup = cc.make_soup(resp.content)
    base_url = resp.url or url

    title = comic_title or cc.select_text(soup, config.get("title_selector"))
    if not title and soup.title:
        title = soup.title.get_text(" ", strip=True)
    title = title or "未命名漫画"
    subtitle = cc.select_text(soup, config.get("subtitle_selector"))
    emit(f"漫画标题: {title}" + (f" / {subtitle}" if subtitle else ""))

    chapters = cc.collect_chapter_links(
        session, url, config, timeout, delay, verbose=True
    )
    if not chapters:
        emit_err("没有解析到章节。")
        progress({"type": "error", "message": "没有解析到章节"})
        return {"ok": False, "title": title, "error": "没有解析到章节"}
    if limit > 0:
        chapters = chapters[:limit]
    strip_pattern = config.get("chapter_title_strip_pattern")
    if strip_pattern:
        import re as _re

        for chapter in chapters:
            chapter.title = _re.sub(strip_pattern, "", chapter.title).strip()
    emit(f"章节数量: {len(chapters)}")
    progress(
        {
            "type": "ready",
            "title": title,
            "subtitle": subtitle,
            "total": len(chapters),
        }
    )

    comic_uuid = uuid.uuid5(cc.UUID_NAMESPACE, url)
    comic_dir = out_root / str(comic_uuid)
    chapter_index_uuid = uuid.uuid5(cc.UUID_NAMESPACE, url + "#chapters")
    chapter_index_path = comic_dir / f"{chapter_index_uuid}.chapterindex.private"
    out_root.mkdir(parents=True, exist_ok=True)
    (out_root / ".nomedia").touch()
    comic_dir.mkdir(parents=True, exist_ok=True)

    existing = load_existing_entries(chapter_index_path)
    chapter_entries: List[Dict[str, Any]] = []
    first_page_filename: Optional[str] = None
    first_page_path: Optional[Path] = None
    failures: List[str] = []
    total_pages = 0
    started = time.time()

    thread_local = threading.local()

    def worker_session():
        sess = getattr(thread_local, "session", None)
        if sess is None:
            sess = cc.build_session(config, cookie, headers or [])
            thread_local.session = sess
        return sess

    def fetch_page(page_url: str, dest: Path, referer: str) -> Tuple[int, Optional[str]]:
        try:
            cc.download_image(
                worker_session(), page_url, dest, referer=referer, timeout=timeout,
                overwrite=overwrite,
            )
            return 0, None
        except Exception as exc:  # noqa: BLE001
            return 1, str(exc)

    def write_index(entries: List[Dict[str, Any]]) -> None:
        merged: Dict[str, Dict[str, Any]] = {}
        for entry in existing.values():
            merged[str(entry["dir"])] = entry
        for entry in entries:
            merged[str(entry["dir"])] = entry
        ordered: List[Dict[str, Any]] = []
        seen = set()
        for chapter in chapters:
            key = str(uuid.uuid5(cc.UUID_NAMESPACE, chapter.url))
            if key in merged and key not in seen:
                ordered.append(merged[key])
                seen.add(key)
        for key, entry in merged.items():  # 历史里存在但本次列表没有的章节也保留
            if key not in seen:
                ordered.append(entry)
        # 按章节编号排序更稳妥（number 缺失时排到后面）
        ordered.sort(key=lambda e: (e.get("number") is None, e.get("number") or 0))
        cc.atomic_write_json(chapter_index_path, {"version": 1, "chapters": ordered})

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        for index, chapter in enumerate(chapters, start=1):
            number, name, label = cc.parse_chapter_title(chapter.title, index)
            display = (label or f"第{number}章") + (
                f" {name}" if name and name != label else ""
            )
            elapsed = time.time() - started
            emit(
                f"[{index}/{len(chapters)}] {display}  "
                f"(已用 {elapsed/60:.1f} 分钟，{total_pages} 页)"
            )
            progress(
                {
                    "type": "chapter",
                    "done": index - 1,
                    "total": len(chapters),
                    "current": display,
                    "pages": total_pages,
                    "failures": len(failures),
                }
            )

            try:
                image_urls = cc.collect_chapter_images(
                    session, chapter.url, config, timeout, delay,
                    verbose=verbose,
                )
            except Exception as exc:  # noqa: BLE001
                emit_err(f"  章节页解析失败: {exc}")
                failures.append(f"{display}: {exc}")
                continue

            if pages_limit > 0:
                image_urls = image_urls[:pages_limit]
            if not image_urls:
                emit_err("  没有解析到图片，跳过")
                failures.append(f"{display}: 没有图片")
                continue

            chapter_uuid = uuid.uuid5(cc.UUID_NAMESPACE, chapter.url)
            chapter_dir = comic_dir / str(chapter_uuid)
            chapter_dir.mkdir(parents=True, exist_ok=True)

            futures = []
            names: List[str] = []
            for image_url in image_urls:
                filename = f"{uuid.uuid5(cc.UUID_NAMESPACE, image_url)}.image.private"
                names.append(filename)
                futures.append(
                    pool.submit(fetch_page, image_url, chapter_dir / filename, chapter.url)
                )

            page_names: List[str] = []
            # 注意：这里不能用 name 作为循环变量，否则会覆盖上面 parse_chapter_title
            # 得到的章节标题，导致写索引时 name 变成最后一页的文件名。
            for page_index, (fut, page_name) in enumerate(zip(futures, names), start=1):
                code, err = fut.result()
                if code == 0:
                    page_names.append(page_name)
                    if first_page_path is None:
                        first_page_path = chapter_dir / page_name
                        first_page_filename = page_name
                else:
                    emit_err(f"  第{page_index}页下载失败: {err}")
                    failures.append(f"{display} 第{page_index}页: {err}")
                if page_index % 20 == 0 or page_index == len(names):
                    emit(f"  已处理 {page_index}/{len(names)} 页")
                    progress(
                        {
                            "type": "pages",
                            "done": page_index,
                            "total": len(names),
                            "chapter": display,
                            "chaptersDone": index - 1,
                            "chaptersTotal": len(chapters),
                            "pages": total_pages + len(page_names),
                            "failures": len(failures),
                        }
                    )

            if not page_names:
                failures.append(f"{display}: 图片全部失败")
                continue

            total_pages += len(page_names)
            entry: Dict[str, Any] = {
                "number": number,
                "name": name,
                "dir": str(chapter_uuid),
                "pages": page_names,
            }
            if label:
                entry["label"] = label
            chapter_entries.append(entry)
            write_index(chapter_entries)
            progress(
                {
                    "type": "chapter_done",
                    "done": index,
                    "total": len(chapters),
                    "current": display,
                    "pages": total_pages,
                    "failures": len(failures),
                }
            )

    if not chapter_entries:
        emit_err("没有成功解析到任何章节")
        progress({"type": "error", "message": "没有成功解析到任何章节"})
        return {"ok": False, "title": title, "error": "没有成功解析到任何章节"}

    cover_filename: Optional[str] = None
    cover_url = cc.extract_cover_url(soup, base_url, config)
    if cover_url:
        cover_filename = f"{uuid.uuid5(cc.UUID_NAMESPACE, cover_url)}.image.private"
        try:
            cc.download_image(
                session, cover_url, comic_dir / cover_filename, referer=url,
                timeout=timeout, overwrite=overwrite,
            )
        except Exception as exc:  # noqa: BLE001
            emit_err(f"封面上传失败，改用第一页: {exc}")
            cover_filename = None
    if not cover_filename:
        if first_page_path is not None:
            cover_filename = (
                f"{uuid.uuid5(cc.UUID_NAMESPACE, 'cover:' + first_page_path.name)}"
                ".image.private"
            )
            shutil.copyfile(first_page_path, comic_dir / cover_filename)
        else:
            cover_filename = first_page_filename

    comic_entry: Dict[str, Any] = {
        "title": title,
        "dir": str(comic_uuid),
        "chapters": chapter_index_path.name,
    }
    if subtitle:
        comic_entry["subtitle"] = subtitle
    if cover_filename:
        comic_entry["cover"] = cover_filename

    root_index_path = cc.write_root_index(out_root, comic_entry)
    emit(
        f"完成：{title}，{len(chapter_entries)} 章，{total_pages} 页，"
        f"失败 {len(failures)} 项"
    )
    emit(f"漫画目录: {comic_dir}")
    emit(f"总索引:   {root_index_path}")
    if failures:
        emit("失败明细：")
        for item in failures:
            emit(f"  - {item}")

    result = {
        "ok": True,
        "title": title,
        "subtitle": subtitle,
        "chapters": len(chapter_entries),
        "pages": total_pages,
        "failures": len(failures),
        "failure_list": failures,
        "comic_dir": str(comic_dir),
        "root_index": str(root_index_path),
        "seconds": round(time.time() - started, 1),
    }
    progress({"type": "done", **result})
    return result


def main(argv: Optional[List[str]] = None) -> int:
    args = parse_args(argv)
    try:
        result = download_comic(
            url=args.url,
            config_path=args.config,
            out=args.out,
            cookie=args.cookie,
            headers=args.header,
            timeout=args.timeout,
            delay=args.delay,
            workers=args.workers,
            limit=args.limit,
            pages_limit=args.pages_limit,
            comic_title=args.comic_title,
            overwrite=args.overwrite,
            verbose=args.verbose,
        )
    except Exception as exc:  # noqa: BLE001
        print(f"失败：{exc}", file=sys.stderr)
        return 1
    return 0 if result.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
