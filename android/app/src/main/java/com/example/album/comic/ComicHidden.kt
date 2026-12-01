package com.example.album.comic

import android.content.Context
import android.content.SharedPreferences

/** 漫画隐藏状态与显示开关，键格式与 Windows 端一致：漫画目录|章节目录[|图片名] */
object ComicHidden {

    private const val PREFS = "comic_state"
    private const val KEY_HIDDEN = "hidden"
    private const val KEY_SHOW_COMICS = "show_hidden_comics"
    private const val KEY_SHOW_CHAPTERS = "show_hidden_chapters"
    private const val KEY_SHOW_PAGES = "show_hidden_pages"

    private fun prefs(context: Context): SharedPreferences =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun showHiddenComics(context: Context): Boolean =
        prefs(context).getBoolean(KEY_SHOW_COMICS, false)

    fun setShowHiddenComics(context: Context, value: Boolean) {
        prefs(context).edit().putBoolean(KEY_SHOW_COMICS, value).apply()
    }

    /** 整部漫画的隐藏键：comicDir 后面带一个分隔符，没有章节段，和章节/图片键共用一个集合 */
    private fun comicKey(comicDir: String): String = "$comicDir|"

    fun isComicHidden(context: Context, comicDir: String): Boolean =
        hiddenSet(context).contains(comicKey(comicDir))

    fun setComicHidden(context: Context, comicDir: String, hidden: Boolean) {
        updateKey(context, comicKey(comicDir), hidden)
    }

    fun showHiddenChapters(context: Context): Boolean =
        prefs(context).getBoolean(KEY_SHOW_CHAPTERS, false)

    fun setShowHiddenChapters(context: Context, value: Boolean) {
        prefs(context).edit().putBoolean(KEY_SHOW_CHAPTERS, value).apply()
    }

    fun showHiddenPages(context: Context): Boolean =
        prefs(context).getBoolean(KEY_SHOW_PAGES, false)

    fun setShowHiddenPages(context: Context, value: Boolean) {
        prefs(context).edit().putBoolean(KEY_SHOW_PAGES, value).apply()
    }

    fun isChapterHidden(context: Context, comicDir: String, chapterDir: String): Boolean =
        hiddenSet(context).contains(chapterKey(comicDir, chapterDir))

    fun setChapterHidden(context: Context, comicDir: String, chapterDir: String, hidden: Boolean) {
        updateKey(context, chapterKey(comicDir, chapterDir), hidden)
    }

    fun isPageHidden(context: Context, comicDir: String, chapterDir: String, page: String): Boolean =
        hiddenSet(context).contains(pageKey(comicDir, chapterDir, page))

    fun setPageHidden(
        context: Context,
        comicDir: String,
        chapterDir: String,
        page: String,
        hidden: Boolean
    ) {
        updateKey(context, pageKey(comicDir, chapterDir, page), hidden)
    }

    /** 删除整部漫画时，清理该漫画目录下所有章节/图片的隐藏状态 */
    fun clearComicHidden(context: Context, comicDir: String) {
        val prefix = "$comicDir|"
        val set = HashSet(hiddenSet(context))
        val iterator = set.iterator()
        while (iterator.hasNext()) {
            if (iterator.next().startsWith(prefix)) iterator.remove()
        }
        prefs(context).edit().putStringSet(KEY_HIDDEN, set).apply()
    }

    fun chapterKey(comicDir: String, chapterDir: String): String = "$comicDir|$chapterDir"

    fun pageKey(comicDir: String, chapterDir: String, page: String): String =
        "$comicDir|$chapterDir|$page"

    private fun hiddenSet(context: Context): Set<String> =
        prefs(context).getStringSet(KEY_HIDDEN, emptySet()) ?: emptySet()

    private fun updateKey(context: Context, key: String, hidden: Boolean) {
        val set = HashSet(hiddenSet(context))
        if (hidden) set.add(key) else set.remove(key)
        prefs(context).edit().putStringSet(KEY_HIDDEN, set).apply()
    }
}
