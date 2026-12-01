package com.example.sync.security

import com.example.sync.protocol.SyncProtocol
import java.security.MessageDigest
import java.security.SecureRandom
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * 配对与鉴权用到的密码学原语。
 *
 * minSdk 16 的限制：
 * - 没有 `PBKDF2WithHmacSHA256`（API 26 才有），所以用 HmacSHA256 手写 PBKDF2；
 * - 不使用 `java.util.Base64`、`StandardCharsets`，统一用 `Charsets.UTF_8`。
 */
object PairingCrypto {

    private const val HMAC_ALGORITHM = "HmacSHA256"
    private const val HEX_CHARS = "0123456789abcdef"

    private val secureRandom = SecureRandom()

    fun sha256(data: ByteArray): ByteArray =
            MessageDigest.getInstance("SHA-256").digest(data)

    fun hmacSha256(key: ByteArray, data: ByteArray): ByteArray {
        val mac = Mac.getInstance(HMAC_ALGORITHM)
        mac.init(SecretKeySpec(key, HMAC_ALGORITHM))
        return mac.doFinal(data)
    }

    /**
     * PBKDF2-HMAC-SHA256（RFC 2898），供 minSdk 16 使用。
     */
    fun pbkdf2(password: ByteArray, salt: ByteArray, iterations: Int, keyLength: Int): ByteArray {
        require(iterations > 0) { "iterations 必须大于 0" }
        require(keyLength > 0) { "keyLength 必须大于 0" }

        val mac = Mac.getInstance(HMAC_ALGORITHM)
        mac.init(SecretKeySpec(password, HMAC_ALGORITHM))

        val output = ByteArray(keyLength)
        var offset = 0
        var blockIndex = 1
        while (offset < keyLength) {
            mac.update(salt)
            mac.update(byteArrayOf(
                    (blockIndex ushr 24).toByte(),
                    (blockIndex ushr 16).toByte(),
                    (blockIndex ushr 8).toByte(),
                    blockIndex.toByte()))

            var u = mac.doFinal()
            val t = u.copyOf()
            // 第 1 轮已算过，从第 2 轮开始累加
            for (i in 2..iterations) {
                u = mac.doFinal(u)
                for (j in t.indices) {
                    t[j] = (t[j].toInt() xor u[j].toInt()).toByte()
                }
            }

            val copyLen = minOf(keyLength - offset, t.size)
            System.arraycopy(t, 0, output, offset, copyLen)
            offset += copyLen
            blockIndex++
        }
        return output
    }

    /** 定长比较，避免时序侧信道 */
    fun constantTimeEquals(a: ByteArray, b: ByteArray): Boolean {
        if (a.size != b.size) return false
        var diff = 0
        for (i in a.indices) {
            diff = diff or (a[i].toInt() xor b[i].toInt())
        }
        return diff == 0
    }

    /**
     * 长期密钥：两端各自用 6 位配对码 + 排序后的两个 dev_id 派生，不在网络传输。
     */
    fun longTermKey(pairCode: String, devIdA: String, devIdB: String): ByteArray {
        val first = if (devIdA <= devIdB) devIdA else devIdB
        val second = if (devIdA <= devIdB) devIdB else devIdA
        val salt = (first + second).toByteArray(Charsets.UTF_8)
        return pbkdf2(pairCode.toByteArray(Charsets.UTF_8), salt,
                SyncProtocol.PBKDF2_ITERATIONS, SyncProtocol.KEY_SIZE)
    }

    fun pairProof(key: ByteArray, clientNonce: String, serverNonce: String): ByteArray =
            hmacSha256(key, ("PAIR|" + clientNonce + "|" + serverNonce).toByteArray(Charsets.UTF_8))

    fun pairOkProof(key: ByteArray, clientNonce: String, serverNonce: String): ByteArray =
            hmacSha256(key, ("PAIR_OK|" + serverNonce + "|" + clientNonce).toByteArray(Charsets.UTF_8))

    fun authProof(key: ByteArray, clientNonce: String, serverNonce: String): ByteArray =
            hmacSha256(key, ("AUTH|" + clientNonce + "|" + serverNonce).toByteArray(Charsets.UTF_8))

    fun authOkProof(key: ByteArray, clientNonce: String, serverNonce: String): ByteArray =
            hmacSha256(key, ("AUTH_OK|" + serverNonce + "|" + clientNonce).toByteArray(Charsets.UTF_8))

    fun randomBytes(size: Int): ByteArray {
        val bytes = ByteArray(size)
        secureRandom.nextBytes(bytes)
        return bytes
    }

    fun randomHex(size: Int): String = hex(randomBytes(size))

    fun hex(bytes: ByteArray): String {
        val sb = StringBuilder(bytes.size * 2)
        for (b in bytes) {
            val v = b.toInt() and 0xFF
            sb.append(HEX_CHARS[v ushr 4]).append(HEX_CHARS[v and 0x0F])
        }
        return sb.toString()
    }

    fun unhex(text: String): ByteArray {
        require(text.length % 2 == 0) { "hex 长度必须为偶数" }
        val out = ByteArray(text.length / 2)
        for (i in out.indices) {
            val hi = Character.digit(text[i * 2], 16)
            val lo = Character.digit(text[i * 2 + 1], 16)
            require(hi >= 0 && lo >= 0) { "非法 hex 字符" }
            out[i] = ((hi shl 4) or lo).toByte()
        }
        return out
    }
}
