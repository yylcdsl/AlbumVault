package com.example.album.adapter

import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import androidx.viewpager.widget.PagerAdapter
import com.bumptech.glide.Glide
import com.example.model.bean.PrivateFile
import java.io.File

// 加密图片全屏查看适配器，支持左右滑动切换上/下一张
class PrivateImagePagerAdapter(private val files: List<PrivateFile>) : PagerAdapter() {

    override fun getCount(): Int {
        return files.size
    }

    override fun isViewFromObject(view: View, `object`: Any): Boolean {
        return view === `object`
    }

    override fun instantiateItem(container: ViewGroup, position: Int): Any {
        val imageView = ImageView(container.context)
        imageView.layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT)
        Glide.with(container.context.applicationContext)
                .load(File(files[position].getFilePath()))
                .into(imageView)
        container.addView(imageView)
        return imageView
    }

    override fun destroyItem(container: ViewGroup, position: Int, `object`: Any) {
        container.removeView(`object` as View)
    }
}
