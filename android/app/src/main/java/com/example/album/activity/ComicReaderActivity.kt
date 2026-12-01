package com.example.album.activity

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.os.Bundle
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.View
import android.widget.TextView
import androidx.activity.OnBackPressedCallback
import androidx.appcompat.app.AppCompatActivity
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.example.album.R
import com.example.album.adapter.ComicPageAdapter
import com.example.album.comic.ComicChapter
import com.example.album.comic.ComicHidden
import com.example.album.comic.ComicRepository
import java.io.File
import kotlin.math.abs

/**
 * 漫画阅读器：竖向连续展示当前章图片，左右滑动或底部按钮切换章节。
 * 长按图片进入多选模式：点选切换选中，底部“取消/隐藏/取消隐藏”批量操作。
 */
class ComicReaderActivity : AppCompatActivity() {

    companion object {
        const val EXTRA_COMIC_DIR = "comic_dir"
        const val EXTRA_CHAPTER_INDEX = "chapter_index"
        const val EXTRA_CHAPTER_DIR = "chapter_dir"
        const val EXTRA_VISIBLE_DIRS = "visible_dirs"

        // 页面高宽比的安全范围：漫画页里有 720×4200 这种超长竖条（比例 5.8），
        // 上限必须放宽，否则会被按 3.0 截断，挤成半屏宽、两侧露出黑边
        private const val MIN_PAGE_RATIO = 0.1f
        private const val MAX_PAGE_RATIO = 16.0f
        private const val DEFAULT_PAGE_RATIO = 1.4f

        // 页面元信息缓存（比例 + 原图宽度 + 上下黑边比例）：同一章来回翻、或退出再进时不必重新探测
        private const val META_CACHE_LIMIT = 4000
        private val metaCache = HashMap<String, PageMeta>(META_CACHE_LIMIT)

        // 判断"这一行全是黑的"的阈值，以及每侧最多裁掉原图高度的比例
        private const val BLACK_LEVEL = 40
        private const val MAX_TRIM_PERCENT = 20
    }

    /**
     * 只解图片头 + 一张小样得到的页面信息：
     * @param ratio 可见区域高宽比（已扣掉上下黑边），布局用
     * @param pixelWidth 原图宽度，解码上限用
     * @param trimTop 顶部黑边占原图高度比例
     * @param trimBottom 底部黑边占原图高度比例
     */
    private data class PageMeta(
        val ratio: Float,
        val pixelWidth: Int,
        val trimTop: Float,
        val trimBottom: Float
    )

    private lateinit var titleView: TextView
    private lateinit var positionView: TextView
    private lateinit var prevView: TextView
    private lateinit var nextView: TextView
    private lateinit var emptyView: TextView
    private lateinit var recycler: RecyclerView
    private lateinit var adapter: ComicPageAdapter
    private lateinit var comicDir: File

    private lateinit var navBar: View
    private lateinit var selectBar: View
    private lateinit var selectCancelView: TextView
    private lateinit var selectedCountView: TextView
    private lateinit var selectHideView: TextView
    private lateinit var selectUnhideView: TextView

    private var chapters: List<ComicChapter> = emptyList()
    private var currentIndex = 0
    // 当前列表直接读适配器，避免两处各存一份导致选中态不同步
    private val currentItems: List<ComicPageAdapter.Item>
        get() = adapter.current
    private var selectMode = false
    private val selectedNames = HashSet<String>()
    private var gestureDetector: GestureDetector? = null
    // 章节构建的代次：异步构建回来时用它丢弃过期的结果（快速连翻章节时不串台）
    private var buildGeneration = 0

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_comic_reader)

        comicDir = File(intent.getStringExtra(EXTRA_COMIC_DIR) ?: "")
        if (!comicDir.isDirectory) {
            finish()
            return
        }

        titleView = findViewById(R.id.tv_reader_title)
        positionView = findViewById(R.id.tv_reader_position)
        prevView = findViewById(R.id.tv_reader_prev)
        nextView = findViewById(R.id.tv_reader_next)
        emptyView = findViewById(R.id.tv_reader_empty)
        recycler = findViewById(R.id.rv_reader_pages)
        navBar = findViewById(R.id.ll_reader_nav_bar)
        selectBar = findViewById(R.id.ll_reader_select_bar)
        selectCancelView = findViewById(R.id.tv_reader_select_cancel)
        selectedCountView = findViewById(R.id.tv_reader_selected_count)
        selectHideView = findViewById(R.id.tv_reader_select_hide)
        selectUnhideView = findViewById(R.id.tv_reader_select_unhide)

        adapter = ComicPageAdapter(
            onClick = { onPageClick(it) },
            onLongClick = { onPageLongClick(it) })
        recycler.layoutManager = LinearLayoutManager(this)
        // 每页高度由适配器按真实比例预先写死：关掉 itemAnimator、开启固定尺寸，
        // 少掉整章重新排版的动画开销；长条页单张位图就有 10MB+，缓存 2 屏足够
        recycler.itemAnimator = null
        recycler.setHasFixedSize(true)
        recycler.setItemViewCacheSize(2)
        recycler.adapter = adapter

        findViewById<View>(R.id.tv_reader_back).setOnClickListener { finish() }
        prevView.setOnClickListener { prevChapter() }
        nextView.setOnClickListener { nextChapter() }
        selectCancelView.setOnClickListener { exitSelectMode() }
        selectHideView.setOnClickListener { hideSelected(true) }
        selectUnhideView.setOnClickListener { hideSelected(false) }

        gestureDetector = GestureDetector(this, object : GestureDetector.SimpleOnGestureListener() {
            override fun onFling(
                e1: MotionEvent?,
                e2: MotionEvent?,
                velocityX: Float,
                velocityY: Float
            ): Boolean {
                // 多选模式下禁用左右 fling 切章，避免误触导致选择丢失
                if (selectMode) return false
                if (e1 == null || e2 == null) return false
                val dx = e2.x - e1.x
                val dy = e2.y - e1.y
                if (abs(dx) > abs(dy) * 1.5f && abs(dx) > 120f) {
                    if (dx < 0) nextChapter() else prevChapter()
                    return true
                }
                return false
            }
        })

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (selectMode) exitSelectMode() else finish()
            }
        })

        loadChapters()
    }

    override fun dispatchTouchEvent(ev: MotionEvent): Boolean {
        gestureDetector?.onTouchEvent(ev)
        return super.dispatchTouchEvent(ev)
    }

    private fun loadChapters() {
        val chapterIndex = intent.getStringExtra(EXTRA_CHAPTER_INDEX) ?: ""
        val visibleDirs = intent.getStringArrayListExtra(EXTRA_VISIBLE_DIRS)
        Thread {
            val result = ComicRepository.loadChapters(comicDir, chapterIndex)
            val list = if (visibleDirs == null) {
                result.chapters
            } else {
                result.chapters.filter { visibleDirs.contains(it.dir) }
            }
            runOnUiThread {
                if (isFinishing) return@runOnUiThread
                chapters = list
                val target = intent.getStringExtra(EXTRA_CHAPTER_DIR)
                val found = chapters.indexOfFirst { it.dir == target }
                currentIndex = if (found >= 0) found else 0
                showChapter()
            }
        }.start()
    }

    /** 后台线程执行：逐页 stat 文件、读出宽高比（只解图片头，不做整图解码） */
    private fun buildItems(
        chapter: ComicChapter,
        comicPath: String,
        showHidden: Boolean,
        selected: Set<String>
    ): List<ComicPageAdapter.Item> {
        val list = ArrayList<ComicPageAdapter.Item>(chapter.pages.size)
        for (page in chapter.pages) {
            val hidden = ComicHidden.isPageHidden(this, comicPath, chapter.dir, page)
            if (hidden && !showHidden) continue
            val file = ComicRepository.pageFile(comicDir, chapter, page)
            if (!file.isFile) continue
            val meta = pageMeta(file)
            list.add(
                ComicPageAdapter.Item(
                    file, page, hidden, selected.contains(page), meta.ratio,
                    meta.pixelWidth, meta.trimTop, meta.trimBottom
                )
            )
        }
        return list
    }

    /** 只读图片头拿高宽比与原图宽度；读不出来时按常见漫画比例兜底，避免高度为 0 把页面挤扁 */
    private fun pageMeta(file: File): PageMeta {
        // 路径+大小+修改时间一起做键，文件被替换后不会用错比例
        val key = file.absolutePath + "|" + file.length() + "|" + file.lastModified()
        metaCache[key]?.let { return it }
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        val meta = try {
            BitmapFactory.decodeFile(file.absolutePath, options)
            val width = options.outWidth
            val height = options.outHeight
            if (width > 0 && height > 0) {
                val bands = detectBlackBands(file, width, height)
                // 可见高度 = 原高 - 上下黑边；按它算比例，页面之间就不再叠出宽黑带
                val visibleRatio =
                    (height.toFloat() * (1f - bands.first - bands.second)) / width
                PageMeta(
                    visibleRatio.coerceIn(MIN_PAGE_RATIO, MAX_PAGE_RATIO),
                    width,
                    bands.first,
                    bands.second
                )
            } else {
                PageMeta(DEFAULT_PAGE_RATIO, 0, 0f, 0f)
            }
        } catch (e: Throwable) {
            PageMeta(DEFAULT_PAGE_RATIO, 0, 0f, 0f)
        }
        if (metaCache.size >= META_CACHE_LIMIT) metaCache.clear()
        metaCache[key] = meta
        return meta
    }

    /**
     * 探测页面上下自带的纯黑边（解码一张小样逐行判断，全黑行才算黑边）。
     * 返回 (顶边比例, 底边比例)；判断不出来或裁完只剩不到四分之一时返回 0。
     */
    private fun detectBlackBands(file: File, width: Int, height: Int): Pair<Float, Float> {
        if (width <= 0 || height <= 0) return 0f to 0f
        var sample = 1
        while (height / sample > 640) sample *= 2
        val options = BitmapFactory.Options().apply {
            inSampleSize = sample
            inPreferredConfig = Bitmap.Config.RGB_565
        }
        val bitmap = try {
            BitmapFactory.decodeFile(file.absolutePath, options)
        } catch (e: Throwable) {
            null
        } ?: return 0f to 0f
        try {
            val w = bitmap.width
            val h = bitmap.height
            if (w <= 0 || h <= 0) return 0f to 0f
            val row = IntArray(w)
            val step = maxOf(1, w / 64)
            fun rowIsBlack(y: Int): Boolean {
                bitmap.getPixels(row, 0, w, 0, y, w, 1)
                var x = 0
                while (x < w) {
                    val c = row[x]
                    if (Color.red(c) > BLACK_LEVEL || Color.green(c) > BLACK_LEVEL
                        || Color.blue(c) > BLACK_LEVEL
                    ) {
                        return false
                    }
                    x += step
                }
                return true
            }
            val limit = maxOf(1, h * MAX_TRIM_PERCENT / 100)
            var top = 0
            while (top < limit && rowIsBlack(top)) top++
            var bottom = 0
            while (bottom < limit && rowIsBlack(h - 1 - bottom)) bottom++
            if (top + bottom == 0 || h - top - bottom < h / 4) return 0f to 0f
            return top.toFloat() / h to bottom.toFloat() / h
        } catch (e: Throwable) {
            return 0f to 0f
        } finally {
            bitmap.recycle()
        }
    }

    /**
     * 渲染当前章。
     * @param anchorName 重建后要对准的页名（隐藏/取消隐藏某页时传它，保证不跳回章节开头）
     * @param anchorIndex 锚点页找不到时的兜底序号
     * @param anchorOffset 锚点页顶部相对列表顶部的偏移，原样恢复视觉位置
     */
    private fun showChapter(
        anchorName: String? = null,
        anchorIndex: Int = -1,
        anchorOffset: Int = 0
    ) {
        val chapter = chapters.getOrNull(currentIndex)
        if (chapter == null) {
            titleView.text = ""
            positionView.text = ""
            adapter.setItems(emptyList())
            emptyView.visibility = View.VISIBLE
            updateNav()
            updateSelectBar()
            return
        }

        titleView.text = chapter.displayTitle
        // 先收起“暂无页面”，等后台构建完再定
        emptyView.visibility = View.GONE
        updateNav()

        // 长章节逐页 stat + 读图片头，放在主线程会把打开章节卡住，
        // 这里整段丢到后台线程，回来再一次性交给适配器
        val generation = ++buildGeneration
        val comicPath = comicDir.absolutePath
        val showHidden = ComicHidden.showHiddenPages(this)
        val selected = HashSet(selectedNames)
        Thread {
            val items = buildItems(chapter, comicPath, showHidden, selected)
            runOnUiThread {
                if (generation != buildGeneration || isFinishing) return@runOnUiThread
                adapter.setItems(items)
                emptyView.visibility = if (items.isEmpty()) View.VISIBLE else View.GONE
                if (items.isNotEmpty()) {
                    // 有锚点就按锚点页恢复（隐藏某页后列表变了，序号会错位）；
                    // 没有锚点（切章、首次进入）一律回到顶部
                    val target = if (anchorName != null) {
                        val found = items.indexOfFirst { it.name == anchorName }
                        if (found >= 0) found else anchorIndex.coerceIn(0, items.size - 1)
                    } else {
                        0
                    }
                    val lm = recycler.layoutManager as? LinearLayoutManager
                    if (lm != null) {
                        lm.scrollToPositionWithOffset(target, anchorOffset)
                    } else {
                        recycler.scrollToPosition(target)
                    }
                }
                updateSelectBar()
            }
        }.start()
    }

    private fun updateNav() {
        val hasPrev = currentIndex > 0
        val hasNext = currentIndex < chapters.size - 1
        prevView.isEnabled = hasPrev
        nextView.isEnabled = hasNext
        prevView.alpha = if (hasPrev) 1f else 0.35f
        nextView.alpha = if (hasNext) 1f else 0.35f
        positionView.text = if (chapters.isEmpty()) "" else "${currentIndex + 1}/${chapters.size}"
    }

    private fun updateSelectBar() {
        navBar.visibility = if (selectMode) View.GONE else View.VISIBLE
        selectBar.visibility = if (selectMode) View.VISIBLE else View.GONE
        selectedCountView.text = getString(R.string.comic_selected_count, selectedNames.size)

        val hasVisibleToHide = currentItems.any { it.selected && !it.hidden }
        val hasHiddenToShow = currentItems.any { it.selected && it.hidden }
        selectHideView.isEnabled = hasVisibleToHide
        selectHideView.alpha = if (hasVisibleToHide) 1f else 0.4f
        selectUnhideView.isEnabled = hasHiddenToShow
        selectUnhideView.alpha = if (hasHiddenToShow) 1f else 0.4f
    }

    private fun onPageClick(item: ComicPageAdapter.Item) {
        if (!selectMode) return
        toggleSelection(item)
    }

    private fun onPageLongClick(item: ComicPageAdapter.Item) {
        if (!selectMode) selectMode = true
        toggleSelection(item)
    }

    private fun toggleSelection(item: ComicPageAdapter.Item) {
        val index = adapter.indexOf(item.name)
        if (index < 0) return
        val selected = !adapter.current[index].selected
        if (selected) selectedNames.add(item.name) else selectedNames.remove(item.name)
        // 只重绑这一页；以前是整章 notifyDataSetChanged，页多的时候每点一次都要重排全部
        adapter.setSelected(index, selected)
        updateSelectBar()
    }

    private fun exitSelectMode() {
        if (!selectMode) return
        selectMode = false
        val touched = ArrayList(selectedNames)
        selectedNames.clear()
        for (name in touched) {
            val index = adapter.indexOf(name)
            if (index >= 0) adapter.setSelected(index, false)
        }
        updateSelectBar()
    }

    private fun prevChapter() {
        exitSelectMode()
        if (currentIndex <= 0) return
        currentIndex--
        showChapter()
    }

    private fun nextChapter() {
        exitSelectMode()
        if (currentIndex >= chapters.size - 1) return
        currentIndex++
        showChapter()
    }

    private fun hideSelected(hidden: Boolean) {
        val chapter = chapters.getOrNull(currentIndex) ?: return
        if (selectedNames.isEmpty()) return

        // 隐藏会把这一页从列表里去掉，重建后序号会错位，所以记“当前停在哪一页 + 页内偏移”，
        // 重建完按同一页恢复；只记序号的话会跳回章节开头
        val lm = recycler.layoutManager as? LinearLayoutManager
        val firstPos = lm?.findFirstVisibleItemPosition() ?: RecyclerView.NO_POSITION
        val anchorName = if (firstPos != RecyclerView.NO_POSITION && firstPos < currentItems.size) {
            currentItems[firstPos].name
        } else {
            null
        }
        val anchorOffset = if (anchorName != null) {
            val view = lm?.findViewByPosition(firstPos)
            view?.top?.minus(recycler.paddingTop) ?: 0
        } else {
            0
        }

        for (name in ArrayList(selectedNames)) {
            ComicHidden.setPageHidden(
                this, comicDir.absolutePath, chapter.dir, name, hidden)
        }
        selectMode = false
        selectedNames.clear()
        showChapter(anchorName, firstPos, anchorOffset)
    }
}
