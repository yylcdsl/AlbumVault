package com.example.sync.security

import android.content.Context
import java.util.UUID

/** 已配对设备摘要（不含密钥） */
data class PeerRecord(
        val devId: String,
        val name: String,
        val host: String,
        val port: Int
)

/** 便于在 JVM 单测里替换 SharedPreferences 实现 */
interface PeerKeyStore {
    val selfDevId: String
    fun peerKey(devId: String): ByteArray?
    fun savePeer(devId: String, name: String, host: String, port: Int, key: ByteArray)
    fun lastPeer(): PeerRecord?
    fun setLastPeer(devId: String, host: String, port: Int)
    fun peerName(devId: String): String
}

/**
 * 用 SharedPreferences 保存设备身份与配对密钥。
 *
 * 注意：密钥以 hex 明文存在应用私有目录，未使用 Keystore/EncryptedSharedPreferences，
 * 这是 P0 的简化；P2 再换成加密存储（不影响协议）。
 */
class PairingStore(context: Context) : PeerKeyStore {

    private val prefs = context.applicationContext
            .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    override val selfDevId: String
        get() {
            val existing = prefs.getString(KEY_SELF_DEV_ID, null)
            if (!existing.isNullOrEmpty()) return existing
            val generated = UUID.randomUUID().toString()
            prefs.edit().putString(KEY_SELF_DEV_ID, generated).apply()
            return generated
        }

    override fun peerKey(devId: String): ByteArray? {
        val hex = prefs.getString("peer_key_$devId", null) ?: return null
        return try {
            PairingCrypto.unhex(hex)
        } catch (e: IllegalArgumentException) {
            null
        }
    }

    override fun savePeer(devId: String, name: String, host: String, port: Int, key: ByteArray) {
        prefs.edit()
                .putString("peer_key_$devId", PairingCrypto.hex(key))
                .putString("peer_name_$devId", name)
                .putString(KEY_LAST_DEV_ID, devId)
                .putString(KEY_LAST_HOST, host)
                .putInt(KEY_LAST_PORT, port)
                .apply()
    }

    override fun lastPeer(): PeerRecord? {
        val devId = prefs.getString(KEY_LAST_DEV_ID, null) ?: return null
        val host = prefs.getString(KEY_LAST_HOST, null) ?: return null
        val port = prefs.getInt(KEY_LAST_PORT, 0)
        if (port <= 0) return null
        return PeerRecord(devId, peerName(devId), host, port)
    }

    override fun setLastPeer(devId: String, host: String, port: Int) {
        prefs.edit()
                .putString(KEY_LAST_DEV_ID, devId)
                .putString(KEY_LAST_HOST, host)
                .putInt(KEY_LAST_PORT, port)
                .apply()
    }

    override fun peerName(devId: String): String =
            prefs.getString("peer_name_$devId", null) ?: devId

    private companion object {
        const val PREFS_NAME = "device_sync"
        const val KEY_SELF_DEV_ID = "self_dev_id"
        const val KEY_LAST_DEV_ID = "last_dev_id"
        const val KEY_LAST_HOST = "last_host"
        const val KEY_LAST_PORT = "last_port"
    }
}
