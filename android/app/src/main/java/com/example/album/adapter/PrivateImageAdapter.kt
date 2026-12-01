package com.example.album.adapter

import android.media.MediaMetadataRetriever
import android.util.Log
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.CheckBox
import android.widget.ImageView
import android.widget.TextView
import androidx.annotation.NonNull
import androidx.databinding.DataBindingUtil
import androidx.databinding.ObservableArrayList
import androidx.databinding.ObservableList
import androidx.lifecycle.observe
import androidx.recyclerview.widget.RecyclerView
import com.bumptech.glide.Glide
import com.example.album.R
import com.example.album.databinding.ItemPrivateFileListBinding
import com.example.album.databinding.ItemPrivateImageBinding
import com.example.model.bean.PrivateFile
import com.example.model.bean.PrivateFileType
import com.example.viewmodel.MainViewModel
import com.lipeng.utils.CommonUtil
import java.io.File
import java.lang.Exception
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors


class PrivateImageAdapter : RecyclerView.Adapter<PrivateImageAdapter.PrivateImageViewHolder> {

    companion object {
        const val VIEW_TYPE_GRID = 1
        const val VIEW_TYPE_LIST = 2

        // 视频时长缓存，key 为 PrivateFile.id，避免列表滑动时重复解析
        private val durationCache = ConcurrentHashMap<Int, String>()
        // 单线程顺序解析视频元数据，避免快速滑动时创建大量线程
        private val durationExecutor = Executors.newSingleThreadExecutor()

        private fun formatDuration(durationMs: Long): String {
            val totalSeconds = durationMs / 1000
            val hours = totalSeconds / 3600
            val minutes = totalSeconds % 3600 / 60
            val seconds = totalSeconds % 60
            return if (hours > 0) {
                String.format(Locale.US, "%d:%02d:%02d", hours, minutes, seconds)
            } else {
                String.format(Locale.US, "%02d:%02d", minutes, seconds)
            }
        }
    }

    private var imageList: ObservableArrayList<PrivateFile>
    private var listener: OnClickListener
    private var checkListener: OnCheckedChangeListener
    private var longClickListener: OnLongClickListener
    private var moreListener: OnMoreClickListener? = null
    // 当前显示模式，默认网格
    private var viewMode = VIEW_TYPE_GRID
    // 拖拽排序期间由 moveItem 自己发 notifyItemMoved，屏蔽 ObservableList 的增删通知
    private var moving = false

    constructor(imageList: ObservableArrayList<PrivateFile>, listener : OnClickListener, checkListener: OnCheckedChangeListener, longClickListener: OnLongClickListener) {
        this.imageList = imageList
        this.listener = listener
        this.checkListener = checkListener
        this.longClickListener = longClickListener
        imageList.addOnListChangedCallback(dataChangeListener)
    }

    // 切换显示模式(网格/列表)
    fun setViewMode(mode: Int) {
        if (viewMode == mode) {
            return
        }
        viewMode = mode
        notifyDataSetChanged()
    }

    // 设置"更多"按钮点击回调，仅在列表模式的 item 上生效
    fun setOnMoreClickListener(listener: OnMoreClickListener?) {
        moreListener = listener
    }

    override fun getItemViewType(position: Int): Int {
        return viewMode
    }

    override fun onCreateViewHolder(viewGroup: ViewGroup, p1: Int): PrivateImageViewHolder {
        val layoutRes = if (p1 == VIEW_TYPE_LIST) R.layout.item_private_file_list else R.layout.item_private_image
        var root = LayoutInflater.from(viewGroup.context).inflate(layoutRes, viewGroup, false)
        return PrivateImageViewHolder(root, p1)
    }

    override fun getItemCount(): Int {
        return imageList.size
    }

    override fun onBindViewHolder(imageViewHolder: PrivateImageViewHolder, position: Int) {
        val image: PrivateFile = imageList[position]
        imageViewHolder.bind(image, position, listener, checkListener, longClickListener, moreListener)
    }


    // 拖拽排序用：把第 from 项挪到第 to 项（数据源与界面同步）
    fun moveItem(from: Int, to: Int) {
        if (from !in 0 until imageList.size || to !in 0 until imageList.size || from == to)
            return
        moving = true
        val item = imageList.removeAt(from)
        imageList.add(to, item)
        moving = false
        notifyItemMoved(from, to)
    }

    // 当前列表的完整顺序（加密文件名），松手后整体存成该模块的顺序表
    fun currentNames(): List<String> = imageList.map { it.name }

    private var dataChangeListener = object : ObservableList.OnListChangedCallback<ObservableArrayList<PrivateFile>>() {
        override fun onChanged(sender: ObservableArrayList<PrivateFile>?) {
        }

        override fun onItemRangeRemoved(sender: ObservableArrayList<PrivateFile>?, positionStart: Int, itemCount: Int) {
            if (!moving) this@PrivateImageAdapter.notifyItemRangeRemoved(positionStart, itemCount)
        }

        override fun onItemRangeMoved(sender: ObservableArrayList<PrivateFile>?, fromPosition: Int, toPosition: Int, itemCount: Int) {
            if (!moving) this@PrivateImageAdapter.notifyItemMoved(fromPosition, toPosition)
        }

        override fun onItemRangeInserted(sender: ObservableArrayList<PrivateFile>?, positionStart: Int, itemCount: Int) {
            if (!moving) this@PrivateImageAdapter.notifyItemInserted(positionStart)
        }

        override fun onItemRangeChanged(sender: ObservableArrayList<PrivateFile>?, positionStart: Int, itemCount: Int) {
            this@PrivateImageAdapter.notifyItemRangeChanged(positionStart, itemCount)
        }

    }

    interface OnClickListener {
        fun show(image: PrivateFile, position: Int)
    }

    interface OnLongClickListener {
        fun enterEditModel(file: PrivateFile)
    }

    // 列表模式"更多"按钮点击回调
    interface OnMoreClickListener {
        fun onMoreClick(file: PrivateFile)
    }

    interface OnCheckedChangeListener {
        fun onCheckedChanged(image: PrivateFile, isChecked: Boolean)
    }

    class PrivateImageViewHolder : RecyclerView.ViewHolder {
        private var mBinding: ItemPrivateImageBinding? = null
        private var mListBinding: ItemPrivateFileListBinding? = null

        constructor(itemView: View, viewType: Int) : super(itemView) {
            // 按视图类型只绑定对应的 binding，避免类型不匹配导致 ClassCastException
            if (viewType == VIEW_TYPE_LIST) {
                mListBinding = DataBindingUtil.bind(itemView)
            } else {
                mBinding = DataBindingUtil.bind(itemView)
            }
        }

        fun bind(@NonNull image: PrivateFile, position: Int, listener: OnClickListener, checkListener: OnCheckedChangeListener, longClickListener: OnLongClickListener, moreListener: OnMoreClickListener?) {
            mBinding?.image = image
            mBinding?.viewModel = MainViewModel.getInstance()
            mListBinding?.image = image
            mListBinding?.viewModel = MainViewModel.getInstance()
            // 立即执行数据绑定，避免勾选框在绑定表达式生效前以默认可见状态闪现一帧
            mBinding?.executePendingBindings()
            mListBinding?.executePendingBindings()
            try {
                var imageView = itemView.findViewById<ImageView>(R.id.iv_private_thumbnail)
                if (image.type == PrivateFileType.TEXT.value) {
                    // 文本类文件无缩略图，按原名后缀区分 pdf/txt 默认图标
                    imageView.scaleType = ImageView.ScaleType.CENTER_INSIDE
                    imageView.setImageResource(
                            if (image.originName.endsWith(".pdf", ignoreCase = true))
                                R.drawable.ic_pdf_24 else R.drawable.ic_text_file_24)
                } else if ((image.type == PrivateFileType.VIDEO.value ||
                        image.type == PrivateFileType.WORKOUT.value) &&
                        CommonUtil.isAudioFile(image.originName)) {
                    // 音频没有视频帧，显示音符图标；时长仍按视频逻辑解析
                    imageView.scaleType = ImageView.ScaleType.CENTER_INSIDE
                    imageView.setImageResource(R.drawable.ic_audio_24)
                } else {
                    imageView.scaleType = ImageView.ScaleType.CENTER_CROP
                    Glide.with(itemView.context.applicationContext).load(image.getFilePath()).into(imageView)
                }
                imageView.setOnClickListener{
                    listener.show(image, position)
                }
                imageView.setOnLongClickListener{
                    longClickListener.enterEditModel(image)
                    return@setOnLongClickListener true
                }
                // 列表模式下整行均可点击查看/长按进入编辑
                if (mListBinding != null) {
                    itemView.setOnClickListener { listener.show(image, position) }
                    itemView.setOnLongClickListener {
                        longClickListener.enterEditModel(image)
                        true
                    }
                    // 更多按钮：弹出底部菜单
                    itemView.findViewById<View>(R.id.iv_more)?.setOnClickListener {
                        moreListener?.onMoreClick(image)
                    }
                }

                // 视频缩略图右下角显示时长，图片不显示；锻炼视频（type=4）同样按时长处理
                val durationView = itemView.findViewById<TextView>(R.id.tv_video_duration)
                if (image.type == PrivateFileType.VIDEO.value ||
                        image.type == PrivateFileType.WORKOUT.value) {
                    bindVideoDuration(durationView, image)
                } else {
                    durationView.visibility = View.GONE
                }

                var checkbox = itemView.findViewById<CheckBox>(R.id.cb_private_image_selector)
                checkbox.isChecked = image.selected
                checkListener?.let{
                    checkbox.setOnCheckedChangeListener { buttonView, isChecked ->
                        if (buttonView.isPressed) {
                            it.onCheckedChanged(image, isChecked)
                            //image.selected = isChecked
                        }

                    }
                }
            } catch (e:Exception) {
                Log.e("ImageAdapter","ImageViewHolder bind failed! Error: " + e.message)
            }

        }

        private fun bindVideoDuration(durationView: TextView, image: PrivateFile) {
            durationCache[image.id]?.let {
                durationView.text = it
                durationView.visibility = View.VISIBLE
                return
            }
            // 异步解析期间先隐藏；tag 记录当前绑定的文件 id，回调时校验防止 View 复用导致错位
            durationView.visibility = View.INVISIBLE
            durationView.tag = image.id
            val path = image.getFilePath()
            durationExecutor.execute {
                var durationText: String? = null
                val retriever = MediaMetadataRetriever()
                try {
                    retriever.setDataSource(path)
                    val durationMs = retriever.extractMetadata(
                            MediaMetadataRetriever.METADATA_KEY_DURATION)?.toLongOrNull()
                    if (durationMs != null && durationMs > 0) {
                        durationText = formatDuration(durationMs)
                        durationCache[image.id] = durationText
                    }
                } catch (e: Exception) {
                    Log.e("PrivateImageAdapter", "read video duration failed: " + e.message)
                } finally {
                    try {
                        retriever.release()
                    } catch (e: Exception) {
                    }
                }
                durationText?.let { text ->
                    durationView.post {
                        if (durationView.tag == image.id) {
                            durationView.text = text
                            durationView.visibility = View.VISIBLE
                        }
                    }
                }
            }
        }
    }

}