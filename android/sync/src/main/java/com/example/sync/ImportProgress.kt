package com.example.sync

/**
 * 传输结束后的导入阶段进度（解压漫画包 / 写盘入库）。
 * 界面在接收进度窗里把"传输百分比"切换成这一阶段。
 */
data class ImportProgress(
        val done: Long,
        val total: Long,
        val label: String
) {
    /** 0-100；total<=0 表示总量未知，调用方应显示为不确定进度 */
    val percent: Int
        get() = if (total > 0) ((done * 100) / total).toInt().coerceIn(0, 100) else 0

    val known: Boolean
        get() = total > 0
}
