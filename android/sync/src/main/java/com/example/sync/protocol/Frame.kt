package com.example.sync.protocol

import com.example.sync.security.PairingCrypto
import java.io.EOFException
import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** 协议错误，errorCode 对应 [SyncProtocol.Error] */
class ProtocolException(message: String, val errorCode: Int = SyncProtocol.Error.IO_ERROR) : Exception(message)

/** 解出的一帧 */
data class Frame(
        val type: Int,
        val flags: Int,
        val seq: Long,
        val payload: ByteArray
) {
    fun hasTag(): Boolean = (flags and SyncProtocol.Flag.HAS_TAG) != 0
}

/**
 * 帧编解码。
 *
 * 帧结构见方案文档 13.0.2：16B 头 + payload + 可选 32B HMAC tag。
 * 注意：tag 覆盖「收到的帧头原始字节 + payload 原始字节」，校验时不得重新序列化。
 */
object FrameCodec {

    private val MAGIC = byteArrayOf(0x41, 0x4C, 0x42, 0x53) // "ALBS"

    /** JSON 帧通常几十字节，DATA 帧最大一块；留 64KB 给未来的控制消息 */
    const val MAX_PAYLOAD = SyncProtocol.CHUNK_SIZE + 64 * 1024

    fun buildHeader(type: Int, flags: Int, seq: Long, payloadLength: Int): ByteArray {
        if (payloadLength < 0 || payloadLength > MAX_PAYLOAD) {
            throw ProtocolException("payload 长度非法: $payloadLength", SyncProtocol.Error.IO_ERROR)
        }
        val buf = ByteBuffer.allocate(SyncProtocol.HEADER_SIZE).order(ByteOrder.BIG_ENDIAN)
        buf.put(MAGIC)
        buf.put(SyncProtocol.VERSION)
        buf.put(type.toByte())
        buf.putShort(flags.toShort())
        buf.putInt((seq and 0xFFFFFFFFL).toInt())
        buf.putInt(payloadLength)
        return buf.array()
    }

    /**
     * 写入一帧并 flush。
     * @param key 为 null 表示无 tag 帧，仅 HELLO / HELLO_ACK 允许。
     */
    fun write(out: OutputStream, type: Int, seq: Long, payload: ByteArray, key: ByteArray?) {
        val hasTag = key != null
        val flags = if (hasTag) SyncProtocol.Flag.HAS_TAG else 0
        val header = buildHeader(type, flags, seq, payload.size)
        out.write(header)
        if (payload.isNotEmpty()) {
            out.write(payload)
        }
        if (hasTag) {
            out.write(PairingCrypto.hmacSha256(key!!, concat(header, payload)))
        }
        out.flush()
    }

    /**
     * 读一帧并校验 magic / version / 长度 / tag。
     * @param key 为 null 表示此帧不应带 tag（HELLO / HELLO_ACK）。
     */
    fun read(input: InputStream, key: ByteArray?): Frame {
        val header = ByteArray(SyncProtocol.HEADER_SIZE)
        readFully(input, header)

        for (i in MAGIC.indices) {
            if (header[i] != MAGIC[i]) {
                throw ProtocolException("magic 不匹配", SyncProtocol.Error.BAD_MAGIC)
            }
        }
        val version = header[4].toInt() and 0xFF
        if (version != SyncProtocol.VERSION.toInt()) {
            throw ProtocolException("协议版本不支持: $version", SyncProtocol.Error.BAD_VERSION)
        }

        val buffer = ByteBuffer.wrap(header).order(ByteOrder.BIG_ENDIAN)
        val type = header[5].toInt() and 0xFF
        val flags = buffer.getShort(6).toInt() and 0xFFFF
        val seq = buffer.getInt(8).toLong() and 0xFFFFFFFFL
        val length = buffer.getInt(12)
        if (length < 0 || length > MAX_PAYLOAD) {
            throw ProtocolException("payload 长度非法: $length", SyncProtocol.Error.IO_ERROR)
        }

        val payload = ByteArray(length)
        readFully(input, payload)

        val expectTag = (flags and SyncProtocol.Flag.HAS_TAG) != 0
        if (expectTag) {
            val tag = ByteArray(SyncProtocol.TAG_SIZE)
            readFully(input, tag)
            if (key == null) {
                throw ProtocolException("未预期的 tag", SyncProtocol.Error.AUTH_FAILED)
            }
            val expect = PairingCrypto.hmacSha256(key, concat(header, payload))
            if (!PairingCrypto.constantTimeEquals(expect, tag)) {
                throw ProtocolException("tag 校验失败", SyncProtocol.Error.AUTH_FAILED)
            }
        } else if (key != null && type != SyncProtocol.Msg.ERROR) {
            // ERROR 帧允许不带 tag：配对码错误时两端密钥不一致，也要能读到错误码
            throw ProtocolException("缺少 tag", SyncProtocol.Error.AUTH_FAILED)
        }

        return Frame(type, flags, seq, payload)
    }

    private fun readFully(input: InputStream, target: ByteArray) {
        var read = 0
        while (read < target.size) {
            val n = input.read(target, read, target.size - read)
            if (n < 0) {
                throw EOFException("连接已关闭（已读 $read/${target.size} 字节）")
            }
            read += n
        }
    }

    private fun concat(a: ByteArray, b: ByteArray): ByteArray {
        val out = ByteArray(a.size + b.size)
        System.arraycopy(a, 0, out, 0, a.size)
        System.arraycopy(b, 0, out, a.size, b.size)
        return out
    }
}
