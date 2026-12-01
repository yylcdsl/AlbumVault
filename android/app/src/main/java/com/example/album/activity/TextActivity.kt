package com.example.album.activity

import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.pdf.PdfRenderer
import android.os.Build
import android.os.Bundle
import android.os.ParcelFileDescriptor
import android.util.Log
import android.view.View
import android.widget.ImageView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.example.album.R
import com.example.model.bean.PrivateFile
import com.example.viewmodel.MainViewModel
import io.noties.markwon.Markwon
import kotlinx.android.synthetic.main.activity_text.*
import java.io.File

class TextActivity : AppCompatActivity() {

    private val TAG = "TextActivity"

    // 加密文本列表与当前查看索引，用于上一个/下一个切换
    private var textFiles: List<PrivateFile> = emptyList()
    private var currentIndex = -1
    private var markwon: Markwon? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_text)

        // 旋转重建时优先使用保存的索引
        val position = savedInstanceState?.getInt(KEY_POSITION)
                ?: intent?.extras?.getInt("position", -1) ?: -1
        val files = MainViewModel.getInstance().encryptFiles
        if (files.isNotEmpty() && position >= 0 && position < files.size) {
            textFiles = files
            currentIndex = position
        }

        iv_back.setOnClickListener { finish() }
        btn_prev_text.setOnClickListener {
            if (currentIndex <= 0) {
                Toast.makeText(this, R.string.tip_first_text, Toast.LENGTH_SHORT).show()
            } else {
                showAt(currentIndex - 1)
            }
        }
        btn_next_text.setOnClickListener {
            if (currentIndex >= textFiles.size - 1) {
                Toast.makeText(this, R.string.tip_last_text, Toast.LENGTH_SHORT).show()
            } else {
                showAt(currentIndex + 1)
            }
        }

        if (textFiles.isNotEmpty()) {
            showAt(currentIndex)
        } else {
            // 无加密列表时回退为单文件查看(如从画廊预览未加密文本进入)
            btn_prev_text.visibility = View.GONE
            btn_next_text.visibility = View.GONE
            val path = intent?.extras?.getString("path")
            val originName = intent?.extras?.getString("originName") ?: path?.let { File(it).name }
            if (path != null) {
                tv_text_title.text = originName
                if (isPdf(originName)) {
                    showPdf(path)
                } else {
                    showText(path, isMarkdown(originName))
                }
            }
        }
    }

    private fun showAt(index: Int) {
        if (index < 0 || index >= textFiles.size) {
            return
        }
        currentIndex = index
        val file = textFiles[index]
        tv_text_title.text = file.originName
        val path = file.getFilePath()
        if (isPdf(file.originName)) {
            showPdf(path)
        } else {
            showText(path, isMarkdown(file.originName))
        }
    }

    private fun isPdf(name: String?): Boolean {
        return name != null && name.endsWith(".pdf", ignoreCase = true)
    }

    private fun isMarkdown(name: String?): Boolean {
        return name != null && name.endsWith(".md", ignoreCase = true)
    }

    private fun showText(path: String, isMarkdownFile: Boolean = false) {
        sv_text_content.visibility = View.VISIBLE
        sv_pdf_content.visibility = View.GONE
        loadContent(path, isMarkdownFile)
    }

    // 框架 PdfRenderer(API 21+)逐页渲染为 Bitmap，子线程执行避免阻塞 UI
    private fun showPdf(path: String) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.LOLLIPOP) {
            Toast.makeText(this, R.string.tip_pdf_unsupported, Toast.LENGTH_SHORT).show()
            return
        }
        sv_text_content.visibility = View.GONE
        sv_pdf_content.visibility = View.VISIBLE
        ll_pdf_pages.removeAllViews()
        Thread {
            try {
                val pfd = ParcelFileDescriptor.open(File(path), ParcelFileDescriptor.MODE_READ_ONLY)
                val renderer = PdfRenderer(pfd)
                val pageWidth = resources.displayMetrics.widthPixels
                for (i in 0 until renderer.pageCount) {
                    val page = renderer.openPage(i)
                    val pageHeight = (pageWidth * page.height.toFloat() / page.width).toInt()
                    val bitmap = Bitmap.createBitmap(pageWidth, pageHeight, Bitmap.Config.ARGB_8888)
                    bitmap.eraseColor(Color.WHITE)
                    page.render(bitmap, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY)
                    page.close()
                    runOnUiThread {
                        if (!isFinishing) {
                            val imageView = ImageView(this)
                            imageView.adjustViewBounds = true
                            imageView.setImageBitmap(bitmap)
                            ll_pdf_pages.addView(imageView)
                        }
                    }
                }
                renderer.close()
                pfd.close()
            } catch (e: Exception) {
                Log.e(TAG, "render pdf failed: " + e.message)
                runOnUiThread {
                    Toast.makeText(this, R.string.tip_text_load_error, Toast.LENGTH_SHORT).show()
                }
            }
        }.start()
    }

    // 全量读取文本内容；IO 放子线程避免阻塞主线程。md 文件使用 Markwon 渲染
    private fun loadContent(path: String, isMarkdownFile: Boolean = false) {
        Thread {
            val content = try {
                File(path).readText()
            } catch (e: Exception) {
                Log.e(TAG, "read text failed: " + e.message)
                null
            }
            runOnUiThread {
                if (content != null) {
                    if (isMarkdownFile) {
                        if (markwon == null) {
                            markwon = Markwon.create(this)
                        }
                        markwon!!.setMarkdown(tv_text_content, content)
                    } else {
                        tv_text_content.text = content
                    }
                    sv_text_content.scrollTo(0, 0)
                } else {
                    Toast.makeText(this, R.string.tip_text_load_error, Toast.LENGTH_SHORT).show()
                }
            }
        }.start()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(KEY_POSITION, currentIndex)
    }

    companion object {
        private const val KEY_POSITION = "position"
    }
}
