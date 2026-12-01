package com.example.album.comic

/** 漫画条目，对应总索引 comics 数组中的一项 */
data class Comic(
    val title: String,
    val subtitle: String,
    val dir: String,
    val cover: String,
    val chaptersFile: String,
    /** 封面绝对路径，找不到时为空 */
    val coverPath: String
)

/** 章节条目，对应章节索引 chapters 数组中的一项 */
data class ComicChapter(
    val number: Int,
    val name: String,
    val label: String,
    val dir: String,
    val pages: List<String>
) {
    /** 阅读器标题：章号 + 章节名，章节名为空时不带尾随空格 */
    val displayTitle: String
        get() = if (name.isEmpty()) label else "$label $name"
}

data class ComicLoadResult(
    val comics: List<Comic>,
    val warnings: List<String>
)

data class ChapterLoadResult(
    val chapters: List<ComicChapter>,
    /** 非空表示走了降级扫描，顺序可能不准确 */
    val warning: String?
)
