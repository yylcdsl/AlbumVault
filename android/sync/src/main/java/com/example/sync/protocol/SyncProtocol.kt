package com.example.sync.protocol

/**
 * 跨端同步协议常量（P0 契约）。
 *
 * 与 PC 端 `src/core/devicesync/protocol.h` 必须逐字段、逐数值一致；
 * 修改这里必须同步修改 PC 端与该模块外的协议文档。
 */
object SyncProtocol {

    // ---- 帧 ----
    /** 帧魔数，固定 "ALBS" */
    const val MAGIC = "ALBS"
    /** 协议版本 */
    const val VERSION: Byte = 1
    /** 帧头长度：magic(4) + ver(1) + type(1) + flags(2) + seq(4) + len(4) */
    const val HEADER_SIZE = 16
    /** 帧尾 HMAC tag 长度 */
    const val TAG_SIZE = 32

    // ---- 文件类型 ----
    const val TYPE_IMAGE = 1
    const val TYPE_VIDEO = 2
    const val TYPE_DOC = 3
    /** 漫画同步包：一个 zip，相对漫画根目录；手机端整体覆盖 PrivateAlbum/comic/ */
    const val TYPE_COMIC_PACKAGE = 4

    // ---- 网络 ----
    /** PC 侧 TCP 监听端口，手机作为客户端连接 */
    const val TCP_PORT = 51234
    /** UDP 发现端口，PC 在此广播 */
    const val UDP_PORT = 51235
    /** 发现服务标识 */
    const val DISCOVERY_SERVICE = "album-sync"
    /** PC 广播间隔（毫秒） */
    const val DISCOVERY_INTERVAL_MS = 2000L

    // ---- 传输 ----
    /** 单块大小 4 MB */
    const val CHUNK_SIZE = 4 * 1024 * 1024
    /** 单文件上限 10 GB */
    const val MAX_FILE_SIZE = 10L * 1024 * 1024 * 1024
    /** 允许未收到 ACK 的最大块数 */
    const val MAX_INFLIGHT_CHUNKS = 4

    // ---- 超时（毫秒） ----
    const val CONNECT_TIMEOUT_MS = 5000
    const val HANDSHAKE_TIMEOUT_MS = 10000
    const val OFFER_TIMEOUT_MS = 30000
    const val READ_TIMEOUT_MS = 60000
    const val HEARTBEAT_INTERVAL_MS = 20000

    // ---- 密钥 ----
    /** PBKDF2-HMAC-SHA256 迭代轮数 */
    const val PBKDF2_ITERATIONS = 10000
    /** 密钥长度（字节） */
    const val KEY_SIZE = 32
    /** nonce 长度（字节），传输时用 32 位小写 hex */
    const val NONCE_SIZE = 16

    /** 帧类型 */
    object Msg {
        const val HELLO = 0x01
        const val HELLO_ACK = 0x02
        const val PAIR_REQ = 0x03
        const val PAIR_OK = 0x04
        const val AUTH = 0x05
        const val AUTH_OK = 0x06

        const val OFFER = 0x10
        const val ACCEPT = 0x11
        const val DATA = 0x12
        const val DATA_ACK = 0x13
        const val DONE = 0x14
        const val RESULT = 0x15
        const val CANCEL = 0x16
        const val ERROR = 0x17
    }

    /** 帧头 flags 位 */
    object Flag {
        /** bit0=1：帧尾带 32B HMAC tag */
        const val HAS_TAG = 0x0001
    }

    /** JSON 字段名，两端统一小写下划线 */
    object Key {
        const val DEV_ID = "dev_id"
        const val NAME = "name"
        const val PROTO_VER = "proto_ver"
        const val NONCE = "nonce"
        const val NEED_PAIR = "need_pair"
        const val PROOF = "proof"
        const val OK = "ok"
        const val ERROR_CODE = "error_code"
        const val MESSAGE = "message"
        const val TID = "tid"
        const val ORIGIN_NAME = "origin_name"
        const val TYPE = "type"
        const val SIZE = "size"
        const val SHA256 = "sha256"
        const val MTIME = "mtime"
        const val SRC_DEV = "src_dev"
        const val ACCEPTED = "accepted"
        const val REASON = "reason"
        const val RECEIVED = "received"
        const val SVC = "svc"
        const val PORT = "port"
    }

    /** 协议错误码 */
    object Error {
        const val OK = 0
        const val BAD_MAGIC = 1
        const val BAD_VERSION = 2
        const val NOT_PAIRED = 3
        const val AUTH_FAILED = 4
        const val PAIR_CODE_EXPIRED = 5
        const val BUSY = 6
        const val LOCKED = 7
        const val REJECTED = 8
        const val IO_ERROR = 9
        const val CHECKSUM_MISMATCH = 10
        const val UNSUPPORTED_TYPE = 11
        const val FILE_TOO_LARGE = 12
        const val TIMEOUT = 13
    }
}
