package com.example.sync

/** 同步连接状态 */
enum class SyncState {
    IDLE,
    CONNECTING,
    HANDSHAKING,
    NEED_PAIR,
    AUTHENTICATED,
    DISCONNECTED,
    ERROR
}
