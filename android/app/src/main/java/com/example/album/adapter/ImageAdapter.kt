package com.example.album.adapter

import android.util.Log
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.CheckBox
import android.widget.ImageView
import androidx.annotation.NonNull
import androidx.databinding.DataBindingUtil
import androidx.databinding.ObservableArrayList
import androidx.databinding.ObservableList
import androidx.recyclerview.widget.RecyclerView
import com.bumptech.glide.Glide
import com.example.album.R
import com.example.album.databinding.ItemFileListBinding
import com.example.album.databinding.ItemImageBinding
import com.example.model.bean.File
import com.example.model.bean.Image
import com.example.viewmodel.MainViewModel
import java.lang.Exception


class ImageAdapter : RecyclerView.Adapter<ImageAdapter.ImageViewHolder> {

    companion object {
        const val VIEW_TYPE_GRID = 1
        const val VIEW_TYPE_LIST = 2
    }

    private var imageList: ObservableArrayList<File>
    private var listener: OnClickListener
    private var checkListener: OnCheckedChangeListener?
    // 当前显示模式，默认网格
    private var viewMode = VIEW_TYPE_GRID

    constructor(imageList: ObservableArrayList<File>, listener : OnClickListener, checkListener: OnCheckedChangeListener?) {
        this.imageList = imageList
        this.listener = listener
        this.checkListener = checkListener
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

    override fun getItemViewType(position: Int): Int {
        return viewMode
    }

    override fun onCreateViewHolder(viewGroup: ViewGroup, p1: Int): ImageViewHolder {
        val layoutRes = if (p1 == VIEW_TYPE_LIST) R.layout.item_file_list else R.layout.item_image
        var root = LayoutInflater.from(viewGroup.context).inflate(layoutRes, viewGroup, false)
        return ImageViewHolder(root, p1)
    }

    override fun getItemCount(): Int {
        return imageList.size
    }

    override fun onBindViewHolder(imageViewHolder: ImageViewHolder, position: Int) {
        val image: File = imageList[position]
        imageViewHolder.bind(image, listener, checkListener)
    }


    private var dataChangeListener = object : ObservableList.OnListChangedCallback<ObservableArrayList<Image>>() {
        override fun onChanged(sender: ObservableArrayList<Image>?) {
        }

        override fun onItemRangeRemoved(sender: ObservableArrayList<Image>?, positionStart: Int, itemCount: Int) {
            this@ImageAdapter.notifyItemRangeRemoved(positionStart, itemCount)
        }

        override fun onItemRangeMoved(sender: ObservableArrayList<Image>?, fromPosition: Int, toPosition: Int, itemCount: Int) {
            this@ImageAdapter.notifyItemMoved(fromPosition, toPosition)
        }

        override fun onItemRangeInserted(sender: ObservableArrayList<Image>?, positionStart: Int, itemCount: Int) {
            this@ImageAdapter.notifyItemInserted(positionStart)
        }

        override fun onItemRangeChanged(sender: ObservableArrayList<Image>?, positionStart: Int, itemCount: Int) {
            this@ImageAdapter.notifyItemRangeChanged(positionStart, itemCount)
        }

    }

    interface OnClickListener {
        fun show(image: File)
    }

    interface OnCheckedChangeListener {
        fun onCheckedChanged(image: File, isChecked: Boolean)
    }

    class ImageViewHolder : RecyclerView.ViewHolder {
        private var mBinding: ItemImageBinding? = null
        private var mListBinding: ItemFileListBinding? = null

        constructor(itemView: View, viewType: Int) : super(itemView) {
            // 按视图类型只绑定对应的 binding，避免类型不匹配导致 ClassCastException
            if (viewType == VIEW_TYPE_LIST) {
                mListBinding = DataBindingUtil.bind(itemView)
            } else {
                mBinding = DataBindingUtil.bind(itemView)
            }
        }

        fun bind(@NonNull image: File, listener: OnClickListener, checkListener: OnCheckedChangeListener?) {
            mBinding?.image = image
            mListBinding?.image = image
            mBinding?.executePendingBindings()
            mListBinding?.executePendingBindings()
            try {
                var imageView = itemView.findViewById<ImageView>(R.id.iv_thumbnail)
                if (MainViewModel.getInstance().pageFlag.value == MainViewModel.getInstance().textFlag) {
                    // 文本类文件无缩略图，按文件后缀区分 pdf/txt 默认图标
                    imageView.scaleType = ImageView.ScaleType.CENTER_INSIDE
                    imageView.setImageResource(
                            if (image.name.endsWith(".pdf", ignoreCase = true))
                                R.drawable.ic_pdf_24 else R.drawable.ic_text_file_24)
                } else {
                    imageView.scaleType = ImageView.ScaleType.CENTER_CROP
                    Glide.with(itemView.context.applicationContext).load(image.path).into(imageView)
                }
                imageView.setOnClickListener{
                    listener.show(image)
                }
                // 列表模式下整行均可点击预览
                if (mListBinding != null) {
                    itemView.setOnClickListener { listener.show(image) }
                }
                var checkbox = itemView.findViewById<CheckBox>(R.id.cb_image_selector)
                checkbox.isChecked = image.selected
                checkListener?.let{
                    checkbox.setOnCheckedChangeListener { buttonView, isChecked ->
                        if (buttonView.isPressed) {
                            it.onCheckedChanged(image, isChecked)
                        }
                    }
                }
            } catch (e:Exception) {
                Log.e("ImageAdapter","ImageViewHolder bind failed! Error: " + e.message)
            }

        }
    }

}