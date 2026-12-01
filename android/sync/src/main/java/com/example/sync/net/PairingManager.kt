package com.example.sync.net

import com.example.sync.protocol.Frame
import com.example.sync.protocol.Messages
import com.example.sync.protocol.SyncProtocol
import com.example.sync.security.PairingCrypto
import com.example.sync.security.PeerKeyStore

sealed class PairingResult {
    data class Ready(val devId: String, val peerName: String, val paired: Boolean) : PairingResult()
    data class NeedPairCode(val devId: String, val peerName: String) : PairingResult()
    data class Failed(val message: String, val errorCode: Int = SyncProtocol.Error.IO_ERROR) : PairingResult()
}

/**
 * HELLO → (PAIR_REQ | AUTH) 的同步握手，与 PC 端 DeviceSyncServer 对应。
 */
class PairingManager(private val store: PeerKeyStore, private val deviceName: String) {

    fun handshake(connection: PeerConnection, pairCode: String?, host: String, port: Int): PairingResult {
        val clientNonce = PairingCrypto.randomHex(SyncProtocol.NONCE_SIZE)
        if (!connection.send(SyncProtocol.Msg.HELLO,
                        Messages.hello(store.selfDevId, deviceName, clientNonce), false)) {
            return PairingResult.Failed("发送 HELLO 失败")
        }

        val ackFrame = try {
            connection.readFrame()
        } catch (e: Exception) {
            return PairingResult.Failed("等待 HELLO_ACK 失败: ${e.message}")
        }
        if (ackFrame.type == SyncProtocol.Msg.ERROR) return errorOf(ackFrame)
        if (ackFrame.type != SyncProtocol.Msg.HELLO_ACK) {
            return PairingResult.Failed("期望 HELLO_ACK，收到 ${ackFrame.type}")
        }

        val ack = Messages.parse(ackFrame.payload)
        val serverDevId = ack.optString(SyncProtocol.Key.DEV_ID)
        val serverName = ack.optString(SyncProtocol.Key.NAME)
        val serverNonce = ack.optString(SyncProtocol.Key.NONCE)

        if (ack.optInt(SyncProtocol.Key.PROTO_VER) != SyncProtocol.VERSION.toInt()) {
            return PairingResult.Failed("协议版本不一致")
        }
        if (serverDevId.isEmpty() || serverNonce.length != SyncProtocol.NONCE_SIZE * 2) {
            return PairingResult.Failed("HELLO_ACK 字段非法")
        }
        if (serverDevId == store.selfDevId) {
            return PairingResult.Failed("不能与自身配对")
        }

        if (!ack.optBoolean(SyncProtocol.Key.NEED_PAIR, true)) {
            val key = store.peerKey(serverDevId)
                    ?: return PairingResult.Failed("缺少已配对密钥，请重新配对")
            connection.updateKey(key)
            return doAuth(connection, key, clientNonce, serverNonce, serverDevId, serverName, host, port)
        }

        if (pairCode.isNullOrBlank()) {
            return PairingResult.NeedPairCode(serverDevId, serverName)
        }

        val key = PairingCrypto.longTermKey(pairCode, store.selfDevId, serverDevId)
        connection.updateKey(key)

        val proof = PairingCrypto.hex(PairingCrypto.pairProof(key, clientNonce, serverNonce))
        if (!connection.send(SyncProtocol.Msg.PAIR_REQ,
                        Messages.pairReq(store.selfDevId, proof), true)) {
            return PairingResult.Failed("发送 PAIR_REQ 失败")
        }

        val frame = try {
            connection.readFrame()
        } catch (e: Exception) {
            return PairingResult.Failed("等待 PAIR_OK 失败: ${e.message}")
        }
        if (frame.type == SyncProtocol.Msg.ERROR) return errorOf(frame)
        if (frame.type != SyncProtocol.Msg.PAIR_OK) {
            return PairingResult.Failed("期望 PAIR_OK，收到 ${frame.type}")
        }

        val obj = Messages.parse(frame.payload)
        val expect = PairingCrypto.pairOkProof(key, clientNonce, serverNonce)
        val actual = PairingCrypto.unhex(obj.optString(SyncProtocol.Key.PROOF))
        if (!PairingCrypto.constantTimeEquals(expect, actual)) {
            return PairingResult.Failed("PAIR_OK 证明校验失败")
        }

        store.savePeer(serverDevId, serverName, host, port, key)
        return PairingResult.Ready(serverDevId, serverName, true)
    }

    private fun doAuth(connection: PeerConnection, key: ByteArray, clientNonce: String,
                       serverNonce: String, serverDevId: String, serverName: String,
                       host: String, port: Int): PairingResult {
        val proof = PairingCrypto.hex(PairingCrypto.authProof(key, clientNonce, serverNonce))
        if (!connection.send(SyncProtocol.Msg.AUTH,
                        Messages.auth(store.selfDevId, proof), true)) {
            return PairingResult.Failed("发送 AUTH 失败")
        }

        val frame = try {
            connection.readFrame()
        } catch (e: Exception) {
            return PairingResult.Failed("等待 AUTH_OK 失败: ${e.message}")
        }
        if (frame.type == SyncProtocol.Msg.ERROR) return errorOf(frame)
        if (frame.type != SyncProtocol.Msg.AUTH_OK) {
            return PairingResult.Failed("期望 AUTH_OK，收到 ${frame.type}")
        }
        if (!Messages.parse(frame.payload).optBoolean(SyncProtocol.Key.OK, false)) {
            return PairingResult.Failed("鉴权被拒绝")
        }

        store.setLastPeer(serverDevId, host, port)
        return PairingResult.Ready(serverDevId, serverName, false)
    }

    private fun errorOf(frame: Frame): PairingResult.Failed {
        val obj = Messages.parse(frame.payload)
        val code = obj.optInt(SyncProtocol.Key.ERROR_CODE, SyncProtocol.Error.IO_ERROR)
        val message = obj.optString(SyncProtocol.Key.MESSAGE)
        return PairingResult.Failed(
                when (code) {
                    SyncProtocol.Error.AUTH_FAILED -> "配对码错误"
                    SyncProtocol.Error.NOT_PAIRED -> "设备未配对"
                    SyncProtocol.Error.PAIR_CODE_EXPIRED -> "配对码已失效"
                    SyncProtocol.Error.TIMEOUT -> "握手超时"
                    SyncProtocol.Error.BAD_VERSION -> "协议版本不一致"
                    else -> if (message.isNullOrEmpty()) "对端拒绝" else message
                }, code)
    }
}
