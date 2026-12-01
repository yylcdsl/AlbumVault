package com.example.sync

import com.example.sync.protocol.FrameCodec
import com.example.sync.protocol.Messages
import com.example.sync.protocol.ProtocolException
import com.example.sync.protocol.SyncProtocol
import com.example.sync.security.PairingCrypto
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream

/**
 * P0-1 冻结的 4 组测试向量，PC 端必须算出完全相同的结果。
 */
class ProtocolVectorTest {

    private val key = ByteArray(32) { i -> i.toByte() }   // 0x00..0x1f
    private val payload = "hello album".toByteArray(Charsets.UTF_8)

    private val devA = "a1b2c3d4-0000-0000-0000-000000000001"
    private val devB = "b1b2c3d4-0000-0000-0000-000000000002"
    private val clientNonce = "000102030405060708090a0b0c0d0e0f"
    private val serverNonce = "101112131415161718191a1b1c1d1e1f"
    private val longKeyHex = "ee3e33a606c7bcc211cd6800171b1cb75aafe3c4c617d64464d89534dba9758e"

    @Test
    fun frameHeader_matchesVector() {
        val header = FrameCodec.buildHeader(
                SyncProtocol.Msg.OFFER, SyncProtocol.Flag.HAS_TAG, 1L, payload.size)
        assertEquals("414c425301100001000000010000000b", PairingCrypto.hex(header))
    }

    @Test
    fun frameHmac_matchesVector() {
        val header = FrameCodec.buildHeader(
                SyncProtocol.Msg.OFFER, SyncProtocol.Flag.HAS_TAG, 1L, payload.size)
        val mac = PairingCrypto.hmacSha256(key, header + payload)
        assertEquals("42b7e7130cc22d4073b3985838ce27c9c269366320d30a7ddfd48c9a2fc2fdf9",
                PairingCrypto.hex(mac))
    }

    @Test
    fun sha256_matchesVector() {
        assertEquals("23177c4e745ade0cd867107dbf6f7cdf20a30b2cd24425cc2d093d6b68670956",
                PairingCrypto.hex(PairingCrypto.sha256(payload)))
    }

    @Test
    fun longTermKey_matchesVector() {
        // 两端传入顺序相反也必须得到同一个密钥（内部按字典序排序 dev_id）
        val k1 = PairingCrypto.longTermKey("123456", devA, devB)
        val k2 = PairingCrypto.longTermKey("123456", devB, devA)
        assertEquals(longKeyHex, PairingCrypto.hex(k1))
        assertEquals(longKeyHex, PairingCrypto.hex(k2))
    }

    @Test
    fun authProof_matchesVector() {
        val k = PairingCrypto.unhex(longKeyHex)
        val proof = PairingCrypto.authProof(k, clientNonce, serverNonce)
        assertEquals("791a946dcdd263f3c96f0f1237ea1eae20a9d959eb2c1065634d042d12e441e9",
                PairingCrypto.hex(proof))
    }

    @Test
    fun frameRoundTrip_withTag() {
        val out = ByteArrayOutputStream()
        FrameCodec.write(out, SyncProtocol.Msg.OFFER, 7L, payload, key)

        val frame = FrameCodec.read(ByteArrayInputStream(out.toByteArray()), key)
        assertEquals(SyncProtocol.Msg.OFFER, frame.type)
        assertEquals(7L, frame.seq)
        assertTrue(frame.hasTag())
        assertEquals("hello album", Messages.text(frame.payload))
    }

    @Test
    fun frameRoundTrip_withoutTag() {
        val out = ByteArrayOutputStream()
        FrameCodec.write(out, SyncProtocol.Msg.HELLO, 1L, payload, null)

        val frame = FrameCodec.read(ByteArrayInputStream(out.toByteArray()), null)
        assertEquals(SyncProtocol.Msg.HELLO, frame.type)
        assertFalse(frame.hasTag())
    }

    @Test
    fun tamperedPayload_isRejected() {
        val out = ByteArrayOutputStream()
        FrameCodec.write(out, SyncProtocol.Msg.OFFER, 1L, payload, key)
        val bytes = out.toByteArray()
        bytes[SyncProtocol.HEADER_SIZE] = (bytes[SyncProtocol.HEADER_SIZE].toInt() xor 0x01).toByte()

        try {
            FrameCodec.read(ByteArrayInputStream(bytes), key)
            fail("篡改 payload 后必须校验失败")
        } catch (e: ProtocolException) {
            assertEquals(SyncProtocol.Error.AUTH_FAILED, e.errorCode)
        }
    }

    @Test
    fun missingTag_isRejected() {
        val out = ByteArrayOutputStream()
        FrameCodec.write(out, SyncProtocol.Msg.OFFER, 1L, payload, null)
        try {
            FrameCodec.read(ByteArrayInputStream(out.toByteArray()), key)
            fail("要求 tag 时缺失必须失败")
        } catch (e: ProtocolException) {
            assertEquals(SyncProtocol.Error.AUTH_FAILED, e.errorCode)
        }
    }

    @Test
    fun offerJson_roundTrip() {
        val bytes = Messages.offer("0123456789abcdef0123456789abcdef", "测试.mp4",
                2, 123456789L, "deadbeef", 1700000000000L, devA)
        val obj = Messages.parse(bytes)

        assertEquals("0123456789abcdef0123456789abcdef", obj.getString(SyncProtocol.Key.TID))
        assertEquals("测试.mp4", obj.getString(SyncProtocol.Key.ORIGIN_NAME))
        assertEquals(2, obj.getInt(SyncProtocol.Key.TYPE))
        assertEquals(123456789L, obj.getLong(SyncProtocol.Key.SIZE))
        assertEquals("deadbeef", obj.getString(SyncProtocol.Key.SHA256))
        assertEquals(1700000000000L, obj.getLong(SyncProtocol.Key.MTIME))
        assertEquals(devA, obj.getString(SyncProtocol.Key.SRC_DEV))
    }
}
