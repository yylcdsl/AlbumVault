package com.example.sync.protocol

import org.json.JSONObject

/**
 * 控制消息的 JSON 编解码。字段名统一取自 [SyncProtocol.Key]，与 PC 端保持一致。
 *
 * DATA 与 DATA_ACK 走各自的约定：DATA 的 payload 是纯文件块，不带 JSON。
 */
object Messages {

    fun utf8(text: String): ByteArray = text.toByteArray(Charsets.UTF_8)

    fun text(payload: ByteArray): String = String(payload, Charsets.UTF_8)

    fun json(vararg pairs: Pair<String, Any>): ByteArray {
        val obj = JSONObject()
        for (pair in pairs) {
            obj.put(pair.first, pair.second)
        }
        return utf8(obj.toString())
    }

    fun parse(payload: ByteArray): JSONObject = JSONObject(text(payload))

    // ---- 握手与配对 ----

    fun hello(devId: String, name: String, nonce: String): ByteArray = json(
            SyncProtocol.Key.DEV_ID to devId,
            SyncProtocol.Key.NAME to name,
            SyncProtocol.Key.PROTO_VER to SyncProtocol.VERSION.toInt(),
            SyncProtocol.Key.NONCE to nonce)

    fun helloAck(devId: String, name: String, nonce: String, needPair: Boolean): ByteArray = json(
            SyncProtocol.Key.DEV_ID to devId,
            SyncProtocol.Key.NAME to name,
            SyncProtocol.Key.PROTO_VER to SyncProtocol.VERSION.toInt(),
            SyncProtocol.Key.NONCE to nonce,
            SyncProtocol.Key.NEED_PAIR to needPair)

    fun pairReq(devId: String, proofHex: String): ByteArray = json(
            SyncProtocol.Key.DEV_ID to devId,
            SyncProtocol.Key.PROOF to proofHex)

    fun pairOk(devId: String, proofHex: String): ByteArray = json(
            SyncProtocol.Key.DEV_ID to devId,
            SyncProtocol.Key.PROOF to proofHex)

    fun auth(devId: String, proofHex: String): ByteArray = json(
            SyncProtocol.Key.DEV_ID to devId,
            SyncProtocol.Key.PROOF to proofHex)

    fun authOk(ok: Boolean, errorCode: Int): ByteArray = json(
            SyncProtocol.Key.OK to ok,
            SyncProtocol.Key.ERROR_CODE to errorCode)

    // ---- 传输 ----

    fun offer(tid: String, originName: String, type: Int, size: Long, sha256: String,
              mtime: Long, srcDev: String): ByteArray = json(
            SyncProtocol.Key.TID to tid,
            SyncProtocol.Key.ORIGIN_NAME to originName,
            SyncProtocol.Key.TYPE to type,
            SyncProtocol.Key.SIZE to size,
            SyncProtocol.Key.SHA256 to sha256,
            SyncProtocol.Key.MTIME to mtime,
            SyncProtocol.Key.SRC_DEV to srcDev)

    fun accept(tid: String, accepted: Boolean, reason: String): ByteArray = json(
            SyncProtocol.Key.TID to tid,
            SyncProtocol.Key.ACCEPTED to accepted,
            SyncProtocol.Key.REASON to reason)

    fun dataAck(received: Long): ByteArray = json(
            SyncProtocol.Key.RECEIVED to received)

    fun done(tid: String, sha256: String, size: Long): ByteArray = json(
            SyncProtocol.Key.TID to tid,
            SyncProtocol.Key.SHA256 to sha256,
            SyncProtocol.Key.SIZE to size)

    fun result(tid: String, ok: Boolean, errorCode: Int, message: String): ByteArray = json(
            SyncProtocol.Key.TID to tid,
            SyncProtocol.Key.OK to ok,
            SyncProtocol.Key.ERROR_CODE to errorCode,
            SyncProtocol.Key.MESSAGE to message)

    fun cancel(tid: String, reason: String): ByteArray = json(
            SyncProtocol.Key.TID to tid,
            SyncProtocol.Key.REASON to reason)

    fun error(errorCode: Int, message: String): ByteArray = json(
            SyncProtocol.Key.ERROR_CODE to errorCode,
            SyncProtocol.Key.MESSAGE to message)
}
