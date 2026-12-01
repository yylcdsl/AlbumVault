package com.example.album.activity

import android.app.AlertDialog
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.widget.Toast
import androidx.annotation.RequiresApi
import androidx.appcompat.app.AppCompatActivity
import androidx.drawerlayout.widget.DrawerLayout
import androidx.lifecycle.Observer
import androidx.navigation.findNavController
import androidx.navigation.fragment.NavHostFragment
import com.bumptech.glide.Glide
import com.example.album.R
import com.example.album.dialog.LoadingDialog
import com.example.album.fragment.ComicFragment
import com.example.album.settings.AppPrefs
import com.example.album.settings.SettingsPanel
import com.example.viewmodel.MainViewModel
import com.google.android.material.bottomnavigation.BottomNavigationView
import com.google.android.material.navigation.NavigationView
import kotlinx.android.synthetic.main.activity_main.*
import kotlinx.android.synthetic.main.dialog_view.*

class MainActivity : AppCompatActivity() {

    lateinit var dialog : LoadingDialog

    private lateinit var settingsPanel: SettingsPanel

    // 自动锁定：记录最后一次点屏幕的时间，长时间无操作就退回验证页
    private val lockHandler = Handler(Looper.getMainLooper())
    private var lastActiveAt = 0L
    private val lockCheck = object : Runnable {
        override fun run() {
            val minutes = AppPrefs.lockMinutes(this@MainActivity)
            if (minutes > 0 &&
                SystemClock.elapsedRealtime() - lastActiveAt >= minutes * 60_000L
            ) {
                lockApp()
                return
            }
            lockHandler.postDelayed(this, 15_000L)
        }
    }

    @RequiresApi(Build.VERSION_CODES.M)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        settingsPanel = SettingsPanel(this, findViewById(R.id.settings_drawer))

        savedInstanceState?.let{arg->
            MainViewModel.getInstance().pageFlag.value = arg.getInt("flag")
        }

        MainViewModel.getInstance().result.observe(this, Observer {
            if (it.isNotEmpty()) {
                Toast.makeText(applicationContext, it, Toast.LENGTH_LONG).show()
            }
        })

        MainViewModel.getInstance().pageFlag.observe(this, Observer {
            MainViewModel.getInstance().reloadPageInfo()
            // 锻炼页不在底部导航里，切过去时把底部三项的高亮清掉
            if (it == MainViewModel.getInstance().workoutFlag)
                clearBottomNavSelection()
        })

        val bottomNav = findViewById<BottomNavigationView>(R.id.bottom_nav_view)
        bottomNav.setOnNavigationItemSelectedListener{item->
            when (item.itemId) {
                R.id.bottom_nav_image, R.id.bottom_nav_video, R.id.bottom_nav_text -> {
                    val flag = when (item.itemId) {
                        R.id.bottom_nav_image -> MainViewModel.getInstance().imageFlag
                        R.id.bottom_nav_video -> MainViewModel.getInstance().videoFlag
                        else -> MainViewModel.getInstance().textFlag
                    }
                    MainViewModel.getInstance().pageFlag.value = flag
                    return@setOnNavigationItemSelectedListener true
                }

            }
            false
        }

        val leftNav = findViewById<NavigationView>(R.id.left_nav_view)
        leftNav.setNavigationItemSelectedListener { item->
            when (item.itemId) {
                R.id.recycleFragment -> {
                    findNavController(R.id.nav_main_fragment).navigate(
                        R.id.recycleFragment
                    )
                    findViewById<DrawerLayout>(R.id.draw_layout).closeDrawer(Gravity.LEFT)
                    return@setNavigationItemSelectedListener true
                }
                R.id.comicFragment -> {
                    val nav = findNavController(R.id.nav_main_fragment)
                    if (nav.currentDestination?.id != R.id.comicFragment) {
                        nav.navigate(R.id.comicFragment)
                    }
                    findViewById<DrawerLayout>(R.id.draw_layout).closeDrawer(Gravity.LEFT)
                    return@setNavigationItemSelectedListener true
                }
                // 锻炼：和视频完全一致的列表/播放，只是文件存在 PrivateAlbum/workout
                R.id.workoutEntry -> {
                    val vm = MainViewModel.getInstance()
                    // 先把上一个页签的多选状态清掉，避免把别的页的文件带过来
                    vm.resetSelectFile()
                    if (vm.pageModel.value == 1) vm.switchModel()
                    vm.pageFlag.value = vm.workoutFlag
                    val nav = findNavController(R.id.nav_main_fragment)
                    if (nav.currentDestination?.id != R.id.mainFragment) {
                        // 从漫画/回收站出来时回到主列表；栈里没有就新建一个
                        if (!nav.popBackStack(R.id.mainFragment, false))
                            nav.navigate(R.id.mainFragment)
                    }
                    findViewById<DrawerLayout>(R.id.draw_layout).closeDrawer(Gravity.LEFT)
                    return@setNavigationItemSelectedListener true
                }
                // 设置：收起左抽屉，从右侧滑出设置侧边栏
                R.id.settingsEntry -> {
                    findViewById<DrawerLayout>(R.id.draw_layout).closeDrawer(Gravity.LEFT)
                    settingsPanel.refresh()
                    findViewById<DrawerLayout>(R.id.draw_layout).openDrawer(Gravity.RIGHT)
                    return@setNavigationItemSelectedListener true
                }
            }
            false
        }


        dialog = LoadingDialog(this)
    }

    /**
     * 启动自定义的对话框
     * @param view
     */
    fun showLoadDialog() {
        dialog.show()
    }

    fun hideLoadDialog() {
        dialog.hide()
    }

    override fun onBackPressed() {
        // 设置侧边栏开着时，返回键先收侧栏
        if (findViewById<DrawerLayout>(R.id.draw_layout).isDrawerOpen(Gravity.RIGHT)) {
            closeSettingsDrawer()
            return
        }
        MainViewModel.getInstance().resetSelectFile()
        if(MainViewModel.getInstance().pageModel.value == 1) {
            MainViewModel.getInstance().switchModel()
            return
        }
        super.onBackPressed()
    }

    fun setBottomNavigationVisibility(value: Boolean) {
        if(value)
            bottom_nav_view.visibility = View.VISIBLE
        else
            bottom_nav_view.visibility = View.GONE
    }

    /** 锻炼页没有对应的底部导航项，进入时把三项高亮都取消 */
    private fun clearBottomNavSelection() {
        val menu = findViewById<BottomNavigationView>(R.id.bottom_nav_view).menu
        for (i in 0 until menu.size())
            menu.getItem(i).isChecked = false
    }

    fun isBottomNavigationVisible(): Boolean {
        return bottom_nav_view.visibility == View.VISIBLE
    }

    // ---------------- 设置侧边栏 / 自动锁定 ----------------

    fun closeSettingsDrawer() {
        findViewById<DrawerLayout>(R.id.draw_layout).closeDrawer(Gravity.RIGHT)
    }

    /** 锁定：退回验证页，等于重新进一次口令 */
    fun lockApp() {
        if (isFinishing) return
        lockHandler.removeCallbacks(lockCheck)
        startActivity(Intent(this, SplashActivity::class.java))
        finish()
    }

    /** 漫画显示开关变了，正在看漫画页时立刻按新设置重扫 */
    fun onComicSettingsChanged() {
        val nav = findNavController(R.id.nav_main_fragment)
        if (nav.currentDestination?.id != R.id.comicFragment) return
        val host = supportFragmentManager.findFragmentById(R.id.nav_main_fragment) as? NavHostFragment
        (host?.childFragmentManager?.fragments?.firstOrNull() as? ComicFragment)
            ?.reloadAfterSettingsChange()
    }

    override fun dispatchTouchEvent(ev: MotionEvent): Boolean {
        lastActiveAt = SystemClock.elapsedRealtime()
        return super.dispatchTouchEvent(ev)
    }

    override fun onResume() {
        super.onResume()
        lastActiveAt = SystemClock.elapsedRealtime()
        lockHandler.removeCallbacks(lockCheck)
        lockHandler.postDelayed(lockCheck, 15_000L)
    }

    override fun onPause() {
        lockHandler.removeCallbacks(lockCheck)
        super.onPause()
    }
}