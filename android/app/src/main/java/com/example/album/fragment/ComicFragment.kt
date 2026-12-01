package com.example.album.fragment

import android.app.AlertDialog
import android.content.Intent
import android.os.Bundle
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.appcompat.widget.SwitchCompat
import androidx.fragment.app.Fragment
import androidx.navigation.fragment.findNavController
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.ItemTouchHelper
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.example.album.R
import com.example.album.activity.ComicReaderActivity
import com.example.album.activity.MainActivity
import com.example.album.adapter.ComicChapterAdapter
import com.example.album.adapter.ComicGridAdapter
import com.example.album.comic.Comic
import com.example.album.comic.ComicChapter
import com.example.album.comic.ComicHidden
import com.example.album.comic.ComicRepository
import com.example.album.settings.AppPrefs
import java.io.File

/**
 * 漫画模块：网格（0）与章节列表（1）两种模式，阅读器由 ComicReaderActivity 承载。
 */
class ComicFragment : Fragment() {

    private var mode = 0
    private var comicItems: List<ComicGridAdapter.Item> = emptyList()
    private var currentComic: Comic? = null
    private var chapterItems: List<ComicChapterAdapter.Item> = emptyList()
    private var previousBottomNavVisible = true
    // 漫画排序模式：网格里长按拖动，返回键退出
    private var dragMode = false

    private lateinit var recycler: RecyclerView
    private lateinit var emptyView: TextView
    private lateinit var progress: ProgressBar
    private lateinit var titleView: TextView
    private lateinit var subtitleView: TextView

    private lateinit var gridLayoutManager: GridLayoutManager
    private lateinit var chapterLayoutManager: LinearLayoutManager
    private lateinit var gridAdapter: ComicGridAdapter
    private lateinit var chapterAdapter: ComicChapterAdapter

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View? {
        return inflater.inflate(R.layout.fragment_comic, container, false)
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)

        val mainActivity = activity as? MainActivity
        if (mainActivity != null) {
            previousBottomNavVisible = mainActivity.isBottomNavigationVisible()
            mainActivity.setBottomNavigationVisibility(false)
        }

        recycler = view.findViewById(R.id.rv_comic_list)
        emptyView = view.findViewById(R.id.tv_comic_empty)
        progress = view.findViewById(R.id.pb_comic)
        titleView = view.findViewById(R.id.tv_comic_title)
        subtitleView = view.findViewById(R.id.tv_comic_subtitle)

        gridLayoutManager = GridLayoutManager(context, 3)
        chapterLayoutManager = LinearLayoutManager(context)

        gridAdapter = ComicGridAdapter(
            emptyList(),
            { openComic(it.comic) },
            { showComicMenu(it) })
        chapterAdapter = ComicChapterAdapter(emptyList(), { openChapter(it) }, { toggleChapter(it) })

        // 漫画网格拖拽排序（先长按菜单选“调整顺序”，之后长按即可拖动）
        val touchCallback = object : ItemTouchHelper.SimpleCallback(
                ItemTouchHelper.UP or ItemTouchHelper.DOWN or
                        ItemTouchHelper.LEFT or ItemTouchHelper.RIGHT, 0) {
            override fun onMove(recyclerView: RecyclerView, viewHolder: RecyclerView.ViewHolder,
                                target: RecyclerView.ViewHolder): Boolean {
                val from = viewHolder.adapterPosition
                val to = target.adapterPosition
                if (from == RecyclerView.NO_POSITION || to == RecyclerView.NO_POSITION) return false
                gridAdapter.moveItem(from, to)
                return true
            }

            override fun onSwiped(viewHolder: RecyclerView.ViewHolder, direction: Int) {}

            override fun isLongPressDragEnabled(): Boolean = dragMode && mode == 0

            override fun clearView(recyclerView: RecyclerView, viewHolder: RecyclerView.ViewHolder) {
                super.clearView(recyclerView, viewHolder)
                comicItems = gridAdapter.currentItems()
                AppPrefs.setPinOrder(requireContext(), PIN_KEY_COMIC, gridAdapter.currentDirs())
            }
        }
        ItemTouchHelper(touchCallback).attachToRecyclerView(recycler)

        view.findViewById<View>(R.id.tv_comic_back).setOnClickListener { handleBack() }
        view.findViewById<View>(R.id.tv_comic_refresh).setOnClickListener { refresh() }
        view.findViewById<View>(R.id.tv_comic_settings).setOnClickListener { showSettings() }

        requireActivity().onBackPressedDispatcher.addCallback(
            viewLifecycleOwner,
            object : OnBackPressedCallback(true) {
                override fun handleOnBackPressed() {
                    handleBack()
                }
            })

        showGrid()
        loadComics()
    }

    private fun handleBack() {
        if (dragMode) {
            dragMode = false
            gridAdapter.setDragEnabled(false)
            gridAdapter.notifyDataSetChanged()
            Toast.makeText(requireContext(), "已退出排序模式", Toast.LENGTH_SHORT).show()
            return
        }
        if (mode == 1) {
            showGrid()
        } else {
            findNavController().navigateUp()
        }
    }

    private fun refresh() {
        // 手动刷新要跳过缓存，真的重新扫一遍目录
        if (mode == 1) loadChapters(true) else loadComics(true)
    }

    /** 设置侧边栏里改了「显示隐藏漫画/章节/图片」，立即按新开关重扫当前层 */
    fun reloadAfterSettingsChange() {
        if (isAdded) refresh()
    }

    private fun showLoading(loading: Boolean) {
        progress.visibility = if (loading) View.VISIBLE else View.GONE
        if (loading) {
            recycler.visibility = View.GONE
            emptyView.visibility = View.GONE
        }
    }

    private fun loadComics(forceReload: Boolean = false) {
        showLoading(true)
        Thread {
            val result = ComicRepository.loadComics(forceReload)
            val items = buildComicItems(result.comics)
            activity?.runOnUiThread {
                if (!isAdded) return@runOnUiThread
                comicItems = items
                gridAdapter.setItems(items)
                showLoading(false)
                updateEmpty()
                if (result.warnings.isNotEmpty()) {
                    Toast.makeText(requireContext(), result.warnings.first(), Toast.LENGTH_SHORT)
                        .show()
                }
            }
        }.start()
    }

    /** 组装网格条目：整部漫画的隐藏状态存在 SharedPreferences 里，隐藏的默认不显示 */
    private fun buildComicItems(comics: List<Comic>): List<ComicGridAdapter.Item> {
        val ctx = context?.applicationContext ?: return comics.map { ComicGridAdapter.Item(it, false) }
        val showHidden = ComicHidden.showHiddenComics(ctx)
        val rootPath = ComicRepository.comicRoot().absolutePath
        val order = AppPrefs.pinOrder(ctx, PIN_KEY_COMIC)
        val pinned = HashMap<String, Int>()
        order.forEachIndexed { index, dir -> pinned[dir] = index }
        val baseIndex = HashMap<String, Int>()
        comics.forEachIndexed { index, comic -> baseIndex[comic.dir] = index }
        val sorted = if (pinned.isEmpty()) comics else comics.sortedBy {
            pinned[it.dir] ?: (pinned.size + (baseIndex[it.dir] ?: 0))
        }
        val items = sorted.map { comic ->
            ComicGridAdapter.Item(
                comic,
                ComicHidden.isComicHidden(ctx, File(rootPath, comic.dir).absolutePath))
        }
        return if (showHidden) items else items.filter { !it.hidden }
    }

    /** 长按整部漫画：移到最前、隐藏/取消隐藏，或删除 */
    private fun showComicMenu(item: ComicGridAdapter.Item) {
        val ctx = requireContext()
        val pinLabel = getString(R.string.comic_pin_comic)
        val sortLabel = getString(R.string.comic_sort_mode)
        val actions = if (item.hidden) {
            arrayOf(pinLabel, getString(R.string.comic_unhide_comic), getString(R.string.comic_delete_comic), sortLabel)
        } else {
            arrayOf(pinLabel, getString(R.string.comic_hide_comic), getString(R.string.comic_delete_comic), sortLabel)
        }
        AlertDialog.Builder(ctx)
            .setTitle(item.comic.title)
            .setItems(actions) { _, which ->
                when (which) {
                    0 -> {
                        AppPrefs.moveToFront(ctx, PIN_KEY_COMIC, item.comic.dir)
                        loadComics()
                        Toast.makeText(ctx, getString(R.string.pin_top_done, 1), Toast.LENGTH_SHORT).show()
                    }
                    1 -> toggleComicHidden(item)
                    2 -> confirmDeleteComic(item.comic)
                    else -> {
                        dragMode = true
                        gridAdapter.setDragEnabled(true)
                        Toast.makeText(ctx, getString(R.string.comic_sort_hint), Toast.LENGTH_LONG).show()
                    }
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun toggleComicHidden(item: ComicGridAdapter.Item) {
        val ctx = context?.applicationContext ?: return
        val comicPath = File(ComicRepository.comicRoot(), item.comic.dir).absolutePath
        ComicHidden.setComicHidden(ctx, comicPath, !item.hidden)
        // 隐藏状态只是视图层过滤，底层索引没变，这里复用缓存立刻重画
        loadComics()
    }

    private fun openComic(comic: Comic) {
        currentComic = comic
        mode = 1
        showHeader()
        loadChapters()
    }

    private fun confirmDeleteComic(comic: Comic) {
        AlertDialog.Builder(requireContext())
            .setTitle(R.string.comic_delete)
            .setMessage(getString(R.string.comic_delete_message, comic.title))
            .setPositiveButton(android.R.string.ok) { _, _ -> deleteComic(comic) }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    /**
     * 删除整部漫画。
     * 1 GB 级漫画有近 2 万个小文件，逐个 unlink 要几分钟，所以：
     * 先把卡片从网格里拿掉（立刻消失），再用一个不可取消的进度对话框显示已删文件数/百分比。
     */
    private fun deleteComic(comic: Comic) {
        val ctx = context ?: return
        val dialogView = LayoutInflater.from(ctx)
            .inflate(R.layout.dialog_comic_delete_progress, null)
        val bar = dialogView.findViewById<ProgressBar>(R.id.pb_delete_progress)
        val label = dialogView.findViewById<TextView>(R.id.tv_delete_progress)
        val dialog = AlertDialog.Builder(ctx)
            .setTitle(R.string.comic_delete)
            .setView(dialogView)
            .setCancelable(false)
            .create()
        dialog.show()
        label.text = getString(R.string.comic_delete_deleting, comic.title)

        // 先从网格里移除，不用等文件删完
        val remaining = comicItems.filter { it.comic.dir != comic.dir }
        comicItems = remaining
        gridAdapter.setItems(remaining)
        updateEmpty()

        Thread {
            val comicDirPath = File(ComicRepository.comicRoot(), comic.dir).absolutePath
            val ok = ComicRepository.deleteComic(comic) { done, total ->
                if (total <= 0) return@deleteComic
                val percent = (done * 100L / total).toInt()
                activity?.runOnUiThread {
                    if (!isAdded) return@runOnUiThread
                    bar.progress = percent
                    label.text = getString(R.string.comic_delete_progress, done, total, percent)
                }
            }
            if (ok) {
                ComicHidden.clearComicHidden(ctx, comicDirPath)
            }
            activity?.runOnUiThread {
                if (!isAdded) return@runOnUiThread
                dialog.dismiss()
                if (currentComic?.dir == comic.dir) {
                    currentComic = null
                    showGrid()
                }
                loadComics(true)
                Toast.makeText(
                    requireContext(),
                    if (ok) R.string.comic_delete_success else R.string.comic_delete_failed,
                    Toast.LENGTH_SHORT
                ).show()
            }
        }.start()
    }

    private fun loadChapters(forceReload: Boolean = false) {
        val comic = currentComic
        if (comic == null) {
            showGrid()
            return
        }
        val comicDir = File(ComicRepository.comicRoot(), comic.dir)
        showLoading(true)
        Thread {
            val result = ComicRepository.loadChapters(comicDir, comic.chaptersFile, forceReload)
            activity?.runOnUiThread {
                if (!isAdded || currentComic?.dir != comic.dir) return@runOnUiThread
                chapterItems = buildChapterItems(comicDir, result.chapters)
                chapterAdapter.setItems(chapterItems)
                showLoading(false)
                showChapterList()
                updateEmpty()
                if (result.warning != null) {
                    Toast.makeText(requireContext(), result.warning, Toast.LENGTH_SHORT).show()
                }
            }
        }.start()
    }

    private fun buildChapterItems(
        comicDir: File,
        chapters: List<ComicChapter>
    ): List<ComicChapterAdapter.Item> {
        val showHidden = ComicHidden.showHiddenChapters(requireContext())
        val result = ArrayList<ComicChapterAdapter.Item>()
        for (chapter in chapters) {
            val hidden = ComicHidden.isChapterHidden(
                requireContext(), comicDir.absolutePath, chapter.dir)
            if (hidden && !showHidden) continue
            result.add(ComicChapterAdapter.Item(chapter, hidden))
        }
        return result
    }

    private fun openChapter(item: ComicChapterAdapter.Item) {
        val comic = currentComic ?: return
        val intent = Intent(requireContext(), ComicReaderActivity::class.java)
        intent.putExtra(
            ComicReaderActivity.EXTRA_COMIC_DIR,
            File(ComicRepository.comicRoot(), comic.dir).absolutePath)
        intent.putExtra(ComicReaderActivity.EXTRA_CHAPTER_INDEX, comic.chaptersFile)
        intent.putExtra(ComicReaderActivity.EXTRA_CHAPTER_DIR, item.chapter.dir)
        intent.putStringArrayListExtra(
            ComicReaderActivity.EXTRA_VISIBLE_DIRS,
            ArrayList(chapterItems.map { it.chapter.dir }))
        startActivity(intent)
    }

    private fun toggleChapter(item: ComicChapterAdapter.Item) {
        val comic = currentComic ?: return
        val comicDir = File(ComicRepository.comicRoot(), comic.dir).absolutePath
        val nowHidden = !item.hidden
        AlertDialog.Builder(requireContext())
            .setTitle(
                if (nowHidden) R.string.comic_hide_chapter else R.string.comic_unhide_chapter)
            .setPositiveButton(android.R.string.ok) { _, _ ->
                ComicHidden.setChapterHidden(
                    requireContext(), comicDir, item.chapter.dir, nowHidden)
                loadChapters()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun showGrid() {
        mode = 0
        currentComic = null
        chapterItems = emptyList()
        recycler.layoutManager = gridLayoutManager
        recycler.adapter = gridAdapter
        val padding = (resources.displayMetrics.density * 4).toInt()
        recycler.setPadding(padding, padding, padding, padding)
        showHeader()
        updateEmpty()
    }

    private fun showChapterList() {
        recycler.layoutManager = chapterLayoutManager
        recycler.adapter = chapterAdapter
        recycler.setPadding(0, 0, 0, 0)
        showHeader()
    }

    private fun showHeader() {
        if (mode == 0) {
            titleView.text = getString(R.string.comic)
            subtitleView.visibility = View.GONE
        } else {
            val comic = currentComic
            titleView.text = comic?.title ?: getString(R.string.comic)
            val subtitle = comic?.subtitle ?: ""
            subtitleView.text = subtitle
            subtitleView.visibility = if (subtitle.isEmpty()) View.GONE else View.VISIBLE
        }
    }

    private fun updateEmpty() {
        val empty = if (mode == 0) comicItems.isEmpty() else chapterItems.isEmpty()
        recycler.visibility = if (empty) View.GONE else View.VISIBLE
        emptyView.visibility = if (empty) View.VISIBLE else View.GONE
        if (empty) {
            emptyView.text = if (mode == 0)
                getString(R.string.comic_empty) + "\n" + getString(R.string.comic_empty_hint)
            else
                getString(R.string.comic_no_chapters)
        }
    }

    private fun showSettings() {
        val ctx = context ?: return
        val content = layoutInflater.inflate(R.layout.dialog_comic_settings, null)
        val swComics = content.findViewById<SwitchCompat>(R.id.sw_comic_hidden_comics)
        val swChapters = content.findViewById<SwitchCompat>(R.id.sw_comic_hidden_chapters)
        val swPages = content.findViewById<SwitchCompat>(R.id.sw_comic_hidden_pages)
        swComics.isChecked = ComicHidden.showHiddenComics(ctx)
        swChapters.isChecked = ComicHidden.showHiddenChapters(ctx)
        swPages.isChecked = ComicHidden.showHiddenPages(ctx)
        AlertDialog.Builder(ctx)
            .setTitle(R.string.comic_settings)
            .setView(content)
            .setPositiveButton(android.R.string.ok) { _, _ ->
                ComicHidden.setShowHiddenComics(ctx, swComics.isChecked)
                ComicHidden.setShowHiddenChapters(ctx, swChapters.isChecked)
                ComicHidden.setShowHiddenPages(ctx, swPages.isChecked)
                refresh()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    override fun onDestroyView() {
        val mainActivity = activity as? MainActivity
        if (mainActivity != null && previousBottomNavVisible) {
            mainActivity.setBottomNavigationVisibility(true)
        }
        super.onDestroyView()
    }

    companion object {
        // 漫画模块的置顶顺序键（存的是漫画目录 UUID）
        private const val PIN_KEY_COMIC = "comic"
    }
}
