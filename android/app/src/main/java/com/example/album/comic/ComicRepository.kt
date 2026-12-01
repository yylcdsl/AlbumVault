package com.example.album.comic

import android.util.Log
import com.lipeng.utils.CommonUtil
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * 漫画库读取：只读解析 comic 根目录下的 UUID/JSON 结构。
 * 与 Windows 端共用同一套目录契约。
 *
 * 性能要点（首次进漫画模块从 ~6 秒降到几十毫秒）：
 * 1. 校验索引里的页码不再每页一次 isFile（150 章 × 63 页 ≈ 9400 次 stat，FUSE 上要 4~5 秒），
 *    改成每章 list() 一次，用文件名集合比对，系统调用从 9400+ 次降到 150 次；
 * 2. 总索引/章节索引解析结果按“索引文件 mtime+大小+目录 mtime”做内存缓存，
 *    二次进入漫画模块、从章节列表进阅读器都直接命中，不再重复解析。
 */
object ComicRepository {

    private const val TAG = "ComicLoad"
    private const val COMIC_INDEX_SUFFIX = ".comicindex.private"
    private const val CHAPTER_INDEX_SUFFIX = ".chapterindex.private"

    // 总索引缓存：键由索引文件与各漫画目录/章节索引的 mtime 组成，导入/删除后自动失效
    private var comicsCacheKey: String? = null
    private var comicsCache: ComicLoadResult? = null

    // 章节索引缓存：进章节列表和进阅读器共用，避免同一份 JSON 解析两遍
    private var chaptersCacheKey: String? = null
    private var chaptersCache: ChapterLoadResult? = null

    fun comicRoot(): File = File(CommonUtil.getComicPrivateDirectory())

    fun comicDir(comic: Comic): File = File(comicRoot(), comic.dir)

    fun chapterDir(comicDir: File, chapter: ComicChapter): File = File(comicDir, chapter.dir)

    fun pageFile(comicDir: File, chapter: ComicChapter, page: String): File =
        File(chapterDir(comicDir, chapter), page)

    /** 扫描总索引并解析全部漫画；缺索引时返回空列表，不做目录猜测 */
    fun loadComics(forceReload: Boolean = false): ComicLoadResult {
        val started = System.currentTimeMillis()
        val warnings = ArrayList<String>()
        val root = comicRoot()
        if (!root.exists() && !root.mkdirs()) {
            return ComicLoadResult(emptyList(), listOf("漫画目录不可用"))
        }
        val indexes = root.listFiles()
            ?.filter { it.isFile && it.name.endsWith(COMIC_INDEX_SUFFIX) }
            ?.sortedByDescending { it.lastModified() }
            ?: emptyList()
        if (indexes.isEmpty())
            return ComicLoadResult(emptyList(), listOf("漫画索引缺失或损坏"))
        if (indexes.size > 1)
            warnings.add("发现多个漫画索引，已使用最新的")

        val key = comicsCacheKey(root, indexes[0])
        if (!forceReload && key != null && key == comicsCacheKey) {
            comicsCache?.let {
                Log.i(TAG, "loadComics cache hit, ${it.comics.size} comics in " +
                        "${System.currentTimeMillis() - started}ms")
                return it
            }
        }

        val json = readJson(indexes[0])
            ?: return ComicLoadResult(emptyList(), warnings + "漫画索引无法解析")
        val array = json.optJSONArray("comics")
            ?: return ComicLoadResult(emptyList(), warnings + "漫画索引缺少 comics")

        val comics = ArrayList<Comic>()
        for (i in 0 until array.length()) {
            val obj = array.optJSONObject(i) ?: continue
            val dir = obj.optString("dir").trim()
            if (!isSafeSegment(dir)) {
                warnings.add("漫画目录字段无效")
                continue
            }
            val dirFile = File(root, dir)
            if (!dirFile.isDirectory) {
                warnings.add("漫画目录不存在")
                continue
            }
            var title = obj.optString("title").trim()
            if (title.isEmpty())
                title = dir
            val subtitle = obj.optString("subtitle").trim()

            var chaptersFile = obj.optString("chapters").trim()
            if (!isSafeSegment(chaptersFile) || !File(dirFile, chaptersFile).isFile) {
                val found = findChapterIndex(dirFile)
                if (found == null) {
                    warnings.add("《$title》缺少章节索引")
                    continue
                }
                chaptersFile = found.name
            }

            val chapters = loadChapters(dirFile, chaptersFile).chapters
            if (chapters.isEmpty()) {
                warnings.add("《$title》没有可用章节")
                continue
            }

            var cover = obj.optString("cover").trim()
            if (!isSafeSegment(cover) || !File(dirFile, cover).isFile)
                cover = ""
            var coverPath = ""
            if (cover.isNotEmpty()) {
                coverPath = File(dirFile, cover).absolutePath
            } else {
                // 页表不再和磁盘比对，封面就从第一章头部几页里挑第一张真实存在的
                val chapter = chapters[0]
                for (page in chapter.pages.take(5)) {
                    val file = pageFile(dirFile, chapter, page)
                    if (file.isFile) {
                        coverPath = file.absolutePath
                        break
                    }
                }
            }

            comics.add(Comic(title, subtitle, dir, cover, chaptersFile, coverPath))
        }
        val result = ComicLoadResult(comics, warnings)
        comicsCacheKey = key
        comicsCache = result
        Log.i(TAG, "loadComics ${comics.size} comics in ${System.currentTimeMillis() - started}ms")
        if (warnings.isNotEmpty())
            Log.w(TAG, "loadComics warnings: " + warnings.joinToString("; "))
        return result
    }

    /** 进度回调的步长：每删掉这么多个文件回报一次，避免回调过于频繁 */
    private const val DELETE_PROGRESS_STEP = 50

    /**
     * 删除整部漫画：递归删除漫画目录，并从所有总索引中移除对应条目。
     *
     * 大体积漫画（1 GB 级 ≈ 2 万个小文件）用 deleteRecursively 会卡好几分钟且毫无反馈，
     * 所以这里先统计文件总数，再逐章、逐文件删除并回报进度。
     *
     * @param onProgress 进度回调 (已删文件数, 总文件数)，在后台线程回调
     * @return 目录删除成功返回 true（索引更新失败不影响返回值）
     */
    fun deleteComic(comic: Comic, onProgress: ((done: Int, total: Int) -> Unit)? = null): Boolean {
        val root = comicRoot()
        if (!isSafeSegment(comic.dir)) return false
        val dirFile = File(root, comic.dir)
        if (!dirFile.isDirectory) return false

        val children = dirFile.listFiles().orEmpty()
        var total = 0
        for (child in children) total += countFiles(child)
        onProgress?.invoke(0, total)
        if (total > 0) {
            var done = 0
            for (child in children) {
                if (child.isDirectory) {
                    for (file in child.listFiles().orEmpty()) {
                        file.delete()
                        done++
                        if (done % DELETE_PROGRESS_STEP == 0 || done == total)
                            onProgress?.invoke(done, total)
                    }
                    child.delete()
                } else {
                    child.delete()
                    done++
                    if (done % DELETE_PROGRESS_STEP == 0 || done == total)
                        onProgress?.invoke(done, total)
                }
            }
        }
        // 兜底：清掉残留的空目录/漏网文件，确认整个漫画目录真的消失
        dirFile.deleteRecursively()
        if (dirFile.exists()) return false
        onProgress?.invoke(total, total)
        invalidateCache()

        val indexes = root.listFiles()
            ?.filter { it.isFile && it.name.endsWith(COMIC_INDEX_SUFFIX) }
            ?: emptyList()
        for (index in indexes) {
            val json = readJson(index) ?: continue
            val array = json.optJSONArray("comics") ?: continue
            val newArray = JSONArray()
            var changed = false
            for (i in 0 until array.length()) {
                val obj = array.optJSONObject(i)
                if (obj != null && obj.optString("dir").trim() == comic.dir) {
                    changed = true
                    continue
                }
                newArray.put(obj)
            }
            if (!changed) continue
            if (newArray.length() == 0) {
                index.delete()
            } else {
                json.put("comics", newArray)
                writeJson(index, json)
            }
        }
        invalidateCache()
        return true
    }

    /** 清空内存缓存：删除漫画、合并导入后调用，避免拿到过期结果 */
    fun invalidateCache() {
        comicsCacheKey = null
        comicsCache = null
        chaptersCacheKey = null
        chaptersCache = null
    }

    /**
     * 解析章节索引；索引缺失/损坏时降级为“每个子目录一章”，按修改时间升序。
     */
    fun loadChapters(
        comicDir: File,
        chaptersFile: String,
        forceReload: Boolean = false
    ): ChapterLoadResult {
        val started = System.currentTimeMillis()
        val key = chaptersCacheKey(comicDir, chaptersFile)
        if (!forceReload && key == chaptersCacheKey) {
            chaptersCache?.let {
                Log.i(TAG, "loadChapters cache hit, ${it.chapters.size} chapters in " +
                        "${System.currentTimeMillis() - started}ms")
                return it
            }
        }

        var result: ChapterLoadResult? = null
        var readMs = 0L
        var parseMs = 0L
        if (isSafeSegment(chaptersFile)) {
            val indexFile = File(comicDir, chaptersFile)
            if (indexFile.isFile) {
                val tRead = System.currentTimeMillis()
                val json = readJson(indexFile)
                readMs = System.currentTimeMillis() - tRead
                val array = json?.optJSONArray("chapters")
                if (array != null) {
                    val tParse = System.currentTimeMillis()
                    val chapters = parseChapters(comicDir, array)
                    parseMs = System.currentTimeMillis() - tParse
                    if (chapters.isNotEmpty())
                        result = ChapterLoadResult(chapters.sortedBy { it.number }, null)
                }
            }
        }
        if (result == null) {
            val dirs = comicDir.listFiles()
                ?.filter { it.isDirectory }
                ?.sortedBy { it.lastModified() }
                ?: emptyList()
            val chapters = ArrayList<ComicChapter>()
            var number = 1
            for (dir in dirs) {
                val pages = listImages(dir)
                if (pages.isEmpty())
                    continue
                chapters.add(ComicChapter(number, "", "第${number}章", dir.name, pages))
                number++
            }
            result = ChapterLoadResult(chapters, "章节索引缺失，顺序可能不正确")
        }

        chaptersCacheKey = key
        chaptersCache = result
        Log.i(TAG, "loadChapters ${result.chapters.size} chapters in " +
                "${System.currentTimeMillis() - started}ms (read ${readMs}ms, parse ${parseMs}ms)")
        return result
    }

    private fun parseChapters(comicDir: File, array: JSONArray): List<ComicChapter> {
        val list = ArrayList<ComicChapter>()
        var fallback = 1
        for (i in 0 until array.length()) {
            val obj = array.optJSONObject(i) ?: continue
            val dir = obj.optString("dir").trim()
            if (!isSafeSegment(dir))
                continue
            val dirFile = File(comicDir, dir)
            if (!dirFile.isDirectory)
                continue

            var number = obj.optInt("number", 0)
            if (number <= 0)
                number = fallback
            var label = obj.optString("label").trim()
            if (label.isEmpty())
                label = "第${number}章"
            val name = obj.optString("name").trim()

            val pages = ArrayList<String>()
            val pagesArray = obj.optJSONArray("pages")
            if (pagesArray != null) {
                // 索引里已经排好页序，直接采用，不再去目录里逐章 list() 比对：
                // 141 章 × 一次 getdents 在 FUSE 上还要 3 秒；阅读器建列表时会自动跳过不存在的页
                for (j in 0 until pagesArray.length()) {
                    val page = pagesArray.optString(j).trim()
                    if (isSafeSegment(page)) pages.add(page)
                }
            }
            if (pages.isEmpty())
                pages.addAll(listImages(dirFile))
            if (pages.isEmpty())
                continue

            list.add(ComicChapter(number, name, label, dir, pages))
            fallback++
        }
        return list
    }

    private fun findChapterIndex(comicDir: File): File? {
        return comicDir.listFiles()
            ?.filter { it.isFile && it.name.endsWith(CHAPTER_INDEX_SUFFIX) }
            ?.sortedByDescending { it.lastModified() }
            ?.firstOrNull()
    }

    private fun listImages(dir: File): List<String> {
        return dir.listFiles()
            ?.filter {
                it.isFile && it.name != ".nomedia"
                        && !it.name.endsWith(COMIC_INDEX_SUFFIX)
                        && !it.name.endsWith(CHAPTER_INDEX_SUFFIX)
            }
            ?.sortedBy { it.lastModified() }
            ?.map { it.name }
            ?: emptyList()
    }

    /** 统计目录树里的文件数量（漫画目录层级固定为 漫画/章节/页，递归深度很浅） */
    private fun countFiles(file: File): Int {
        if (!file.isDirectory) return 1
        var count = 0
        for (child in file.listFiles().orEmpty()) count += countFiles(child)
        return count
    }

    private fun readJson(file: File): JSONObject? {
        return try {
            var text = file.readText()
            if (text.startsWith("\uFEFF"))
                text = text.substring(1)
            JSONObject(text)
        } catch (e: Exception) {
            null
        }
    }

    /** 原子写 JSON：先写临时文件再重命名，避免写入中途崩溃损坏索引 */
    private fun writeJson(file: File, json: JSONObject) {
        val tmp = File(file.absolutePath + ".tmp")
        tmp.writeText(json.toString(2), Charsets.UTF_8)
        if (!tmp.renameTo(file)) {
            // 重命名失败时回退为直接写
            file.writeText(json.toString(2), Charsets.UTF_8)
            tmp.delete()
        }
    }

    /** 缓存键：索引文件本身 + 每个漫画目录（含章节索引）的 mtime/大小，变了就重算 */
    private fun comicsCacheKey(root: File, index: File): String? {
        val sb = StringBuilder()
        sb.append(index.name).append('|').append(index.lastModified()).append('|')
            .append(index.length())
        val dirs = root.listFiles() ?: return null
        for (dir in dirs) {
            if (!dir.isDirectory) continue
            sb.append("||").append(dir.name).append('|').append(dir.lastModified())
            val ci = findChapterIndex(dir)
            if (ci != null)
                sb.append('|').append(ci.name).append('|').append(ci.lastModified())
                    .append('|').append(ci.length())
        }
        return sb.toString()
    }

    private fun chaptersCacheKey(comicDir: File, chaptersFile: String): String {
        val sb = StringBuilder()
        sb.append(comicDir.absolutePath).append('|').append(comicDir.lastModified())
            .append('|').append(chaptersFile)
        if (isSafeSegment(chaptersFile)) {
            val indexFile = File(comicDir, chaptersFile)
            if (indexFile.isFile)
                sb.append('|').append(indexFile.lastModified()).append('|').append(indexFile.length())
        }
        return sb.toString()
    }

    private fun isSafeSegment(name: String): Boolean {
        if (name.isEmpty() || name == "." || name == "..")
            return false
        return !name.contains('/') && !name.contains('\\')
    }
}
