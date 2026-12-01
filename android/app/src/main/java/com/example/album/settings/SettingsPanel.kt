package com.example.album.settings

import android.view.View
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.widget.AppCompatButton
import androidx.appcompat.widget.SwitchCompat
import com.bumptech.glide.Glide
import com.example.album.R
import com.example.album.activity.MainActivity
import com.example.album.comic.ComicHidden
import com.example.album.comic.ComicRepository
import com.example.album.widget.PinBoxEditText
import com.lipeng.utils.CommonUtil

/**
 * 右侧「设置」侧边栏：内容对齐 PC 端 SettingsSheet
 * （自动锁定 / 漫画显示开关 / 修改口令 / 存储 / 索引与维护 / 关于）。
 */
class SettingsPanel(
    private val activity: MainActivity,
    private val root: View
) {

    private val tvLockMinutes = root.findViewById<TextView>(R.id.tv_lock_minutes)
    private val tvPrivateRoot = root.findViewById<TextView>(R.id.tv_private_root)
    private val tvComicRoot = root.findViewById<TextView>(R.id.tv_comic_root)
    private val tvPwdTip = root.findViewById<TextView>(R.id.tv_pwd_tip)

    private val swComics = root.findViewById<SwitchCompat>(R.id.sw_settings_hidden_comics)
    private val swChapters = root.findViewById<SwitchCompat>(R.id.sw_settings_hidden_chapters)
    private val swPages = root.findViewById<SwitchCompat>(R.id.sw_settings_hidden_pages)
    private val swFingerprint = root.findViewById<SwitchCompat>(R.id.sw_settings_fingerprint)
    private val tvFingerprintHint = root.findViewById<TextView>(R.id.tv_fingerprint_hint)

    private val pinOld = root.findViewById<PinBoxEditText>(R.id.pin_old_pwd)
    private val pinNew = root.findViewById<PinBoxEditText>(R.id.pin_new_pwd)
    private val pinNew2 = root.findViewById<PinBoxEditText>(R.id.pin_new_pwd2)

    private var syncingSwitches = false

    init {
        root.findViewById<View>(R.id.btn_settings_close).setOnClickListener {
            activity.closeSettingsDrawer()
        }
        root.findViewById<View>(R.id.btn_lock_minus).setOnClickListener {
            AppPrefs.setLockMinutes(activity, AppPrefs.lockMinutes(activity) - 1)
            refreshLockText()
        }
        root.findViewById<View>(R.id.btn_lock_plus).setOnClickListener {
            AppPrefs.setLockMinutes(activity, AppPrefs.lockMinutes(activity) + 1)
            refreshLockText()
        }

        swComics.setOnCheckedChangeListener { _, checked -> onComicSwitch(checked, null, null) }
        swChapters.setOnCheckedChangeListener { _, checked -> onComicSwitch(null, checked, null) }
        swPages.setOnCheckedChangeListener { _, checked -> onComicSwitch(null, null, checked) }

        // 指纹开关：没有硬件/没录入时置灰并说明原因
        val fingerAvailable = android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.M &&
                FingerprintHelper(activity).isAvailable()
        if (fingerAvailable) {
            swFingerprint.setOnCheckedChangeListener { _, checked ->
                if (!syncingSwitches) AppPrefs.setFingerprintEnabled(activity, checked)
            }
        } else {
            swFingerprint.isEnabled = false
            tvFingerprintHint.setText(R.string.settings_fingerprint_unavailable)
        }

        root.findViewById<AppCompatButton>(R.id.btn_update_pwd).setOnClickListener { changePassword() }
        root.findViewById<AppCompatButton>(R.id.btn_reindex_comic).setOnClickListener { reindexComics() }
        root.findViewById<AppCompatButton>(R.id.btn_clean_cache).setOnClickListener { cleanCache() }
        root.findViewById<AppCompatButton>(R.id.btn_lock_album).setOnClickListener {
            activity.closeSettingsDrawer()
            activity.lockApp()
        }

        tvPrivateRoot.text = "根目录：" + CommonUtil.getPrivateDirectory() +
                "\n导入：" + CommonUtil.getImportDirectory() +
                "\n导出：" + CommonUtil.getExportDirectory() + "（图片/视频/文档/锻炼/漫画）"
        tvComicRoot.text = CommonUtil.getComicPrivateDirectory()
        refresh()
    }

    /** 每次打开侧边栏都重新读一遍设置，避免显示过期值 */
    fun refresh() {
        refreshLockText()
        syncingSwitches = true
        swComics.isChecked = ComicHidden.showHiddenComics(activity)
        swChapters.isChecked = ComicHidden.showHiddenChapters(activity)
        swPages.isChecked = ComicHidden.showHiddenPages(activity)
        if (swFingerprint.isEnabled) swFingerprint.isChecked = AppPrefs.fingerprintEnabled(activity)
        syncingSwitches = false

        pinOld.clear()
        pinNew.clear()
        pinNew2.clear()
        tvPwdTip.setText(R.string.settings_pwd_fmt_hint)
        tvPwdTip.setTextColor(activity.resources.getColor(R.color.dimGray))
    }

    private fun refreshLockText() {
        val minutes = AppPrefs.lockMinutes(activity)
        tvLockMinutes.text = if (minutes <= 0)
            activity.getString(R.string.settings_lock_off)
        else
            activity.getString(R.string.settings_lock_fmt, minutes)
    }

    private fun onComicSwitch(comics: Boolean?, chapters: Boolean?, pages: Boolean?) {
        if (syncingSwitches) return
        comics?.let { ComicHidden.setShowHiddenComics(activity, it) }
        chapters?.let { ComicHidden.setShowHiddenChapters(activity, it) }
        pages?.let { ComicHidden.setShowHiddenPages(activity, it) }
        // 立刻让漫画页按新开关重扫，避免要退出再进才生效
        ComicRepository.invalidateCache()
        activity.onComicSettingsChanged()
    }

    private fun changePassword() {
        val current = pinOld.digits
        val next = pinNew.digits
        val nextAgain = pinNew2.digits
        when {
            current.isEmpty() -> tip(R.string.settings_pwd_empty, true)
            current != AppPrefs.password(activity) -> {
                pinOld.clear()
                tip(R.string.settings_pwd_wrong, true)
            }
            next.length != 6 || next.any { !it.isDigit() } -> tip(R.string.settings_pwd_len, true)
            next != nextAgain -> tip(R.string.settings_pwd_mismatch, true)
            else -> {
                AppPrefs.setPassword(activity, next)
                pinOld.clear()
                pinNew.clear()
                pinNew2.clear()
                tip(R.string.settings_pwd_updated, false)
                Toast.makeText(activity, R.string.settings_pwd_updated, Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun tip(textRes: Int, error: Boolean) {
        tvPwdTip.setText(textRes)
        tvPwdTip.setTextColor(activity.resources.getColor(if (error) R.color.crimson else R.color.dimGray))
    }

    private fun reindexComics() {
        Toast.makeText(activity, R.string.settings_reindex, Toast.LENGTH_SHORT).show()
        Thread {
            ComicRepository.invalidateCache()
            val result = ComicRepository.loadComics(true)
            activity.runOnUiThread {
                if (activity.isFinishing) return@runOnUiThread
                Toast.makeText(
                    activity,
                    activity.getString(R.string.settings_reindex_done, result.comics.size),
                    Toast.LENGTH_SHORT
                ).show()
                activity.onComicSettingsChanged()
            }
        }.start()
    }

    private fun cleanCache() {
        Thread {
            try {
                Glide.get(activity).clearDiskCache()
            } catch (e: Exception) {
                android.util.Log.w("SettingsPanel", "clearDiskCache failed: ${e.message}")
            }
            activity.runOnUiThread {
                if (activity.isFinishing) return@runOnUiThread
                Glide.get(activity).clearMemory()
                Toast.makeText(activity, R.string.settings_cache_cleared, Toast.LENGTH_SHORT).show()
            }
        }.start()
    }
}
