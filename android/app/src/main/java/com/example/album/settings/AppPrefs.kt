package com.example.album.settings

import android.content.Context
import android.content.SharedPreferences

/** 手机端本地设置：进入口令、自动锁定分钟数。 */
object AppPrefs {

    private const val PREFS = "app_settings"
    private const val KEY_PASSWORD = "enter_password"
    private const val KEY_LOCK_MINUTES = "auto_lock_minutes"
    private const val KEY_FINGERPRINT = "fingerprint_unlock"
    private const val KEY_PIN = "pin_order_"

    fun prefs(context: Context): SharedPreferences =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    /** 首次启动由用户设置，不在源码中保留任何默认口令。 */
    fun hasPassword(context: Context): Boolean =
        !prefs(context).getString(KEY_PASSWORD, null).isNullOrBlank()

    fun password(context: Context): String? =
        prefs(context).getString(KEY_PASSWORD, null)?.takeIf { it.isNotBlank() }

    fun setPassword(context: Context, value: String) {
        prefs(context).edit().putString(KEY_PASSWORD, value).apply()
    }

    /** 0 表示不自动锁定 */
    fun lockMinutes(context: Context): Int =
        prefs(context).getInt(KEY_LOCK_MINUTES, 0)

    fun setLockMinutes(context: Context, value: Int) {
        prefs(context).edit().putInt(KEY_LOCK_MINUTES, value.coerceIn(0, 120)).apply()
    }

    /** 默认用指纹进入；关掉后一律输口令 */
    fun fingerprintEnabled(context: Context): Boolean =
        prefs(context).getBoolean(KEY_FINGERPRINT, true)

    fun setFingerprintEnabled(context: Context, value: Boolean) {
        prefs(context).edit().putBoolean(KEY_FINGERPRINT, value).apply()
    }

    // ---------------------------------------------------------------- 模块置顶顺序

    /** 某个模块的手动顺序（值按顺序保存，Windows/Android 各自维护自己的一份） */
    fun pinOrder(context: Context, key: String): List<String> {
        val raw = prefs(context).getString(KEY_PIN + key, "") ?: ""
        return if (raw.isBlank()) emptyList() else raw.split("\n").filter { it.isNotBlank() }
    }

    fun setPinOrder(context: Context, key: String, order: List<String>) {
        prefs(context).edit().putString(KEY_PIN + key, order.joinToString("\n")).apply()
    }

    /** 把某个条目排到第一位（不再区分“置顶/取消置顶”） */
    fun moveToFront(context: Context, key: String, value: String) {
        val order = pinOrder(context, key).toMutableList()
        order.removeAll(listOf(value))
        order.add(0, value)
        setPinOrder(context, key, order)
    }
}
