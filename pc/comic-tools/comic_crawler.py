#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
漫画辅助下载脚本（仅用于测试你有权访问的内容）

把一个在线漫画按本项目约定的格式下载到本地，便于导入 App 做测试。

输出结构（--out 指向 comic 模块根目录）：
    <out>/.nomedia
    <out>/<comic-index-uuid>.comicindex.private
    <out>/<comic-uuid>/<cover-uuid>.image.private
    <out>/<comic-uuid>/<chapter-index-uuid>.chapterindex.private
    <out>/<comic-uuid>/<chapter-uuid>/<page-uuid>.image.private

依赖：
    pip install requests beautifulsoup4

示例：
    python comic_crawler.py \
        --url "https://example.com/comic/xxx" \
        --config comic_site.example.json \
        --out ./comic-test/comic \
        --limit 3 --pages-limit 10

注意：
    请遵守目标站点的 robots.txt、服务条款和版权要求，仅下载你有权使用的内容。
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import sys
import time
import uuid
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Set, Tuple
from urllib.parse import urljoin

import requests
from bs4 import BeautifulSoup

# 固定命名空间：同一 URL 每次生成相同 UUID，便于断点续跑
UUID_NAMESPACE = uuid.uuid5(uuid.NAMESPACE_URL, "album-comic-crawler-v1")

DEFAULT_HEADERS = {
    "User-Agent": (
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/120.0 Safari/537.36"
    ),
    "Accept": (
        "text/html,application/xhtml+xml,application/xml;q=0.9,"
        "image/avif,image/webp,*/*;q=0.8"
    ),
    "Accept-Language": "zh-CN,zh;q=0.9,en;q=0.8",
}

DEFAULT_CONFIG: Dict[str, Any] = {
    # 漫画标题、副标题、封面
    "title_selector": "h1",
    "subtitle_selector": None,
    "cover_selector": None,
    # 章节列表
    "chapter_link_selector": "a",
    "chapter_link_attr": "href",
    "chapter_title_attr": None,
    # 章节标题清理正则，例如去掉站点附加的 " F FREE"
    "chapter_title_strip_pattern": None,
    "list_next_selector": None,
    "reverse_chapters": False,
    # 章节图片
    "image_selector": "img",
    "image_attrs": [
        "data-src",
        "data-original",
        "data-lazy-src",
        "data-original-src",
        "data-url",
        "src",
    ],
    "chapter_next_selector": None,
    # 可选过滤：只保留 URL 匹配该正则的图片，例如 "\\.jpg|\\.png"
    "image_url_pattern": None,
    # 图片 alt 中的页码特征，用于自动识别章节图片
    "image_alt_pattern": r"page\s*\d+|第\s*\d+\s*页",
    # 自动识别图片数量上限，超过则认为混入了非章节图片
    "max_auto_images": 500,
    # 翻页上限，防止死循环
    "max_list_pages": 20,
    "max_chapter_pages": 50,
    # 额外请求头，会覆盖默认值
    "headers": {},
}

CHAPTER_PATTERNS = [
    re.compile(r"第\s*([0-9]+|[零〇一二三四五六七八九十百千两]+)\s*[章話话回集节節]"),
    re.compile(r"(?:chapter|chap|ch\.?)\s*([0-9]+)", re.IGNORECASE),
    re.compile(r"([0-9]+)\s*[話话集节節]"),
]

REQUEST_TIMEOUT = 20
REQUEST_RETRIES = 3


@dataclass
class ChapterLink:
    title: str
    url: str


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="下载在线漫画并按 App 约定格式输出"
    )
    parser.add_argument("--url", required=True, help="漫画章节列表页 URL")
    parser.add_argument(
        "--config",
        required=True,
        help="站点选择器配置 JSON，参考 comic_site.example.json",
    )
    parser.add_argument(
        "--out",
        default="./comic-test/comic",
        help="输出目录，应指向 App 的 comic 模块根目录",
    )
    parser.add_argument("--limit", type=int, default=0, help="最多下载多少章，0 表示不限制")
    parser.add_argument(
        "--pages-limit", type=int, default=0, help="每章最多下载多少页，0 表示不限制"
    )
    parser.add_argument(
        "--delay", type=float, default=0.4, help="每次请求之间的间隔秒数，默认 0.4"
    )
    parser.add_argument("--timeout", type=int, default=REQUEST_TIMEOUT, help="请求超时秒数")
    parser.add_argument("--overwrite", action="store_true", help="覆盖已存在的图片")
    parser.add_argument("--verbose", action="store_true", help="输出更多解析和下载细节")
    parser.add_argument(
        "--dump-html",
        nargs="?",
        const="listing_dump.html",
        default=None,
        help="保存章节列表页 HTML，便于排查选择器，可指定路径",
    )
    parser.add_argument(
        "--dump-chapter-html",
        nargs="?",
        const="chapter_dump.html",
        default=None,
        help="保存第一章的 HTML，便于排查图片选择器，可指定路径",
    )
    parser.add_argument("--dry-run", action="store_true", help="只解析，不写文件")
    parser.add_argument("--strict", action="store_true", help="任意图片/章节失败即退出")
    parser.add_argument("--comic-title", default=None, help="覆盖漫画标题")
    parser.add_argument("--cookie", default=None, help="Cookie 字符串，如 a=1; b=2")
    parser.add_argument(
        "--header",
        action="append",
        default=[],
        metavar="K: V",
        help="额外请求头，可重复，如 --header 'Referer: https://example.com'",
    )
    return parser.parse_args()


def load_config(path: str) -> Dict[str, Any]:
    with open(path, "r", encoding="utf-8") as fp:
        raw = json.load(fp)
    if not isinstance(raw, dict):
        raise ValueError("配置文件必须是 JSON 对象")
    config = dict(DEFAULT_CONFIG)
    config.update(raw)
    if not config.get("chapter_link_selector"):
        raise ValueError("配置缺少 chapter_link_selector")
    if not config.get("image_selector"):
        raise ValueError("配置缺少 image_selector")
    headers = dict(DEFAULT_HEADERS)
    headers.update(
        {key: value for key, value in (config.get("headers") or {}).items() if value}
    )
    config["headers"] = headers
    return config


def build_session(config: Dict[str, Any], cookie: Optional[str], extra_headers: List[str]) -> requests.Session:
    session = requests.Session()
    session.headers.update(config.get("headers") or DEFAULT_HEADERS)
    if cookie:
        session.headers["Cookie"] = cookie
    for item in extra_headers:
        if ":" in item:
            key, value = item.split(":", 1)
            session.headers[key.strip()] = value.strip()
    return session


def fetch(
    session: requests.Session,
    url: str,
    timeout: int,
    referer: Optional[str] = None,
    retries: int = REQUEST_RETRIES,
) -> requests.Response:
    headers = {"Referer": referer} if referer else None
    last_error: Optional[Exception] = None
    for attempt in range(1, retries + 1):
        try:
            resp = session.get(url, headers=headers, timeout=timeout)
            resp.raise_for_status()
            if not resp.content:
                raise ValueError("返回内容为空")
            return resp
        except Exception as exc:  # noqa: BLE001 - 统一重试
            last_error = exc
            if attempt < retries:
                time.sleep(1.2 * attempt)
    raise RuntimeError(f"请求失败 {url}: {last_error}")


def make_soup(content: bytes) -> BeautifulSoup:
    return BeautifulSoup(content, "html.parser")


def select_text(soup: BeautifulSoup, selector: Optional[str]) -> str:
    if not selector:
        return ""
    node = soup.select_one(selector)
    return node.get_text(" ", strip=True) if node else ""


def normalize_url(base: str, href: Optional[str]) -> str:
    if not href:
        return ""
    href = href.strip()
    if not href or href.startswith(("data:", "javascript:", "about:", "#")):
        return ""
    return urljoin(base, href)


def pick_from_srcset(value: str) -> str:
    best_url = ""
    best_score = -1.0
    for part in value.split(","):
        bits = part.strip().split()
        if not bits:
            continue
        url = bits[0]
        score = 1.0
        if len(bits) > 1:
            desc = bits[1].lower()
            try:
                if desc.endswith("w"):
                    score = float(desc[:-1])
                elif desc.endswith("x"):
                    score = float(desc[:-1]) * 1000
            except ValueError:
                pass
        if score > best_score:
            best_url, best_score = url, score
    return best_url


def node_image_url(node, config: Dict[str, Any]) -> str:
    """从一个节点上取出最可能的图片地址，优先懒加载属性。"""
    if node.name in ("img", "source"):
        for attr in config["image_attrs"]:
            value = node.get(attr)
            if value and not value.startswith("data:"):
                return value
        for attr in ("srcset", "data-srcset"):
            value = node.get(attr)
            if value:
                picked = pick_from_srcset(value)
                if picked:
                    return picked
        return ""
    if node.name == "a":
        return node.get("href") or ""
    for attr in config["image_attrs"]:
        value = node.get(attr)
        if value:
            return value
    return ""


def extract_image_urls(
    soup: BeautifulSoup, base_url: str, config: Dict[str, Any]
) -> List[str]:
    pattern = config.get("image_url_pattern")
    urls: List[str] = []
    seen: Set[str] = set()
    for node in soup.select(config["image_selector"]):
        raw = node_image_url(node, config)
        url = normalize_url(base_url, raw)
        if not url:
            continue
        if pattern and not re.search(pattern, url):
            continue
        if url in seen:
            continue
        seen.add(url)
        urls.append(url)
    return urls


def extract_cover_url(
    soup: BeautifulSoup, base_url: str, config: Dict[str, Any]
) -> str:
    selector = config.get("cover_selector")
    if selector:
        node = soup.select_one(selector)
        if node and node.name not in ("img", "source", "a"):
            node = node.select_one("img, source")
        if node:
            url = normalize_url(base_url, node_image_url(node, config))
            if url:
                return url
    meta = soup.select_one("meta[property='og:image']")
    if meta and meta.get("content"):
        return normalize_url(base_url, meta.get("content"))
    return ""


NAV_TEXTS = {
    "首页", "主页", "上一页", "下一页", "上一章", "下一章", "目录", "返回",
    "登录", "注册", "搜索", "排行", "书架", "评论", "更多", "展开", "收起",
    "home", "next", "prev", "previous", "back", "login", "search",
}


def node_selector(node) -> str:
    """为自动识别到的链接生成一个粗略的父级选择器，供配置参考。"""
    if node.name == "option":
        return "select option"
    parent = node.parent
    if parent is None:
        return ""
    classes = parent.get("class") or []
    if classes:
        return f"{parent.name}.{classes[0]} a"
    if parent.get("id"):
        return f"#{parent.get('id')} a"
    return f"{parent.name} a"


def auto_detect_chapter_links(
    soup: BeautifulSoup, base_url: str, verbose: bool = False
) -> Tuple[List[ChapterLink], str]:
    """chapter_link_selector 失配时，按链接文字和 URL 特征自动识别章节。"""
    candidates: List[Tuple[int, Any, ChapterLink]] = []

    for node in soup.find_all("a"):
        href = (
            node.get("href")
            or node.get("data-href")
            or node.get("data-url")
            or node.get("data-link")
            or ""
        )
        chapter_url = normalize_url(base_url, href)
        if not chapter_url or chapter_url.rstrip("/") == base_url.rstrip("/"):
            continue
        title = re.sub(r"\s+", " ", node.get_text(" ", strip=True)).strip()
        if not title:
            img = node.select_one("img")
            title = (img.get("alt") or "").strip() if img else ""
        if not title:
            continue

        is_chapter_text = any(pattern.search(title) for pattern in CHAPTER_PATTERNS)
        if not is_chapter_text and title.lower() in NAV_TEXTS:
            continue

        score = 0
        if is_chapter_text:
            score += 100
        if re.search(r"(chapter|chap|episode|/ch[/.]|/ep[/.])", chapter_url, re.I):
            score += 20
        if re.search(r"\d", chapter_url):
            score += 5
        if len(title) <= 40:
            score += 5
        parent_classes = " ".join(node.parent.get("class", [])) if node.parent else ""
        if re.search(r"(chapter|chap|episode|list|目录|章节)", parent_classes, re.I):
            score += 20
        if score >= 25:
            candidates.append((score, node, ChapterLink(title=title, url=chapter_url)))

    # 章节下拉框：<select><option value="...">第1话</option>
    for node in soup.select("select option[value]"):
        title = re.sub(r"\s+", " ", node.get_text(" ", strip=True)).strip()
        if not title or not any(p.search(title) for p in CHAPTER_PATTERNS):
            continue
        chapter_url = normalize_url(base_url, node.get("value") or "")
        if not chapter_url:
            continue
        candidates.append((100, node, ChapterLink(title=title, url=chapter_url)))

    # 文字里带“第X章/话”的优先，避免把翻页、导航链接混进来
    text_matched = [
        item
        for item in candidates
        if any(pattern.search(item[2].title) for pattern in CHAPTER_PATTERNS)
    ]
    chosen = text_matched or candidates

    links: List[ChapterLink] = []
    seen: Set[str] = set()
    for _, _, link in chosen:
        if link.url in seen:
            continue
        seen.add(link.url)
        links.append(link)

    suggested = ""
    if links:
        counter = Counter(
            selector for selector in (node_selector(item[1]) for item in chosen) if selector
        )
        if counter:
            suggested = counter.most_common(1)[0][0]

    if verbose and not links:
        anchors = soup.find_all("a")
        print(f"  自动识别失败：页面共 {len(anchors)} 个 <a>，样例：")
        for node in anchors[:15]:
            parent = node.parent
            print(
                f"    {node.get_text(' ', strip=True)[:40]!r} -> "
                f"{node.get('href')!r} parent={parent.get('class') if parent else None}"
            )
    return links, suggested


def collect_chapter_links(
    session: requests.Session,
    url: str,
    config: Dict[str, Any],
    timeout: int,
    delay: float,
    verbose: bool,
) -> List[ChapterLink]:
    links: List[ChapterLink] = []
    seen_urls: Set[str] = set()
    visited_pages: Set[str] = set()
    auto_used = False
    page_url = url
    max_pages = int(config.get("max_list_pages") or 1)

    for _ in range(max_pages):
        if not page_url or page_url in visited_pages:
            break
        visited_pages.add(page_url)
        resp = fetch(session, page_url, timeout)
        soup = make_soup(resp.content)
        base = resp.url or page_url
        added = 0
        for node in soup.select(config["chapter_link_selector"]):
            href = node.get(config.get("chapter_link_attr") or "href")
            chapter_url = normalize_url(base, href)
            if not chapter_url:
                continue
            title_attr = config.get("chapter_title_attr")
            if title_attr:
                title = (node.get(title_attr) or "").strip()
            else:
                title = node.get_text(" ", strip=True)
            if not title:
                img = node.select_one("img")
                if img:
                    title = (img.get("alt") or "").strip()
            title = re.sub(r"\s+", " ", title).strip()
            if chapter_url in seen_urls:
                continue
            seen_urls.add(chapter_url)
            links.append(ChapterLink(title=title, url=chapter_url))
            added += 1

        if added == 0:
            auto_links, suggested = auto_detect_chapter_links(soup, base, verbose)
            if auto_links:
                if not auto_used:
                    print(
                        "[提示] chapter_link_selector 未匹配到章节，"
                        f"已自动识别 {len(auto_links)} 个链接"
                    )
                    if suggested:
                        print(
                            "       建议配置: "
                            f"\"chapter_link_selector\": \"{suggested}\""
                        )
                auto_used = True
                for link in auto_links:
                    if link.url in seen_urls:
                        continue
                    seen_urls.add(link.url)
                    links.append(link)
                    added += 1
            elif verbose:
                print("  配置选择器与自动识别都没有找到章节链接")

        next_selector = config.get("list_next_selector")
        if not next_selector:
            break
        next_node = soup.select_one(next_selector)
        next_url = normalize_url(base, next_node.get("href") if next_node else "")
        if not next_url or next_url == page_url:
            break
        if verbose:
            print(f"  章节列表翻页 -> {next_url}")
        page_url = next_url
        time.sleep(delay)

    if config.get("reverse_chapters"):
        links.reverse()
    return links


AUTO_IMAGE_ATTRS = [
    "data-src",
    "data-original",
    "data-lazy-src",
    "data-original-src",
    "data-url",
    "src",
]

IMAGE_EXT_RE = re.compile(
    r"\.(?:jpe?g|png|webp|gif|avif|bmp)(?:[?#]|$)", re.IGNORECASE
)
BAD_IMAGE_URL_RE = re.compile(
    r"(logo|icon|avatar|banner|advert|ads?/|qrcode|qr-code|loading|spacer|blank|"
    r"placeholder|emoji|sprite|favicon)",
    re.IGNORECASE,
)


def score_image_url(url: str, node=None) -> int:
    score = 0
    if IMAGE_EXT_RE.search(url):
        score += 50
    if re.search(
        r"/(?:img|images?|uploads?|media|pic|picture|chapter|comic|view)/",
        url,
        re.IGNORECASE,
    ):
        score += 20
    if BAD_IMAGE_URL_RE.search(url):
        score -= 120
    if node is not None:
        parent = node.parent
        parent_classes = " ".join(parent.get("class", [])) if parent else ""
        if re.search(
            r"(header|footer|nav|menu|logo|share|recommend)",
            parent_classes,
            re.IGNORECASE,
        ):
            score -= 80
        if re.search(
            r"(content|chapter|comic|reader|image|pic|view|page)",
            parent_classes,
            re.IGNORECASE,
        ):
            score += 20
        node_classes = " ".join(node.get("class", []))
        if re.search(
            r"(comic|chapter|page|pic|image|reader)", node_classes, re.IGNORECASE
        ):
            score += 20
        for attr in ("width", "height"):
            value = node.get(attr)
            try:
                if value and int(str(value).replace("px", "")) <= 80:
                    score -= 60
            except ValueError:
                pass
        if any(node.get(attr) for attr in ("data-src", "data-original", "data-lazy-src")):
            score += 10
    return score


def image_node_selector(node) -> str:
    if node.name == "source":
        return "picture source"
    parent = node.parent
    if parent is None:
        return ""
    classes = parent.get("class") or []
    if classes:
        return f"{parent.name}.{classes[0]} img"
    if parent.get("id"):
        return f"#{parent.get('id')} img"
    return f"{parent.name} img"


def auto_detect_image_urls(
    soup: BeautifulSoup,
    base_url: str,
    raw_html: str,
    config: Dict[str, Any],
    verbose: bool = False,
) -> Tuple[List[str], str]:
    """image_selector 失配时，从 <img>/<source> 和 HTML/JS 文本里识别章节图片。"""
    alt_pattern_text = config.get("image_alt_pattern") or r"page\s*\d+|第\s*\d+\s*页"
    try:
        alt_pattern = re.compile(alt_pattern_text, re.IGNORECASE)
    except re.error:
        alt_pattern = re.compile(r"page\s*\d+", re.IGNORECASE)

    node_candidates: List[Tuple[int, Any, str, bool]] = []
    for node in soup.find_all(["img", "source"]):
        raw = node_image_url(node, {"image_attrs": AUTO_IMAGE_ATTRS})
        url = normalize_url(base_url, raw)
        if not url:
            continue
        alt = " ".join(
            value for value in (node.get("alt") or "", node.get("title") or "") if value
        )
        alt_matched = bool(alt and alt_pattern.search(alt))
        score = score_image_url(url, node)
        if alt_matched:
            score += 100
        if score >= 20:
            node_candidates.append((score, node, url, alt_matched))

    chosen: List[Tuple[int, Any, str, bool]] = []
    if node_candidates:
        alt_candidates = [item for item in node_candidates if item[3]]
        if alt_candidates:
            # alt 里带 page N 的基本就是正文页，优先只保留这一组
            chosen = alt_candidates
        else:
            # 同一目录下连续编号的图片通常就是章节页
            clusters: Dict[str, List[Tuple[int, Any, str, bool]]] = {}
            for item in node_candidates:
                url = item[2]
                directory, filename = url.rsplit("/", 1) if "/" in url else ("", url)
                if re.match(
                    r"^\d{1,6}\.(?:jpe?g|png|webp|gif|avif|bmp)(?:[?#].*)?$",
                    filename,
                    re.IGNORECASE,
                ):
                    clusters.setdefault(directory, []).append(item)
            largest = max(clusters.values(), key=len, default=[])
            chosen = largest if len(largest) >= 2 else node_candidates

    if not chosen:
        # 没有 <img>/<source> 可用时，才从 script/JSON 里扫图片地址
        text = raw_html.replace("\\/", "/").replace("\\u002F", "/").replace("\\u002f", "/")
        patterns = [
            r"""(?:https?:)?//[^"'\s<>\\]+?\.(?:jpe?g|png|webp|gif|avif|bmp)(?:\?[^"'\s<>\\]*)?""",
            r"""["']([^"'\s<>\\]+?\.(?:jpe?g|png|webp|gif|avif|bmp)(?:\?[^"'\s<>\\]*)?)["']""",
        ]
        for pattern in patterns:
            for match in re.finditer(pattern, text, re.IGNORECASE):
                raw = match.group(1) if match.lastindex else match.group(0)
                url = normalize_url(base_url, raw)
                if not url or BAD_IMAGE_URL_RE.search(url):
                    continue
                chosen.append((30, None, url, False))

    limit = int(config.get("max_auto_images") or 500)
    if len(chosen) > limit:
        print(
            f"[警告] 自动识别到 {len(chosen)} 张图片，超过上限 {limit}，"
            "疑似混入非章节图片，已放弃自动识别。"
        )
        print(
            "       请配置 image_selector（例如 img[alt*='page']）"
            "或 image_url_pattern 限制图片范围。"
        )
        return [], ""

    urls: List[str] = []
    seen: Set[str] = set()
    nodes: List[Any] = []
    for _, node, url, _ in chosen:
        if url in seen:
            continue
        seen.add(url)
        urls.append(url)
        if node is not None:
            nodes.append(node)

    suggested = ""
    if chosen and all(item[3] for item in chosen):
        suggested = "img[alt*='page']"
    elif nodes:
        counter = Counter(
            selector for selector in (image_node_selector(n) for n in nodes) if selector
        )
        if counter:
            suggested = counter.most_common(1)[0][0]

    if verbose and not urls:
        images = soup.find_all(["img", "source"])
        print(f"  自动识别图片失败：页面共 {len(images)} 个 <img>/<source>，样例：")
        for node in images[:15]:
            print(
                f"    <{node.name}> src={node.get('src')!r} "
                f"data-src={node.get('data-src')!r} alt={node.get('alt')!r} "
                f"class={node.get('class')} "
                f"parent={node.parent.get('class') if node.parent else None}"
            )
    return urls, suggested


def collect_chapter_images(
    session: requests.Session,
    chapter_url: str,
    config: Dict[str, Any],
    timeout: int,
    delay: float,
    verbose: bool,
) -> List[str]:
    urls: List[str] = []
    seen: Set[str] = set()
    visited_pages: Set[str] = set()
    auto_used = False
    page_url = chapter_url
    max_pages = int(config.get("max_chapter_pages") or 1)

    for _ in range(max_pages):
        if not page_url or page_url in visited_pages:
            break
        visited_pages.add(page_url)
        resp = fetch(session, page_url, timeout, referer=chapter_url)
        soup = make_soup(resp.content)
        base = resp.url or page_url
        page_images = extract_image_urls(soup, base, config)
        if not page_images:
            page_images, suggested = auto_detect_image_urls(
                soup, base, resp.text, config, verbose
            )
            if page_images:
                if not auto_used:
                    print(
                        "[提示] image_selector 未匹配到图片，"
                        f"已自动识别 {len(page_images)} 张"
                    )
                    if suggested:
                        print(
                            "       建议配置: "
                            f"\"image_selector\": \"{suggested}\""
                        )
                auto_used = True
        for image_url in page_images:
            if image_url not in seen:
                seen.add(image_url)
                urls.append(image_url)
        next_selector = config.get("chapter_next_selector")
        if not next_selector:
            break
        next_node = soup.select_one(next_selector)
        next_url = normalize_url(base, next_node.get("href") if next_node else "")
        if not next_url or next_url == page_url:
            break
        if verbose:
            print(f"  章节内翻页 -> {next_url}")
        page_url = next_url
        time.sleep(delay)
    return urls


def chinese_to_int(text: str) -> Optional[int]:
    """解析“三十”“一百零三”这类中文数字，失败返回 None。"""
    digits = {
        "零": 0, "〇": 0, "一": 1, "二": 2, "两": 2, "三": 3, "四": 4,
        "五": 5, "六": 6, "七": 7, "八": 8, "九": 9,
    }
    units = {"十": 10, "百": 100, "千": 1000}
    total = 0
    section = 0
    number = 0
    for char in text:
        if char in digits:
            number = digits[char]
        elif char in units:
            unit = units[char]
            section += (number or 1) * unit
            number = 0
        else:
            return None
    return total + section + number


def parse_chapter_title(raw: str, index: int) -> Tuple[int, str, Optional[str]]:
    """返回 (number, name, label)。label 为空时由 App 生成“第N章”。

    name 可能为空字符串，表示源站只有“第X章”这类标题，没有额外章节名。
    """
    text = re.sub(r"\s+", " ", raw or "").strip()
    if not text:
        return index, "", None
    for pattern in CHAPTER_PATTERNS:
        match = pattern.search(text)
        if not match:
            continue
        token = match.group(1)
        marker = match.group(0).strip()
        if token.isdigit():
            number = int(token)
        else:
            number = chinese_to_int(token) or index
        rest = (text[: match.start()] + text[match.end() :]).strip(
            " -_:：·.、,，|[]【】()（）"
        )
        name = re.sub(r"\s+", " ", rest).strip()
        # 只保留中文“第X章/话”作为 label；英文 Chapter 交给 App 生成“第N章”
        label = marker if re.search(r"[第章話话回集节節]", marker) and not re.search(
            r"[A-Za-z]", marker
        ) else None
        return number, name, label
    return index, text, None


def looks_like_image(data: bytes) -> bool:
    if len(data) < 12:
        return False
    if data.startswith(b"\xff\xd8\xff"):
        return True
    if data.startswith(b"\x89PNG\r\n\x1a\n"):
        return True
    if data.startswith(b"GIF87a") or data.startswith(b"GIF89a"):
        return True
    if data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return True
    if data.startswith(b"BM"):
        return True
    if data[4:12] in (b"ftypavif", b"ftypheic"):
        return True
    return False


def download_image(
    session: requests.Session,
    url: str,
    dest: Path,
    referer: str,
    timeout: int,
    overwrite: bool,
) -> str:
    if dest.exists() and dest.stat().st_size > 0 and not overwrite:
        return "skip"
    resp = fetch(session, url, timeout, referer=referer)
    data = resp.content
    if not looks_like_image(data):
        content_type = resp.headers.get("Content-Type", "")
        raise ValueError(f"返回内容不是图片（Content-Type: {content_type}）")
    dest.parent.mkdir(parents=True, exist_ok=True)
    temp = Path(str(dest) + ".part")
    temp.write_bytes(data)
    os.replace(temp, dest)
    return "ok"


def atomic_write_json(path: Path, data: Dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = Path(str(path) + ".tmp")
    temp.write_text(
        json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    os.replace(temp, path)


def write_root_index(out_root: Path, comic_entry: Dict[str, Any]) -> Path:
    """合并写入总索引，避免同一输出目录下多部漫画互相覆盖。"""
    index_uuid = uuid.uuid5(UUID_NAMESPACE, "comic-index")
    path = out_root / f"{index_uuid}.comicindex.private"
    data: Dict[str, Any] = {"version": 1, "comics": []}
    if path.exists():
        try:
            existing = json.loads(path.read_text(encoding="utf-8"))
            if isinstance(existing.get("comics"), list):
                data = existing
        except (json.JSONDecodeError, OSError):
            pass
    comics = [item for item in data["comics"] if item.get("dir") != comic_entry["dir"]]
    comics.append(comic_entry)
    data["comics"] = comics
    data["version"] = 1
    atomic_write_json(path, data)
    return path


def main() -> int:
    args = parse_args()
    config = load_config(args.config)
    session = build_session(config, args.cookie, args.header)
    out_root = Path(args.out).resolve()

    print(f"漫画页面: {args.url}")
    resp = fetch(session, args.url, args.timeout)
    soup = make_soup(resp.content)
    base_url = resp.url or args.url
    if args.dump_html:
        dump_path = Path(args.dump_html).resolve()
        dump_path.parent.mkdir(parents=True, exist_ok=True)
        dump_path.write_bytes(resp.content)
        print(f"已保存章节列表 HTML: {dump_path}")

    title = args.comic_title or select_text(soup, config.get("title_selector"))
    if not title and soup.title:
        title = soup.title.get_text(" ", strip=True)
    title = title or "未命名漫画"
    subtitle = select_text(soup, config.get("subtitle_selector"))
    print(f"漫画标题: {title}" + (f" / {subtitle}" if subtitle else ""))

    chapters = collect_chapter_links(
        session, args.url, config, args.timeout, args.delay, verbose=True
    )
    if not chapters:
        print("没有解析到章节。", file=sys.stderr)
        print("可能原因：", file=sys.stderr)
        print("  1) chapter_link_selector 与页面结构不匹配；", file=sys.stderr)
        print("  2) 章节列表由 JavaScript 动态渲染，requests 取不到；", file=sys.stderr)
        print("  3) 页面需要 Cookie 或登录。", file=sys.stderr)
        print(
            "排查方式：加 --verbose 查看候选链接，或加 --dump-html 保存页面 HTML。",
            file=sys.stderr,
        )
        return 1
    if args.limit > 0:
        chapters = chapters[: args.limit]
    strip_pattern = config.get("chapter_title_strip_pattern")
    if strip_pattern:
        for chapter in chapters:
            chapter.title = re.sub(strip_pattern, "", chapter.title).strip()
    print(f"章节数量: {len(chapters)}")

    comic_uuid = uuid.uuid5(UUID_NAMESPACE, args.url)
    comic_dir = out_root / str(comic_uuid)
    chapter_index_uuid = uuid.uuid5(UUID_NAMESPACE, args.url + "#chapters")
    chapter_index_path = comic_dir / f"{chapter_index_uuid}.chapterindex.private"

    if not args.dry_run:
        out_root.mkdir(parents=True, exist_ok=True)
        (out_root / ".nomedia").touch()
        comic_dir.mkdir(parents=True, exist_ok=True)

    chapter_entries: List[Dict[str, Any]] = []
    first_page_filename: Optional[str] = None
    first_page_path: Optional[Path] = None
    failures: List[str] = []
    total_pages = 0
    chapter_dumped = False
    image_hint_printed = False

    for index, chapter in enumerate(chapters, start=1):
        number, name, label = parse_chapter_title(chapter.title, index)
        display = (label or f"第{number}章") + (f" {name}" if name and name != label else "")
        print(f"[{index}/{len(chapters)}] {display}")

        if args.dump_chapter_html and not chapter_dumped:
            chapter_dumped = True
            try:
                dump_resp = fetch(session, chapter.url, args.timeout, referer=args.url)
                dump_path = Path(args.dump_chapter_html).resolve()
                dump_path.parent.mkdir(parents=True, exist_ok=True)
                dump_path.write_bytes(dump_resp.content)
                print(f"已保存第一章 HTML: {dump_path}")
            except Exception as exc:  # noqa: BLE001
                print(f"保存第一章 HTML 失败: {exc}", file=sys.stderr)

        try:
            image_urls = collect_chapter_images(
                session, chapter.url, config, args.timeout, args.delay, verbose=args.verbose
            )
        except Exception as exc:  # noqa: BLE001
            print(f"  章节页解析失败: {exc}", file=sys.stderr)
            failures.append(f"{display}: {exc}")
            if args.strict:
                return 1
            continue

        if args.pages_limit > 0:
            image_urls = image_urls[: args.pages_limit]
        if not image_urls:
            print("  没有解析到图片，跳过", file=sys.stderr)
            if not image_hint_printed:
                print(
                    "  排查：加 --verbose 查看 <img> 样例，或加 "
                    "--dump-chapter-html chapter_dump.html 保存章节页 HTML。",
                    file=sys.stderr,
                )
                image_hint_printed = True
            failures.append(f"{display}: 没有图片")
            if args.strict:
                return 1
            continue

        chapter_uuid = uuid.uuid5(UUID_NAMESPACE, chapter.url)
        chapter_dir = comic_dir / str(chapter_uuid)
        page_names: List[str] = []

        for page_index, image_url in enumerate(image_urls, start=1):
            filename = f"{uuid.uuid5(UUID_NAMESPACE, image_url)}.image.private"
            if args.dry_run:
                page_names.append(filename)
                continue
            try:
                download_image(
                    session,
                    image_url,
                    chapter_dir / filename,
                    referer=chapter.url,
                    timeout=args.timeout,
                    overwrite=args.overwrite,
                )
                page_names.append(filename)
                if first_page_path is None:
                    first_page_path = chapter_dir / filename
            except Exception as exc:  # noqa: BLE001
                print(f"  第{page_index}页下载失败: {exc}", file=sys.stderr)
                failures.append(f"{display} 第{page_index}页: {exc}")
                if args.strict:
                    return 1
            time.sleep(args.delay)
            if args.verbose or page_index % 10 == 0:
                print(f"  已处理 {page_index}/{len(image_urls)} 页")

        if not page_names:
            failures.append(f"{display}: 图片全部失败")
            continue

        total_pages += len(page_names)
        if first_page_filename is None:
            first_page_filename = page_names[0]

        entry: Dict[str, Any] = {
            "number": number,
            "name": name,
            "dir": str(chapter_uuid),
            "pages": page_names,
        }
        if label:
            entry["label"] = label
        chapter_entries.append(entry)

        if not args.dry_run:
            # 每完成一章就落盘，便于中断后续跑
            atomic_write_json(
                chapter_index_path, {"version": 1, "chapters": chapter_entries}
            )

    if not chapter_entries:
        print("没有成功解析到任何章节", file=sys.stderr)
        return 1

    cover_filename: Optional[str] = None
    cover_url = extract_cover_url(soup, base_url, config)
    if cover_url and not args.dry_run:
        cover_filename = f"{uuid.uuid5(UUID_NAMESPACE, cover_url)}.image.private"
        try:
            download_image(
                session,
                cover_url,
                comic_dir / cover_filename,
                referer=args.url,
                timeout=args.timeout,
                overwrite=args.overwrite,
            )
        except Exception as exc:  # noqa: BLE001
            print(f"封面上传失败，改用第一页: {exc}", file=sys.stderr)
            cover_filename = None
    if not cover_filename:
        if first_page_path is not None and not args.dry_run:
            # 总索引里的 cover 必须相对漫画目录，把第一页复制一份到漫画根下
            cover_filename = (
                f"{uuid.uuid5(UUID_NAMESPACE, 'cover:' + first_page_path.name)}"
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

    if args.dry_run:
        print(
            f"[dry-run] 共 {len(chapter_entries)} 章 / {total_pages} 页，"
            f"未写入 {out_root}"
        )
        return 0

    root_index_path = write_root_index(out_root, comic_entry)
    print(
        f"完成：{title}，{len(chapter_entries)} 章，{total_pages} 页，"
        f"失败 {len(failures)} 项"
    )
    print(f"漫画目录: {comic_dir}")
    print(f"总索引:   {root_index_path}")
    if failures:
        print("失败明细：")
        for item in failures:
            print(f"  - {item}")
        return 1 if args.strict else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
