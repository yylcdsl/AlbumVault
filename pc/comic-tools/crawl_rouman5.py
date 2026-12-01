#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""rouman5.com 专用入口：复用 comic_crawler.py，只替换“章节图片地址”的提取方式。

rouman5.com 是 Next.js(RSC) 站点，正文图片的真实地址不在 <img> 的 src 里
（DOM 里只有 /loading.jpg 占位图），只存在于页面内联脚本的 RSC 数据里：

    imagePaths:$R[25]=["https://v1.kelv47.xyz/m/....jpg", ...]

所以这里把 comic_crawler 的自动识别兜底函数换成一个直接读 RSC 数据的版本，
其余（章节解析、断点续跑、索引与目录格式、失败统计）全部沿用原脚本。

用法与原脚本一致：

    python tools/crawl_rouman5.py \
        --url "https://rouman5.com/books/xxxx" \
        --config tools/site.rouman5.json \
        --out ./comic-test/comic \
        --limit 1 --pages-limit 5

注意：该站点需要走本机代理（默认 127.0.0.1:7897），运行前请设置
    $env:HTTPS_PROXY = "http://127.0.0.1:7897"
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from typing import Any, List

sys.path.insert(0, str(Path(__file__).resolve().parent))

import comic_crawler as cc  # noqa: E402

IMAGE_PATHS_RE = re.compile(r"imagePaths:\$R\[\d+\]=\[(.*?)\]", re.S)
URL_RE = re.compile(
    r'"(https?://[^"]+?\.(?:jpe?g|png|webp|gif|avif|bmp)(?:\?[^"]*)?)"',
    re.IGNORECASE,
)


def extract_from_rsc(raw_html: str) -> List[str]:
    """按出现顺序取出 RSC 数据里的 imagePaths 数组。"""
    urls: List[str] = []
    seen = set()
    for block in IMAGE_PATHS_RE.findall(raw_html):
        for url in URL_RE.findall(block):
            if url not in seen:
                seen.add(url)
                urls.append(url)
    return urls


def patched_auto_detect_image_urls(
    soup, base_url: str, raw_html: str, config: dict, verbose: bool = False
):
    urls = extract_from_rsc(raw_html)
    if urls:
        if verbose:
            print(f"  RSC imagePaths 识别到 {len(urls)} 张")
        return urls, "rsc:imagePaths"
    # 没有 imagePaths（少数页面结构不同）时，退回原脚本的自动识别
    return _original_auto_detect(soup, base_url, raw_html, config, verbose)


_original_auto_detect = cc.auto_detect_image_urls
cc.auto_detect_image_urls = patched_auto_detect_image_urls

if __name__ == "__main__":
    sys.exit(cc.main())
