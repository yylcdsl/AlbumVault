package com.example.album.adapter

import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.recyclerview.widget.RecyclerView
import com.example.album.R
import com.example.album.comic.ComicChapter

/** 章节列表：章号 + 章节名 + 页数，长按可隐藏/取消隐藏 */
class ComicChapterAdapter(
    private var items: List<Item> = emptyList(),
    private val onClick: (Item) -> Unit,
    private val onLongClick: (Item) -> Unit
) : RecyclerView.Adapter<ComicChapterAdapter.Holder>() {

    data class Item(val chapter: ComicChapter, val hidden: Boolean)

    fun setItems(list: List<Item>) {
        items = list
        notifyDataSetChanged()
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val view = LayoutInflater.from(parent.context)
            .inflate(R.layout.item_comic_chapter, parent, false)
        return Holder(view)
    }

    override fun getItemCount(): Int = items.size

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = items[position]
        holder.label.text = item.chapter.label
        holder.name.text = item.chapter.name
        holder.name.visibility = if (item.chapter.name.isEmpty()) View.GONE else View.VISIBLE
        holder.pages.text = "${item.chapter.pages.size} 页"
        holder.hidden.visibility = if (item.hidden) View.VISIBLE else View.GONE
        holder.itemView.alpha = if (item.hidden) 0.6f else 1f
        holder.itemView.setOnClickListener { onClick(item) }
        holder.itemView.setOnLongClickListener {
            onLongClick(item)
            true
        }
    }

    class Holder(view: View) : RecyclerView.ViewHolder(view) {
        val label: TextView = view.findViewById(R.id.tv_chapter_label)
        val name: TextView = view.findViewById(R.id.tv_chapter_name)
        val pages: TextView = view.findViewById(R.id.tv_chapter_pages)
        val hidden: TextView = view.findViewById(R.id.tv_chapter_hidden)
    }
}
