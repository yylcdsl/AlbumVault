package com.example.sync.net

import android.util.Log
import com.example.sync.protocol.Frame
import com.example.sync.protocol.FrameCodec
import com.example.sync.protocol.SyncProtocol
import java.io.EOFException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket

/**
 * 一条到 PC 的 TCP 连接。
 *
 * 握手阶段用同步读（[readFrame]），握手成功后调 [startReader] 起后台线程持续收帧。
 */
class PeerConnection(private val host: String, private val port: Int) {

    interface Listener {
        fun onFrame(frame: Frame)
        fun onClosed(reason: String)
    }

    /** 当前用于校验 tag 的密钥；配对成功后由 PairingManager 更新 */
    @Volatile
    var key: ByteArray? = null
        private set

    private var socket: Socket? = null
    private var input: InputStream? = null
    private var output: OutputStream? = null
    private val writeLock = Any()
    private var sendSeq: Long = 1

    @Volatile
    private var closed = false

    val remote: String get() = "$host:$port"
    val isClosed: Boolean get() = closed

    fun open(): Boolean {
        try {
            val newSocket = Socket()
            newSocket.connect(InetSocketAddress(host, port), SyncProtocol.CONNECT_TIMEOUT_MS)
            newSocket.soTimeout = SyncProtocol.READ_TIMEOUT_MS
            newSocket.tcpNoDelay = true
            socket = newSocket
            input = newSocket.getInputStream()
            output = newSocket.getOutputStream()
            return true
        } catch (e: Exception) {
            close("连接失败: ${e.message}")
            return false
        }
    }

    /** 同步读取一帧，仅握手阶段使用 */
    @Throws(Exception::class)
    fun readFrame(): Frame {
        val stream = input ?: throw IllegalStateException("尚未连接")
        return FrameCodec.read(stream, key)
    }

    fun send(type: Int, payload: ByteArray, withTag: Boolean): Boolean {
        synchronized(writeLock) {
            return try {
                val stream = output ?: return false
                FrameCodec.write(stream, type, sendSeq++, payload, if (withTag) key else null)
                true
            } catch (e: Exception) {
                Log.w(TAG, "send failed type=$type: ${e.message}")
                close("发送失败: ${e.message}")
                false
            }
        }
    }

    fun updateKey(newKey: ByteArray) {
        key = newKey
    }

    fun startReader(listener: Listener) {
        val thread = Thread({
            var reason = "连接已关闭"
            try {
                while (!closed) {
                    listener.onFrame(readFrame())
                }
            } catch (e: EOFException) {
                reason = "对端断开连接"
                Log.w(TAG, "reader EOF: $reason")
            } catch (e: Exception) {
                reason = if (closed) "连接已关闭" else (e.message ?: "读取失败")
                Log.w(TAG, "reader exception: ${e.javaClass.simpleName} $reason")
            } finally {
                close(reason)
                listener.onClosed(reason)
            }
        }, "album-sync-reader")
        thread.isDaemon = true
        thread.start()
    }

    fun close(reason: String) {
        if (closed) return
        Log.w(TAG, "close: $reason")
        closed = true
        try {
            socket?.close()
        } catch (ignored: Exception) {
        }
        socket = null
    }

    private companion object {
        const val TAG = "AlbumSync"
    }
}
