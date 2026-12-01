package com.example.album.adapter

import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import androidx.recyclerview.widget.RecyclerView
import com.bumptech.glide.Glide
import com.bumptech.glide.load.engine.bitmap_recycle.BitmapPool
import com.bumptech.glide.load.resource.bitmap.BitmapTransformation
import com.example.album.R
import java.io.File
import java.security.MessageDigest

/**
 * 阅读器单章：竖向排列的整页图片。
 * 支持三种视觉状态：正常 / 隐藏（橙色边框+半透明）/ 选中（蓝色边框+勾选）。
 * 长按进入多选模式，点选切换选中状态。
 *
 * 卡顿治理（大章节主要卡在这三处）：
 * 1. 每页高度按"图片真实高宽比"预先写死 layoutParams。原来 ImageView 是
 *    wrap_content + adjustViewBounds，Glide 拿不到目标尺寸就按原图解码，
 *    一张 1200×1800 的页就是 8~13MB，滚动时疯狂 GC；
 * 2. Glide 用 override(解码宽, 解码宽×比例) 限制解码尺寸，比例和容器一致，不会被二次拉伸；
 * 3. 选中态只刷新单项，不再对整章 notifyDataSetChanged（那会重绑并重排每一页）。
 */
class ComicPageAdapter(
    private val onClick: (Item) -> Unit = {},
    private val onLongClick: (Item) -> Unit = {}
) : RecyclerView.Adapter<ComicPageAdapter.Holder>() {

    /**
     * @param ratio 可见区域的高宽比（height / width，已扣掉上下黑边），用来撑开列表高度
     * @param pixelWidth 原图像素宽度；长条页（720×4200 这种）按原图宽度解码就够，
     *                   按屏宽解码只会把位图放大到 20MB+，没收益还费内存
     * @param trimTop 顶部黑边占原图高度的比例（0~0.2）
     * @param trimBottom 底部黑边占原图高度的比例（0~0.2）
     */
    data class Item(
        val file: File,
        val name: String,
        val hidden: Boolean,
        val selected: Boolean,
        val ratio: Float,
        val pixelWidth: Int,
        val trimTop: Float,
        val trimBottom: Float
    )

    private val items = ArrayList<Item>()

    /** 当前列表（外部只读使用） */
    val current: List<Item> get() = items

    fun setItems(list: List<Item>) {
        items.clear()
        items.addAll(list)
        notifyDataSetChanged()
    }

    fun indexOf(name: String): Int = items.indexOfFirst { it.name == name }

    /** 只重绑指定一项的选中态，保持滚动位置 */
    fun setSelected(index: Int, selected: Boolean) {
        if (index !in items.indices) return
        val old = items[index]
        if (old.selected == selected) return
        items[index] = old.copy(selected = selected)
        notifyItemChanged(index)
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val view = LayoutInflater.from(parent.context)
            .inflate(R.layout.item_comic_page, parent, false)
        return Holder(view)
    }

    override fun getItemCount(): Int = items.size

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = items[position]
        holder.image.alpha = if (item.hidden) 0.55f else 1f

        // 先按真实比例把高度定下来：占位高度稳定，滚动时不会因图片陆续加载而跳动
        val width = holder.image.resources.displayMetrics.widthPixels
        val viewHeight = (width * item.ratio).toInt().coerceAtLeast(1)
        val lp = holder.image.layoutParams
        if (lp.height != viewHeight) {
            lp.height = viewHeight
            holder.image.layoutParams = lp
        }

        // 解码宽度不超过原图宽度：漫画页普遍是 720 宽的竖长条，按 1080 屏宽解码
        // 等于把原图放大再解码，只会把位图从 12MB 撑到 20MB+；显示时 ImageView 等比放大，观感不变
        val decodeWidth = if (item.pixelWidth > 0) minOf(width, item.pixelWidth) else width
        // 解码高度按"含黑边的原图比例"算，裁边在解码之后做
        val visibleFraction = (1f - item.trimTop - item.trimBottom).coerceIn(0.5f, 1f)
        val decodeHeight = (decodeWidth * (item.ratio / visibleFraction)).toInt().coerceAtLeast(1)

        Glide.with(holder.image)
            .load(item.file)
            .override(decodeWidth, decodeHeight)
            .transform(TrimEdgesTransformation(item.trimTop, item.trimBottom))
            .dontAnimate()
            .placeholder(PLACEHOLDER)
            .into(holder.image)

        // 选中态优先：选中时隐藏态边框不再显示，统一用选中态标记
        holder.selectedBorder.visibility = if (item.selected) View.VISIBLE else View.GONE
        holder.check.visibility = if (item.selected) View.VISIBLE else View.GONE
        holder.hiddenBorder.visibility =
            if (item.hidden && !item.selected) View.VISIBLE else View.GONE

        holder.itemView.setOnClickListener { onClick(item) }
        holder.itemView.setOnLongClickListener {
            onLongClick(item)
            true
        }
    }

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val image: ImageView = view.findViewById(R.id.iv_comic_page)
        val hiddenBorder: View = view.findViewById(R.id.v_page_hidden_border)
        val selectedBorder: View = view.findViewById(R.id.v_page_selected_border)
        val check: FrameLayout = view.findViewById(R.id.fl_page_check)
    }

    /**
     * 裁掉解码后位图上下自带的纯黑行。漫画页切片常把黑底间隙留在每页边缘，
     * 两页相接就叠成一条明显偏宽的黑带（看起来像"每张图之间的分割线"）。
     * 只按比例裁，不改横向尺寸，列表高度已在 onBind 里按裁剪后的比例算好。
     */
    private class TrimEdgesTransformation(
        private val topFraction: Float,
        private val bottomFraction: Float
    ) : BitmapTransformation() {

        override fun transform(
            pool: BitmapPool,
            toTransform: Bitmap,
            outWidth: Int,
            outHeight: Int
        ): Bitmap {
            if (topFraction <= 0f && bottomFraction <= 0f) return toTransform
            val height = toTransform.height
            val top = (height * topFraction).toInt()
            val bottom = (height * bottomFraction).toInt()
            val keep = height - top - bottom
            // 裁完不足原高四分之一：多半整页就是黑底，别裁免得画面只剩一条
            if (keep <= 1 || keep < height / 4) return toTransform
            return Bitmap.createBitmap(toTransform, 0, top, toTransform.width, keep)
        }

        override fun equals(other: Any?): Boolean =
            other is TrimEdgesTransformation &&
                other.topFraction == topFraction &&
                other.bottomFraction == bottomFraction

        override fun hashCode(): Int =
            31 * topFraction.hashCode() + bottomFraction.hashCode()

        override fun updateDiskCacheKey(messageDigest: MessageDigest) {
            messageDigest.update(
                ("trim:" + topFraction + ":" + bottomFraction).toByteArray(Charsets.UTF_8)
            )
        }
    }

    private companion object {
        /** 深色底占位，避免图片到位前的白闪 */
        val PLACEHOLDER = ColorDrawable(Color.parseColor("#111111"))
    }
}
