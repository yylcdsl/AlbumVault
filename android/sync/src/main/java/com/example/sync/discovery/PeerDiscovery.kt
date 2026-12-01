package com.example.sync.discovery

import android.os.Handler
import android.os.Looper
import androidx.lifecycle.LiveData
import androidx.lifecycle.MutableLiveData
import com.example.sync.protocol.SyncProtocol
import org.json.JSONObject
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.SocketTimeoutException

/** 局域网内发现到的一台电脑 */
data class DiscoveredPeer(
        val devId: String,
        val name: String,
        val host: String,
        val port: Int,
        val lastSeen: Long
)

/**
 * P0-8：UDP 自动发现（手机侧）。
 *
 * 与 PC 端 core/devicesync/discovery.cpp 使用同样的报文：
 * {"svc":"album-sync","dev_id":"...","name":"...","port":51234,"proto_ver":1}
 *
 * 手机既监听 51235 上的 PC 广播，也每 2 秒主动发一次探测（PC 收到会单播回包），
 * 这样即使广播被路由器拦截也能发现。
 */
object PeerDiscovery {

    /** 超过这个时间没再收到广播就认为电脑下线 */
    private const val PEER_TIMEOUT_MS = 6000L

    private val peersLive = MutableLiveData<List<DiscoveredPeer>>(emptyList())
    private val mainHandler = Handler(Looper.getMainLooper())

    /** 由 SyncManager 注入，用来过滤掉自己的报文 */
    @Volatile
    var selfDevId: String = ""

    private var socket: DatagramSocket? = null
    private var thread: Thread? = null

    @Volatile
    private var running = false

    private val peers = LinkedHashMap<String, DiscoveredPeer>()

    fun peers(): LiveData<List<DiscoveredPeer>> = peersLive

    fun start() {
        if (running)
            return
        try {
            val s = DatagramSocket(null)
            s.reuseAddress = true
            s.broadcast = true
            s.bind(InetSocketAddress(SyncProtocol.UDP_PORT))
            socket = s
        } catch (e: Exception) {
            // 端口被占用等情况：发现功能不可用，但手动填 IP 仍可连接
            socket = null
            return
        }

        running = true
        val t = Thread({ loop() }, "album-sync-discovery")
        t.isDaemon = true
        thread = t
        t.start()
    }

    fun stop() {
        running = false
        socket?.close()
        socket = null
        thread = null
        synchronized(peers) { peers.clear() }
        mainHandler.post { peersLive.value = emptyList() }
    }

    private fun loop() {
        val buffer = ByteArray(2048)
        var lastProbe = 0L

        while (running) {
            val now = System.currentTimeMillis()
            if (now - lastProbe >= SyncProtocol.DISCOVERY_INTERVAL_MS) {
                sendProbe()
                lastProbe = now
            }

            val s = socket ?: break
            try {
                s.soTimeout = 500
                val packet = DatagramPacket(buffer, buffer.size)
                s.receive(packet)
                handlePacket(packet)
            } catch (e: SocketTimeoutException) {
                // 没收到报文是常态，继续下一轮
            } catch (e: Exception) {
                if (!running)
                    break
            }

            pruneStalePeers()
        }
    }

    private fun sendProbe() {
        val s = socket ?: return
        try {
            val payload = JSONObject()
                    .put(SyncProtocol.Key.SVC, SyncProtocol.DISCOVERY_SERVICE)
                    .put(SyncProtocol.Key.DEV_ID, selfDevId)
                    .put(SyncProtocol.Key.NAME, android.os.Build.MODEL ?: "Android")
                    .put(SyncProtocol.Key.PORT, SyncProtocol.TCP_PORT)
                    .put(SyncProtocol.Key.PROTO_VER, SyncProtocol.VERSION.toInt())
                    .toString()
                    .toByteArray(Charsets.UTF_8)
            s.send(DatagramPacket(payload, payload.size,
                    InetAddress.getByName("255.255.255.255"), SyncProtocol.UDP_PORT))
        } catch (e: Exception) {
            // 网络切换瞬间发送失败无所谓，下一轮会重试
        }
    }

    private fun handlePacket(packet: DatagramPacket) {
        val text = String(packet.data, 0, packet.length, Charsets.UTF_8)
        val obj = try {
            JSONObject(text)
        } catch (e: Exception) {
            return
        }

        if (obj.optString(SyncProtocol.Key.SVC) != SyncProtocol.DISCOVERY_SERVICE)
            return
        if (obj.optInt(SyncProtocol.Key.PROTO_VER, 0) != SyncProtocol.VERSION.toInt())
            return

        val devId = obj.optString(SyncProtocol.Key.DEV_ID)
        if (devId.isEmpty() || devId == selfDevId)
            return

        val port = obj.optInt(SyncProtocol.Key.PORT, SyncProtocol.TCP_PORT)
        if (port <= 0 || port > 65535)
            return

        val host = packet.address?.hostAddress ?: return
        val name = obj.optString(SyncProtocol.Key.NAME).let { if (it.isEmpty()) "电脑" else it }

        var changed = false
        synchronized(peers) {
            val old = peers[devId]
            if (old == null || old.host != host || old.port != port || old.name != name) {
                changed = true
            }
            peers[devId] = DiscoveredPeer(devId, name, host, port, System.currentTimeMillis())
        }
        // 首次出现或地址变化时才通知 UI，避免每 2 秒刷一次列表
        if (changed)
            publishPeers()
    }

    private fun pruneStalePeers() {
        val cutoff = System.currentTimeMillis() - PEER_TIMEOUT_MS
        var changed = false
        synchronized(peers) {
            val iterator = peers.entries.iterator()
            while (iterator.hasNext()) {
                if (iterator.next().value.lastSeen < cutoff) {
                    iterator.remove()
                    changed = true
                }
            }
        }
        if (changed)
            publishPeers()
    }

    private fun publishPeers() {
        val snapshot = synchronized(peers) { peers.values.toList() }
        mainHandler.post { peersLive.value = snapshot }
    }
}
