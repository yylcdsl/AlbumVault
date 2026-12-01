package com.example.album.activity

import android.content.pm.ActivityInfo
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.os.Bundle
import android.util.Log
import android.view.Window
import android.view.WindowManager
import android.widget.MediaController
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.example.album.R
import com.example.model.bean.PrivateFile
import com.example.viewmodel.MainViewModel
import com.lipeng.utils.CommonUtil
import kotlinx.android.synthetic.main.activity_video.*

class VideoActivity : AppCompatActivity() {

    var TAG = "VideoActivity"

    // 加密视频列表与当前播放索引，用于上一个/下一个切换
    private var videoFiles: List<PrivateFile> = emptyList()
    private var currentIndex = -1

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        this.window.setFlags(
            WindowManager.LayoutParams.FLAG_FULLSCREEN,
            WindowManager.LayoutParams.FLAG_FULLSCREEN
        )

        setContentView(R.layout.activity_video)

        //requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;

//        if(this.getResources().getConfiguration().orientation ==Configuration.ORIENTATION_PORTRAIT){
//            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);

        // 旋转重建时优先使用保存的索引
        val position = savedInstanceState?.getInt(KEY_POSITION)
                ?: intent?.extras?.getInt("position", -1)
        val files = MainViewModel.getInstance().encryptFiles
        if (files.isNotEmpty() && position != null && position >= 0 && position < files.size) {
            videoFiles = files
            currentIndex = position
        }

        //Creating MediaController
        val mediaController = MediaController(this, false)
        mediaController.setAnchorView(videoView_activity)
        mediaController.setMediaPlayer(videoView_activity)
        if (videoFiles.isNotEmpty()) {
            // 有加密视频列表时，控制条上显示上一个/下一个按钮
            mediaController.setPrevNextListeners({
                if (currentIndex >= videoFiles.size - 1) {
                    Toast.makeText(this, R.string.tip_last_video, Toast.LENGTH_SHORT).show()
                } else {
                    playAt(currentIndex + 1)
                }
            }, {
                if (currentIndex <= 0) {
                    Toast.makeText(this, R.string.tip_first_video, Toast.LENGTH_SHORT).show()
                } else {
                    playAt(currentIndex - 1)
                }
            })
        }
        videoView_activity.setMediaController(mediaController)

        if (videoFiles.isNotEmpty()) {
            playAt(currentIndex)
        } else {
            // 无加密列表时回退为单个播放(如从普通相册进入)
            intent?.extras?.getString("path")?.let {
                videoView_activity.setVideoURI(Uri.parse(it))
                videoView_activity.requestFocus()
                videoView_activity.start()
            }
        }
    }

    private fun playAt(position: Int) {
        if (position < 0 || position >= videoFiles.size) {
            return
        }
        currentIndex = position
        try {
            val path = videoFiles[position].getFilePath()

            val uri: Uri = Uri.parse(path)
            val isAudio = CommonUtil.isAudioFile(videoFiles[position].originName)

            // 音频：显示曲名信息层，竖屏更合适；视频仍按画面宽高决定横竖屏
            if (isAudio) {
                ll_audio_info.visibility = android.view.View.VISIBLE
                tv_audio_name.text = videoFiles[position].originName
                if (requestedOrientation != ActivityInfo.SCREEN_ORIENTATION_PORTRAIT) {
                    requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                }
            } else {
                ll_audio_info.visibility = android.view.View.GONE
                val retr = MediaMetadataRetriever()
                retr.setDataSource(this, uri)
                val wVideo = retr.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH)
                    ?.toIntOrNull()
                val hVideo = retr.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT)
                    ?.toIntOrNull()
                retr.release()

                // 屏幕方向跟随"当前这个视频"：竖屏视频锁定竖屏，横屏视频回到横屏。
                // 只判竖屏不判横屏时，从竖屏视频切到横屏视频会一直停在上一个的竖屏状态，
                // 只有退出重进（Activity 按 Manifest 的 landscape 重建）才恢复正常。
                if (wVideo != null && hVideo != null && wVideo > 0 && hVideo > 0) {
                    val target = if (hVideo > wVideo)
                        ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                    else
                        ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
                    if (requestedOrientation != target) {
                        requestedOrientation = target
                    }
                }
            }

            videoView_activity.setVideoURI(uri)
            videoView_activity.requestFocus()
            videoView_activity.start()
        } catch (e: Exception) {
            Log.e(TAG, "player video error: " + e.message)
        }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(KEY_POSITION, currentIndex)
    }

    companion object {
        private const val KEY_POSITION = "position"
    }
}
