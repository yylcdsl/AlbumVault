package com.example.album.adapter

import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.TextView
import androidx.recyclerview.widget.RecyclerView
import com.bumptech.glide.Glide
import com.example.album.R
import com.example.album.comic.Comic
import java.io.File

/**
 * 漫画网格：3 列，封面 3:4 + 标题。
 * 点击进入章节，长按弹出菜单（隐藏/取消隐藏、删除整部）。
 * hidden 为整部漫画的隐藏状态，隐藏后默认不出现在网格里（设置里可打开“显示隐藏漫画”）。
 */
class ComicGridAdapter(
    private var items: List<Item> = emptyList(),
    private val onClick: (Item) -> Unit,
    private val onLongClick: (Item) -> Unit = {}
) : RecyclerView.Adapter<ComicGridAdapter.Holder>() {

    data class Item(val comic: Comic, val hidden: Boolean)

    // 排序模式：开启后长按用于拖动，不再弹长按菜单
    private var dragEnabled = false

    fun setDragEnabled(enabled: Boolean) {
        dragEnabled = enabled
    }

    fun setItems(list: List<Item>) {
        items = list
        notifyDataSetChanged()
    }

    // 拖拽排序：把第 from 部挪到第 to 部
    fun moveItem(from: Int, to: Int) {
        if (from !in items.indices || to !in items.indices || from == to) return
        val list = items.toMutableList()
        val item = list.removeAt(from)
        list.add(to, item)
        items = list
        notifyItemMoved(from, to)
    }

    // 当前网格的完整顺序（漫画目录 UUID），松手后整体存盘
    fun currentDirs(): List<String> = items.map { it.comic.dir }

    fun currentItems(): List<Item> = items

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val view = LayoutInflater.from(parent.context)
            .inflate(R.layout.item_comic, parent, false)
        return Holder(view)
    }

    override fun getItemCount(): Int = items.size

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = items[position]
        val comic = item.comic
        holder.name.text = comic.title
        holder.hidden.visibility = if (item.hidden) View.VISIBLE else View.GONE
        holder.itemView.alpha = if (item.hidden) 0.62f else 1f
        if (comic.coverPath.isEmpty()) {
            Glide.with(holder.cover).clear(holder.cover)
            holder.cover.setImageDrawable(null)
        } else {
            Glide.with(holder.cover)
                .load(File(comic.coverPath))
                .centerCrop()
                .into(holder.cover)
        }
        holder.itemView.setOnClickListener { onClick(item) }
        holder.itemView.setOnLongClickListener {
            if (dragEnabled) {
                // 排序模式下长按交给 RecyclerView 的 ItemTouchHelper 拖动
                false
            } else {
                onLongClick(item)
                true
            }
        }
    }

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val cover: ImageView = view.findViewById(R.id.iv_comic_cover)
        val name: TextView = view.findViewById(R.id.tv_comic_name)
        val hidden: TextView = view.findViewById(R.id.tv_comic_hidden)
    }
}
