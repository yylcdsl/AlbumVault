package com.example.sync.transport

import com.example.sync.net.PeerConnection
import com.example.sync.protocol.Frame
import com.example.sync.protocol.Messages
import com.example.sync.protocol.SyncProtocol
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.UUID
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/**
 * 手机 → PC 的单文件发送（P0-6）。
 *
 * 前提：连接已完成配对/鉴权；调用方需把读线程收到的帧转交给 [onFrame]。
 * 流程：OFFER → ACCEPT → DATA（最多 [SyncProtocol.MAX_INFLIGHT_CHUNKS] 块未 ACK）→ DONE → RESULT。
 *
 * 注意：DATA 帧不带 tid/offset，因此同一条连接同一时刻只允许一个发送任务（由 SyncManager 保证）。
 */
class SyncClient(private val connection: PeerConnection, private val selfDevId: String) {

    interface Listener {
        /** PC 已点接受，开始传数据 */
        fun onAccepted()
        /** 已发送字节 / 总字节 */
        fun onProgress(sent: Long, total: Long)
        fun onFinished(ok: Boolean, message: String)
    }

    private class SendException(message: String) : Exception(message)

    /** 读线程 → 发送线程：帧先入队，发送线程按顺序取用 */
    private val frames = LinkedBlockingQueue<Frame>()

    fun onFrame(frame: Frame) {
        frames.offer(frame)
    }

    fun sendFile(file: File, originName: String, type: Int, listener: Listener) {
        try {
            doSend(file, originName, type, listener)
        } catch (e: SendException) {
            listener.onFinished(false, e.message ?: "发送失败")
        } catch (e: Exception) {
            listener.onFinished(false, e.message ?: "发送失败")
        }
    }

    private fun doSend(file: File, originName: String, type: Int, listener: Listener) {
        if (!file.exists() || !file.isFile) {
            throw SendException("文件不存在，可能已被移走")
        }
        val size = file.length()
        if (size <= 0) {
            throw SendException("文件是空的")
        }
        if (size > SyncProtocol.MAX_FILE_SIZE) {
            throw SendException("文件超过 10 GB，暂不支持")
        }

        // OFFER 里必须先给出整文件 sha256，所以发送前完整读一遍
        val sha256 = sha256Of(file)
        val tid = UUID.randomUUID().toString().replace("-", "")

        if (!connection.send(SyncProtocol.Msg.OFFER,
                        Messages.offer(tid, originName, type, size, sha256,
                                file.lastModified(), selfDevId), true)) {
            throw SendException("发送请求失败，连接可能已断开")
        }

        val accept = awaitFrame(SyncProtocol.OFFER_TIMEOUT_MS.toLong())
        if (accept.type == SyncProtocol.Msg.ERROR) {
            throw SendException(errorText(accept))
        }
        if (accept.type != SyncProtocol.Msg.ACCEPT) {
            throw SendException("期望 ACCEPT，收到 ${accept.type}")
        }
        val acceptObj = Messages.parse(accept.payload)
        if (!acceptObj.optBoolean(SyncProtocol.Key.ACCEPTED, false)) {
            val reason = acceptObj.optString(SyncProtocol.Key.REASON)
            throw SendException(if (reason.isEmpty()) "对方拒绝接收" else "对方拒绝接收：$reason")
        }
        listener.onAccepted()

        streamData(file, size, tid, listener)
        finish(tid, sha256, size, listener)
    }

    private fun streamData(file: File, size: Long, tid: String, listener: Listener) {
        val maxInflight = SyncProtocol.CHUNK_SIZE.toLong() * SyncProtocol.MAX_INFLIGHT_CHUNKS
        val buffer = ByteArray(SyncProtocol.CHUNK_SIZE)

        RandomAccessFile(file, "r").use { raf ->
            var sent = 0L
            var acked = 0L

            while (sent < size) {
                // 未确认的字节数达到上限就先等 ACK，避免对端内存/磁盘被写爆
                while (sent - acked >= maxInflight) {
                    acked = drainAck(acked, tid)
                }

                raf.seek(sent)
                val want = minOf(SyncProtocol.CHUNK_SIZE.toLong(), size - sent).toInt()
                val read = raf.read(buffer, 0, want)
                if (read <= 0) throw IOException("读取文件失败")

                // connection.send 内部是同步写完的，可以直接复用 buffer；
                // 只有最后一块不足 4MB 时才裁掉尾部
                val chunk = if (read == buffer.size) buffer else buffer.copyOf(read)
                if (!connection.send(SyncProtocol.Msg.DATA, chunk, true)) {
                    throw SendException("传输中断，连接已断开")
                }
                sent += read
                listener.onProgress(sent, size)
            }

            while (acked < size) {
                acked = drainAck(acked, tid)
            }
        }
    }

    private fun drainAck(acked: Long, tid: String): Long {
        val frame = awaitFrame(SyncProtocol.READ_TIMEOUT_MS.toLong())
        when (frame.type) {
            SyncProtocol.Msg.DATA_ACK -> {
                val received = Messages.parse(frame.payload)
                        .optLong(SyncProtocol.Key.RECEIVED, acked)
                return maxOf(acked, received)
            }
            SyncProtocol.Msg.ERROR -> throw SendException(errorText(frame))
            SyncProtocol.Msg.CANCEL -> throw SendException("对方取消了接收")
            SyncProtocol.Msg.RESULT -> {
                val obj = Messages.parse(frame.payload)
                if (obj.optString(SyncProtocol.Key.TID) == tid) {
                    throw SendException(resultText(obj))
                }
            }
        }
        return acked
    }

    private fun finish(tid: String, sha256: String, size: Long, listener: Listener) {
        if (!connection.send(SyncProtocol.Msg.DONE,
                        Messages.done(tid, sha256, size), true)) {
            throw SendException("发送完成通知失败，连接已断开")
        }

        // 对端校验 sha256 可能要一会儿，这里用较长的读超时
        while (true) {
            val frame = awaitFrame(SyncProtocol.READ_TIMEOUT_MS.toLong())
            when (frame.type) {
                SyncProtocol.Msg.RESULT -> {
                    val obj = Messages.parse(frame.payload)
                    if (obj.optBoolean(SyncProtocol.Key.OK, false)) {
                        listener.onFinished(true, obj.optString(SyncProtocol.Key.MESSAGE))
                    } else {
                        listener.onFinished(false, resultText(obj))
                    }
                    return
                }
                SyncProtocol.Msg.ERROR -> throw SendException(errorText(frame))
                SyncProtocol.Msg.CANCEL -> throw SendException("对方取消了接收")
                else -> {
                    // 忽略无关帧
                }
            }
        }
    }

    /** 等一帧；期间连接断开或超时都按失败处理 */
    private fun awaitFrame(timeoutMs: Long): Frame {
        val deadline = System.currentTimeMillis() + timeoutMs
        while (true) {
            if (connection.isClosed) throw SendException("连接已断开")
            val left = deadline - System.currentTimeMillis()
            if (left <= 0) throw SendException("等待电脑响应超时")
            val frame = try {
                frames.poll(minOf(left, 500L), TimeUnit.MILLISECONDS)
            } catch (e: InterruptedException) {
                throw SendException("发送被中断")
            }
            if (frame != null) return frame
        }
    }

    private fun sha256Of(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(64 * 1024)
        file.inputStream().use { input ->
            while (true) {
                val read = input.read(buffer)
                if (read <= 0) break
                digest.update(buffer, 0, read)
            }
        }
        return digest.digest().toHex()
    }

    private fun ByteArray.toHex(): String {
        val out = StringBuilder(size * 2)
        for (b in this) {
            val v = b.toInt() and 0xFF
            out.append(HEX[v ushr 4]).append(HEX[v and 0x0F])
        }
        return out.toString()
    }

    private fun errorText(frame: Frame): String {
        val obj = Messages.parse(frame.payload)
        val code = obj.optInt(SyncProtocol.Key.ERROR_CODE, SyncProtocol.Error.IO_ERROR)
        val message = obj.optString(SyncProtocol.Key.MESSAGE)
        return when (code) {
            SyncProtocol.Error.LOCKED -> "电脑端相册未解锁，请先在电脑上解锁"
            SyncProtocol.Error.REJECTED -> "对方拒绝接收"
            SyncProtocol.Error.BUSY -> "电脑端正在接收其他文件，请稍后再试"
            SyncProtocol.Error.NOT_PAIRED -> "设备未配对，请重新配对"
            SyncProtocol.Error.AUTH_FAILED -> "鉴权失败，请重新配对"
            SyncProtocol.Error.CHECKSUM_MISMATCH -> "校验失败，文件可能损坏"
            SyncProtocol.Error.FILE_TOO_LARGE -> "文件超过 10 GB，暂不支持"
            SyncProtocol.Error.UNSUPPORTED_TYPE -> "对方不支持该文件类型"
            else -> if (message.isEmpty()) "发送失败（错误码 $code）" else message
        }
    }

    private fun resultText(obj: org.json.JSONObject): String {
        val code = obj.optInt(SyncProtocol.Key.ERROR_CODE, SyncProtocol.Error.IO_ERROR)
        val message = obj.optString(SyncProtocol.Key.MESSAGE)
        return when (code) {
            SyncProtocol.Error.CHECKSUM_MISMATCH -> "校验失败，文件可能已损坏"
            SyncProtocol.Error.IO_ERROR -> if (message.isEmpty()) "电脑端保存失败" else message
            else -> if (message.isEmpty()) "电脑端未能保存" else message
        }
    }

    private companion object {
        val HEX = "0123456789abcdef".toCharArray()
    }
}
